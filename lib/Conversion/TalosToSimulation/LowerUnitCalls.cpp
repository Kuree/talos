//===- LowerUnitCalls.cpp - Lower function and class calls ------------===//

#include "LowerUnit.h"
#include "PrepareRandomFunctions.h"
#include "talos/Dialect/ClassPath.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"

#include "talos/Runtime/Runtime.h"
#include "talos/Solver/ConstraintSolver.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/SaveAndRestore.h"

#include <functional>
#include <limits>
#include <numeric>
#include <optional>

using namespace mlir;

namespace talos::simlowering {
namespace {

bool isWeakReferenceCall(semantic::SVCallExpressionOp op) {
  auto path = op->getAttrOfType<StringAttr>("referenced_path");
  return path && authoredClassPath(path.getValue())
                     .starts_with("std::weak_reference#(");
}

bool isMailboxCall(semantic::SVCallExpressionOp op) {
  auto path = op->getAttrOfType<StringAttr>("referenced_path");
  return path &&
         authoredClassPath(path.getValue()).starts_with("std::mailbox#(");
}

bool isSemaphoreCall(semantic::SVCallExpressionOp op) {
  auto path = op->getAttrOfType<StringAttr>("referenced_path");
  return path &&
         authoredClassPath(path.getValue()).starts_with("std::semaphore::");
}

bool isReadOnlySelectorCall(semantic::SVCallExpressionOp call) {
  if (!call.getIsSystemCall())
    return dpi::has<dpi::Pure>(call);
  if (call.getIsBuiltinMethod())
    return llvm::StringSwitch<bool>(call.getCalleeName())
        .Cases({"size", "num", "exists", "len", "getc"}, true)
        .Default(false);
  return llvm::StringSwitch<bool>(call.getCalleeName())
      .Cases({"$dimensions", "$unpacked_dimensions", "$left", "$right", "$low",
              "$high", "$increment", "$size", "$signed", "$unsigned", "$bits",
              "$clog2", "$countones", "$countbits", "$onehot", "$onehot0",
              "$isunknown"},
             true)
      .Default(false);
}

} // namespace

Operation *UnitLowering::getCopyOutActual(Operation *actual) {
  auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(actual);
  if (!assignment)
    return actual;
  SmallVector<Operation *> children = getChildren(assignment);
  if (children.size() != 2)
    return actual;
  Operation *placeholder = children[1];
  while (isa<semantic::SVConversionExpressionOp>(placeholder)) {
    SmallVector<Operation *> converted = getChildren(placeholder);
    if (converted.size() != 1)
      break;
    placeholder = converted.front();
  }
  return isa<semantic::SVEmptyArgumentExpressionOp>(placeholder)
             ? children.front()
             : actual;
}

FailureOr<Value> UnitLowering::copyInFromActual(Operation *actual,
                                                Type formalType,
                                                bool formalSigned,
                                                ActualSelectors &selectors,
                                                Location location) {
  if (failed(prepareActualSelectors(actual, /*increments=*/true, selectors,
                                    location)))
    return failure();
  llvm::SaveAndRestore entry(projectingActual, true);
  llvm::SaveAndRestore evaluated(actualSelectors,
                                 ArrayRef<ActualSelector>(selectors));
  FailureOr<Value> value = failure();
  if (holdsEvent(formalType)) {
    // The call reads and writes the actual, so a nonexistent element is
    // created, with its own events, before it is read (7.8.7).
    FailureOr<CapturedLValue> target = captureLValue(actual, location);
    if (succeeded(target))
      value = loadCapturedLValue(*target, location);
  } else {
    value = lowerExpression(actual);
  }
  if (failed(value))
    return failure();
  return convert(*value, formalType, isSignedNode(actual), location,
                 formalSigned);
}

LogicalResult UnitLowering::prepareActualSelectors(Operation *actual,
                                                   bool increments,
                                                   ActualSelectors &selectors,
                                                   Location location) {
  // Opaque calls and assignments can supply a selector or an object containing
  // the actual. Allocate their slots here and fill each only if its
  // branch executes. Read-only queries can read the live state again on return.
  auto walked = actual->walk<WalkOrder::PreOrder>([&](Operation *expr) {
    if (expressionCaptures.count(expr))
      return WalkResult::skip();
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expr)) {
      if (isReadOnlySelectorCall(call))
        return WalkResult::advance();
    } else if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(expr)) {
      if (!increments || !isIncrementOrDecrement(unary.getOperatorKind()))
        return WalkResult::advance();
    } else if (!isa<semantic::SVAssignmentExpressionOp,
                    semantic::SVNewClassExpressionOp,
                    semantic::SVNewArrayExpressionOp,
                    semantic::SVNewCovergroupExpressionOp>(expr))
      return WalkResult::advance();
    auto type = getNormalizedSemanticType(expr);
    if (failed(type))
      return WalkResult::interrupt();
    Value initial = createDefaultValue(builder, location, *type);
    if (!initial)
      return WalkResult::interrupt();
    auto slot = [&](Value initial) {
      return sim::SimRefAllocOp::create(
                 builder, location,
                 sim::RefType::get(builder.getContext(), initial.getType()),
                 initial)
          .getResult();
    };
    auto no = arith::ConstantOp::create(builder, location,
                                        builder.getBoolAttr(false));
    selectors.push_back({expr, slot(no), slot(initial)});
    return WalkResult::skip();
  });
  return failure(walked.wasInterrupted());
}

FailureOr<Value>
UnitLowering::lowerActualSelector(const ActualSelector &selector) {
  bool atEntry = projectingActual;
  llvm::SaveAndRestore project(projectingActual, false);
  llvm::SaveAndRestore capture(actualSelectors, ArrayRef<ActualSelector>{});
  Location location = getSemanticLocation(selector.expression);
  if (atEntry) {
    auto value = lowerExpression(selector.expression);
    if (failed(value) ||
        failed(storeReference(selector.result, *value, location)))
      return failure();
    auto yes =
        arith::ConstantOp::create(builder, location, builder.getBoolAttr(true));
    if (failed(storeReference(selector.evaluated, yes, location)))
      return failure();
    return *value;
  }
  // An export can change a conditional selector. Reuse an opaque value when
  // the entry evaluation reached it, and evaluate a newly selected arm here.
  auto seen = loadReference(selector.evaluated, location);
  auto saved = loadReference(selector.result, location);
  if (failed(seen) || failed(saved))
    return failure();
  Block *evaluate = addBlock();
  Block *merge = addBlock();
  Value result = merge->addArgument((*saved).getType(), location);
  cf::CondBranchOp::create(builder, location, *seen, merge, ValueRange{*saved},
                           evaluate, ValueRange{});
  setCurrent(evaluate);
  auto value = lowerExpression(selector.expression);
  if (failed(value))
    return failure();
  cf::BranchOp::create(builder, location, merge, ValueRange{*value});
  setCurrent(merge);
  return result;
}

LogicalResult UnitLowering::copyOutToActual(Operation *actual,
                                            Value scopeObject, Value value,
                                            bool formalSigned,
                                            ArrayRef<ActualSelector> selectors,
                                            Location location,
                                            bool unpackDPIArray) {
  // IEEE 1800-2023 4.9.7: copy-out on return behaves as a blocking
  // assignment, so the actual is addressed on return. A subroutine that
  // changes an index of its own actual writes the element it selects then. What
  // the copy-in of an inout actual called or assigned is not evaluated again.
  llvm::SaveAndRestore evaluated(actualSelectors, selectors);
  Value savedThisObject = thisObject;
  if (scopeObject)
    thisObject = scopeObject;
  llvm::scope_exit restoreThisObject([&] { thisObject = savedThisObject; });
  llvm::SaveAndRestore<bool> sensitiveCallTarget(
      sensitiveImplicitEventWriteTarget, observesImplicitEvent());
  if (!unpackDPIArray && !hasReference(actual))
    return writeLValue(actual, value, formalSigned, /*nonblocking=*/false,
                       location);
  FailureOr<Value> destination = lowerWriteTarget(actual);
  if (failed(destination))
    return failure();
  Type destinationType = getReferenceElementType(*destination);
  if (!destinationType)
    return emitError(location)
               << "output and inout actuals must be variable references",
           failure();
  FailureOr<Value> converted =
      unpackDPIArray && sim::getDPIAggregateBitStreamImportPlan(destinationType)
          ? convertFixedBitstreamTarget(value, destinationType, location, false,
                                        true)
          : convert(value, destinationType, formalSigned, location,
                    isSignedNode(actual));
  if (failed(converted))
    return failure();
  return storeReference(*destination, *converted, location);
}

bool UnitLowering::reportsCalleeReads(Operation *call) {
  for (Operation *node = call; node; node = node->getParentOp())
    if (sim::has<sim::metadata::ReportsManagedReads>(node))
      return getObserverReads(node).root->isAncestor(call);
  return false;
}

bool UnitLowering::callsReportingSubroutine(Operation *root) {
  // A system function or built-in method reads its arguments, which the
  // expression's own reads cover.
  if (!sim::has<sim::metadata::ReportsManagedReads>(root))
    return false;
  return getObserverReads(root)
      .root->walk([](semantic::SVCallExpressionOp call) {
        return call.getIsSystemCall() ? WalkResult::advance()
                                      : WalkResult::interrupt();
      })
      .wasInterrupted();
}

void UnitLowering::beginCalleeReads(ArrayRef<Operation *> roots,
                                    Location location) {
  if (function.getEntryKind() != sim::EntryKind::Observer &&
      llvm::any_of(roots, callsReportingSubroutine))
    sim::SimObserverReadsBeginOp::create(
        builder, location, function.getBody().front().getArgument(0));
}

void UnitLowering::reserveCalleeReads(Operation *root,
                                      SmallVectorImpl<Value> &dependencies) {
  if (callsReportingSubroutine(root) &&
      llvm::none_of(dependencies, [](Value dependency) {
        return isa<sim::ManagedWatchType>(dependency.getType());
      }))
    dependencies.push_back(
        sim::SimManagedWatchNullOp::create(builder, getSemanticLocation(root)));
}

void UnitLowering::reportManagedWatchWhereMade(Value watch, Block *start,
                                               Operation *after) {
  OpBuilder::InsertionGuard guard(builder);
  Value context = function.getBody().front().getArgument(0);
  builder.setInsertionPointAfterValue(watch);
  sim::SimObserverManagedReadOp::create(builder, watch.getLoc(), context,
                                        watch);
  Operation *next = after ? after->getNextNode()
                          : (start->empty() ? nullptr : &start->front());
  if (isa_and_nonnull<sim::SimObserverReadsBeginOp>(next))
    return;
  if (after)
    builder.setInsertionPointAfter(after);
  else
    builder.setInsertionPointToStart(start);
  sim::SimObserverReadsBeginOp::create(builder, watch.getLoc(), context);
}

void UnitLowering::forEachVirtualInterfaceInstanceMember(
    Attribute key, Location location, function_ref<void(Value)> each) {
  // IEEE 1800-2023 25.9: a subroutine reaches the member of whichever
  // instance the handle it uses selects, so any instance may be the one.
  ensureVirtualInterfaceInventory();
  StringRef name = cast<StringAttr>(key).getValue();
  if (auto found = virtualInterfaceStorageMembers.find(name);
      found != virtualInterfaceStorageMembers.end())
    for (auto [scopeID, descriptorID] : found->second) {
      (void)scopeID;
      if (Type type = virtualInterfaceStorageTypes.lookup(descriptorID))
        each(getVirtualInterfaceHandle(
            descriptorID, sim::RefType::get(function.getContext(), type),
            location));
    }
  if (auto found = virtualInterfaceNetMembers.find(name);
      found != virtualInterfaceNetMembers.end())
    for (auto [scopeID, descriptorID] : found->second) {
      (void)scopeID;
      if (Type type = virtualInterfaceNetTypes.lookup(descriptorID))
        each(getVirtualInterfaceHandle(
            descriptorID, sim::NetType::get(function.getContext(), type),
            location));
    }
}

LogicalResult
UnitLowering::recordCalleeVirtualInterfaceReads(Operation *call,
                                                Location location) {
  auto reads = sim::get<sim::metadata::CalleeVirtualInterfaceReads>(call);
  if (!reads)
    return success();
  for (Attribute key : reads) {
    LogicalResult recorded = success();
    forEachVirtualInterfaceInstanceMember(key, location, [&](Value member) {
      recordSensitivity(member);
      virtualInterfaceReadSensitivity.insert(member);
      recordReadWindows(member, {});
      // A dynamic array changes in place, which its variable does not show.
      if (succeeded(recorded))
        recorded = recordContainerContentsRead(
            member, "calls a function that may read", location);
    });
    if (failed(recorded))
      return failure();
  }
  return success();
}

// IEEE 1800-2023 9.2.2.2.1(b): what a subroutine writes, in a variable or
// through a virtual interface, is not an input of the always_comb or
// always_latch that calls it. What it writes in part stays watched for its
// other parts, without waking on the process's own stores; what it is known to
// write whole leaves the sensitivity, also where the process reads it
// directly. A virtual method call may run another method than `call` names, and
// a virtual interface member belongs to one of several instances, so what such
// a write makes with a blocking assignment stays watched too. The process
// cannot tell its own nonblocking update of a part from another one.
void UnitLowering::recordCalleeWrites(Operation *call, CalleeKind kind,
                                      Location location,
                                      const llvm::DenseSet<Attribute> *only) {
  if (function.getEntryKind() != sim::EntryKind::AlwaysComb &&
      function.getEntryKind() != sim::EntryKind::AlwaysLatch)
    return;
  auto contains = [](ArrayAttr keys, Attribute key) {
    return keys && llvm::is_contained(keys, key);
  };
  auto record = [&](Value target, bool part, bool whole, bool nonblocking,
                    bool certain) {
    // A method adds nothing to the sensitivity, so the process watches the
    // variable for another read, which may be of another part or instance.
    // It ignores the stores that it makes itself, but cannot tell its own
    // nonblocking update from another one.
    if (kind != CalleeKind::Function && nonblocking && (part || !certain))
      recordCalleePartWrite(target, /*nonblocking=*/false);
    else if (kind == CalleeKind::ConditionalMethod)
      recordCalleePartWrite(target, /*nonblocking=*/false);
    else if (part) {
      recordCalleePartWrite(target, nonblocking);
    } else if (whole && (nonblocking || certain)) {
      recordImplicitWrite(target, nonblocking);
      recordWholeContainerWrite(target, nonblocking);
    } else {
      // It may write the variable. Where the process watches it for another
      // read, it ignores its own store.
      recordCalleePartWrite(target, /*nonblocking=*/false);
    }
  };
  auto part = sim::get<sim::metadata::CalleePartWrittenCaptures>(call);
  auto whole = sim::get<sim::metadata::CalleeWholeWrittenCaptures>(call);
  auto nonblocking =
      sim::get<sim::metadata::CalleeNonblockingWrittenCaptures>(call);
  // A call through a virtual interface runs one of several subroutines, each
  // with the variables of its own instance (25.9). The variables of the others
  // stay inputs, so only what each of them writes is certain.
  auto callees = sim::get<sim::metadata::VirtualInterfaceCallees>(call);
  auto everyCalleeWrites = [&](Attribute path) {
    return !callees ||
           llvm::all_of(
               callees.getAsRange<sim::VirtualInterfaceCalleeAttr>(),
               [&](auto callee) { return contains(callee.getWrites(), path); });
  };
  if (auto written = sim::get<sim::metadata::CalleeWrittenCaptures>(call))
    for (Attribute path : written) {
      if (only && !only->contains(path))
        continue;
      StringRef name = cast<StringAttr>(path).getValue();
      Value capture = values.lookup(name);
      if (!capture)
        capture = lvalues.lookup(name);
      if (!capture)
        continue;
      bool certain = everyCalleeWrites(path);
      if (callees && contains(nonblocking, path) &&
          (!certain || !contains(whole, path))) {
        // The process cannot tell the update of the instance that the handle
        // selects from a change of another one.
        if (contains(whole, path))
          selectedNonblockingWrites.insert(capture);
        continue;
      }
      record(capture, contains(part, path), contains(whole, path),
             contains(nonblocking, path), certain);
    }
  auto memberPart =
      sim::get<sim::metadata::CalleeVirtualInterfacePartWrites>(call);
  auto memberWhole =
      sim::get<sim::metadata::CalleeVirtualInterfaceWholeWrites>(call);
  auto memberMethod =
      sim::get<sim::metadata::CalleeVirtualInterfaceMethodWrites>(call);
  auto memberNonblocking =
      sim::get<sim::metadata::CalleeVirtualInterfaceNonblockingWrites>(call);
  llvm::SetVector<Attribute> keys;
  for (ArrayAttr written : {memberPart, memberWhole, memberMethod})
    if (written)
      keys.insert(written.begin(), written.end());
  for (Attribute key : keys) {
    if (only && !only->contains(key))
      continue;
    SmallVector<Value> instances;
    forEachVirtualInterfaceInstanceMember(key, location, [&](Value member) {
      if (isa<sim::RefType>(member.getType()))
        instances.push_back(member);
    });
    for (Value member : instances)
      record(member, contains(memberPart, key), contains(memberWhole, key),
             contains(memberNonblocking, key),
             /*certain=*/instances.size() == 1);
  }
}

FailureOr<Value> UnitLowering::lowerCall(semantic::SVCallExpressionOp op) {
  if (nestedObjectCall != op &&
      sim::has<sim::metadata::RandomNestedStateField>(op))
    return lowerNestedObjectValue(op, /*lvalue=*/false);
  if (observesImplicitEvent() && isConstantSizeQueryCall(op))
    recordUnevaluatedReads(op);
  const bool reportingCall = reportsCalleeReads(op);
  auto retainCallSite = [&](auto lowered) {
    if (auto site = sim::get<sim::metadata::VpiCallSite>(op))
      sim::set<sim::metadata::VpiCallSite>(lowered, site);
    if (reportingCall &&
        isa<sim::SimCallOp, sim::SimClassDirectCallOp,
            sim::SimClassVirtualCallOp>(lowered.getOperation()))
      sim::mark<sim::metadata::ReportsCalleeReads>(lowered);
    if (isa<sim::SimCallOp>(lowered.getOperation()))
      markInsensitive(lowered);
    if (hasVPIFrameInstrumentation() &&
        isa<sim::SimCallOp, sim::SimClassDirectCallOp,
            sim::SimClassVirtualCallOp, sim::SimDPICallOp>(
            lowered.getOperation())) {
      SmallVector<Value> observed;
      for (const VPIFrameScope &frame : vpiFrameScopes)
        llvm::append_range(observed, frame.observedRefs);
      if (!observed.empty()) {
        OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointAfter(lowered);
        SmallVector<Attribute> endings;
        for (auto [depth, frame] : llvm::enumerate(vpiFrameScopes)) {
          SmallVector<int64_t> targets;
          for (const ControlScope &control : controlScopes)
            if (control.vpiFrameDepth <= depth)
              targets.push_back(control.targetID);
          Attribute targetSet = builder.getDenseI64ArrayAttr(targets);
          endings.append(frame.observedRefs.size(), targetSet);
        }
        sim::SimVPICallObservationOp::create(
            builder, lowered.getLoc(), observed, builder.getArrayAttr(endings));
      }
    }
    return lowered;
  };

  Location location = getSemanticLocation(op);
  // A deferred report owns a separate snapshot of each input (IEEE
  // 1800-2023 7.7, 13.5.1, 16.4). Its single call can take that copy,
  // even when the callee modifies the formal.
  auto inputValue = [&](Operation *actual, Value value) {
    if (deferredReport && expressionCaptures.lookup(actual) == value)
      return value;
    return cloneSequentialValue(value, location);
  };
  SmallVector<Operation *> children = getChildren(op);
  // IEEE 1800-2023 9.4.2, 9.4.3: an event expression or wait condition
  // reading the messages of a mailbox, the keys of a semaphore or the status
  // of a process is evaluated again when they change. A method call of a
  // class object adds nothing to always_comb (9.2.2.2.1) or @* (9.4.2.2).
  auto recordBuiltinStateRead = [&](Value receiver) {
    if (!observesBuiltinState())
      return;
    if (isa<sim::ProcessType>(receiver.getType()))
      recordSensitivity(sim::SimManagedWatchOp::create(
          builder, location, sim::ManagedWatchType::get(function.getContext()),
          receiver, sim::ManagedWatchKind::ProcessState));
    else
      recordContainerSizeRead(receiver, location);
  };
  StringRef referencedPath =
      authoredClassPath(op.getReferencedPath().value_or(""));
  if (referencedPath.starts_with("std::semaphore::")) {
    StringRef method = op.getCalleeName();
    if (children.empty())
      return emitError(location) << "semaphore method has no receiver",
             failure();
    FailureOr<Value> receiver = lowerExpression(children.front());
    if (failed(receiver) || !isa<sim::SemaphoreType>((*receiver).getType()))
      return failure();
    if (children.size() != 2)
      return emitError(location)
                 << "semaphore::" << method << " requires one key count",
             failure();
    FailureOr<Value> keys = lowerExpression(children[1]);
    keys = succeeded(keys) ? convert(*keys, builder.getI32Type(),
                                     isSignedNode(children[1]), location, true)
                           : FailureOr<Value>(failure());
    if (failed(keys))
      return failure();
    if (method == "put") {
      sim::SimSemaphorePutOp::create(builder, location, *receiver, *keys);
      return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                       builder.getBoolAttr(false))
          .getResult();
    }
    if (method == "try_get") {
      recordBuiltinStateRead(*receiver);
      Value success = sim::SimSemaphoreTryGetOp::create(builder, location,
                                                        *receiver, *keys);
      FailureOr<Type> resultType = getNormalizedSemanticType(op);
      return failed(resultType)
                 ? FailureOr<Value>(failure())
                 : convert(success, *resultType, false, location, true);
    }
    if (method == "get") {
      Block *attempt = addBlock();
      attempt->addArgument((*receiver).getType(), location);
      attempt->addArgument(builder.getI32Type(), location);
      Block *wait = addBlock();
      wait->addArgument((*receiver).getType(), location);
      wait->addArgument(builder.getI32Type(), location);
      Block *done = addBlock();
      cf::BranchOp::create(builder, location, attempt,
                           ValueRange{*receiver, *keys});
      setCurrent(attempt);
      Value success = sim::SimSemaphoreTryGetOp::create(
          builder, location, attempt->getArgument(0), attempt->getArgument(1));
      cf::CondBranchOp::create(builder, location, success, done, ValueRange{},
                               wait, attempt->getArguments());
      setCurrent(wait);
      sim::SimSuspendSemaphoreOp::create(
          builder, location, wait->getArgument(0), wait->getArgument(1),
          ValueRange{}, schedule::ContinuationSiteAttr{},
          sim::EventRegionAttr{}, done);
      setCurrent(done);
      return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                       builder.getBoolAttr(false))
          .getResult();
    }
    return emitError(location) << "unsupported semaphore method " << method,
           failure();
  }
  if (referencedPath.starts_with("std::mailbox#(")) {
    StringRef method = op.getCalleeName();
    if (children.empty()) {
      emitError(location) << "mailbox method has no receiver";
      return failure();
    }
    FailureOr<Value> receiver = lowerExpression(children.front());
    auto mailbox = succeeded(receiver)
                       ? dyn_cast<sim::MailboxType>((*receiver).getType())
                       : sim::MailboxType{};
    if (failed(receiver) || !mailbox)
      return failure();
    bool untyped = isa<sim::BoxType>(mailbox.getElementType());
    auto boxValue = [&](Value value, Operation *source) -> FailureOr<Value> {
      FailureOr<ContainerElementDescriptor> descriptor =
          describeContainerElement(value.getType(), location);
      if (failed(descriptor))
        return failure();
      if (auto semanticType = source->getAttrOfType<TypeAttr>("semantic_type"))
        descriptor->typeID = getStableTypeID(semanticType.getValue());
      Type arrayType =
          sim::DynamicArrayType::get(function.getContext(), value.getType());
      Value one = arith::ConstantIntOp::create(builder, location, 1, 64);
      Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
      Value array = sim::SimContainerCreateOp::create(
          builder, location, arrayType, one, descriptor->typeID,
          descriptor->kind, descriptor->flags, descriptor->valueSize,
          descriptor->alignment, descriptor->bitWidth,
          builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
          builder.getDenseI32ArrayAttr(descriptor->traceKinds),
          sim::ContainerKind::DynamicArray, 0);
      sim::SimContainerWriteOp::create(builder, location, array, zero,
                                       inputValue(source, value));
      if (auto binding = sim::get<sim::metadata::VpiBoxType>(source))
        sim::SimBoxBindTypeOp::create(builder, location, array, binding);
      return sim::SimBoxPackOp::create(builder, location,
                                       sim::BoxType::get(function.getContext()),
                                       array)
          .getResult();
    };
    auto boxMatches = [&](Value box, Type type,
                          Operation *destination) -> FailureOr<Value> {
      FailureOr<ContainerElementDescriptor> descriptor =
          describeContainerElement(type, location);
      if (failed(descriptor))
        return failure();
      if (auto semanticType =
              destination->getAttrOfType<TypeAttr>("semantic_type"))
        descriptor->typeID = getStableTypeID(semanticType.getValue());
      return sim::SimBoxIsTypeOp::create(builder, location, builder.getI1Type(),
                                         box, descriptor->typeID)
          .getResult();
    };
    auto unboxValue = [&](Value box, Type type) -> Value {
      Type arrayType = sim::DynamicArrayType::get(function.getContext(), type);
      Value array =
          sim::SimBoxCastOp::create(builder, location, arrayType, box);
      Value zero = arith::ConstantIntOp::create(builder, location, 0, 64);
      return sim::SimContainerReadOp::create(builder, location, type, array,
                                             zero);
    };
    if (method == "num") {
      if (children.size() != 1) {
        emitError(location) << "mailbox::num accepts no arguments";
        return failure();
      }
      recordBuiltinStateRead(*receiver);
      Value count = sim::SimMailboxNumOp::create(builder, location, *receiver);
      FailureOr<Type> resultType = getNormalizedSemanticType(op);
      return failed(resultType)
                 ? FailureOr<Value>(failure())
                 : convert(count, *resultType, true, location, true);
    }
    if (method == "try_put") {
      if (children.size() != 2) {
        emitError(location) << "mailbox::try_put requires one message";
        return failure();
      }
      recordBuiltinStateRead(*receiver);
      FailureOr<Value> value = lowerExpression(children[1]);
      value = succeeded(value)
                  ? (untyped ? boxValue(*value, children[1])
                             : convert(*value, mailbox.getElementType(),
                                       isSignedNode(children[1]), location))
                  : FailureOr<Value>(failure());
      if (failed(value))
        return failure();
      Value success = sim::SimMailboxTryPutOp::create(
          builder, location, *receiver, cloneSequentialValue(*value, location));
      FailureOr<Type> resultType = getNormalizedSemanticType(op);
      return failed(resultType)
                 ? FailureOr<Value>(failure())
                 : convert(success, *resultType, false, location, true);
    }
    if (method == "put") {
      if (children.size() != 2) {
        emitError(location) << "mailbox::put requires one message";
        return failure();
      }
      FailureOr<Value> value = lowerExpression(children[1]);
      value = succeeded(value)
                  ? (untyped ? boxValue(*value, children[1])
                             : convert(*value, mailbox.getElementType(),
                                       isSignedNode(children[1]), location))
                  : FailureOr<Value>(failure());
      if (failed(value))
        return failure();
      Value held = inputValue(children[1], *value);
      Block *retry = addBlock();
      retry->addArgument(mailbox, location);
      retry->addArgument(held.getType(), location);
      Block *wait = addBlock();
      wait->addArgument(mailbox, location);
      wait->addArgument(held.getType(), location);
      Block *done = addBlock();
      cf::BranchOp::create(builder, location, retry,
                           ValueRange{*receiver, held});
      setCurrent(retry);
      Value success = sim::SimMailboxTryPutOp::create(
          builder, location, retry->getArgument(0), retry->getArgument(1));
      cf::CondBranchOp::create(builder, location, success, done, ValueRange{},
                               wait, retry->getArguments());
      setCurrent(wait);
      sim::SimSuspendMailboxOp::create(
          builder, location, wait->getArgument(0),
          sim::MailboxWaitKind::NotFull, wait->getArguments(),
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, retry);
      setCurrent(done);
      return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                       builder.getBoolAttr(false))
          .getResult();
    }
    if (method == "try_peek" || method == "try_get") {
      if (children.size() != 2) {
        emitError(location)
            << "mailbox::" << method << " requires one output argument";
        return failure();
      }
      recordBuiltinStateRead(*receiver);
      FailureOr<Value> destination = lowerWriteTarget(children[1]);
      if (failed(destination))
        return failure();
      Type destinationType = getReferenceElementType(*destination);
      if (!destinationType) {
        emitError(location)
            << "mailbox::" << method << " output is not assignable";
        return failure();
      }
      if (untyped) {
        auto peek = sim::SimMailboxTryPeekOp::create(
            builder, location,
            TypeRange{builder.getI1Type(), mailbox.getElementType()},
            *receiver);
        FailureOr<Value> matches =
            boxMatches(peek.getValue(), destinationType, children[1]);
        if (failed(matches))
          return failure();
        Value accepted = arith::AndIOp::create(builder, location,
                                               peek.getSuccess(), *matches);
        Value zero = arith::ConstantIntOp::create(builder, location, 0, 32);
        Value one = arith::ConstantIntOp::create(builder, location, 1, 32);
        Value mismatch =
            arith::ConstantIntOp::create(builder, location, -1, 32);
        Value presentStatus =
            arith::SelectOp::create(builder, location, *matches, one, mismatch);
        Value status = arith::SelectOp::create(
            builder, location, peek.getSuccess(), presentStatus, zero);
        Block *store = addBlock();
        Block *resume = addBlock();
        Value finalStatus = resume->addArgument(builder.getI32Type(), location);
        cf::CondBranchOp::create(builder, location, accepted, store,
                                 ValueRange{}, resume, ValueRange{status});
        setCurrent(store);
        Value box = peek.getValue();
        if (method == "try_get") {
          // The message may still be kept for a process blocked in peek.
          auto get = sim::SimMailboxTryGetOp::create(
              builder, location,
              TypeRange{builder.getI1Type(), mailbox.getElementType()},
              *receiver);
          box = get.getValue();
          Block *taken = addBlock();
          cf::CondBranchOp::create(builder, location, get.getSuccess(), taken,
                                   ValueRange{}, resume, ValueRange{zero});
          setCurrent(taken);
        }
        Value value = unboxValue(box, destinationType);
        if (failed(storeReference(
                *destination, cloneSequentialValue(value, location), location)))
          return failure();
        cf::BranchOp::create(builder, location, resume, ValueRange{one});
        setCurrent(resume);
        FailureOr<Type> resultType = getNormalizedSemanticType(op);
        return failed(resultType)
                   ? FailureOr<Value>(failure())
                   : convert(finalStatus, *resultType, true, location, true);
      }
      Value success;
      Value value;
      if (method == "try_peek") {
        auto read = sim::SimMailboxTryPeekOp::create(
            builder, location,
            TypeRange{builder.getI1Type(), mailbox.getElementType()},
            *receiver);
        success = read.getSuccess();
        value = read.getValue();
      } else {
        auto read = sim::SimMailboxTryGetOp::create(
            builder, location,
            TypeRange{builder.getI1Type(), mailbox.getElementType()},
            *receiver);
        success = read.getSuccess();
        value = read.getValue();
      }
      Block *store = addBlock();
      Block *resume = addBlock();
      cf::CondBranchOp::create(builder, location, success, store, ValueRange{},
                               resume, ValueRange{});
      setCurrent(store);
      FailureOr<Value> converted =
          convert(cloneSequentialValue(value, location), destinationType, false,
                  location, isSignedNode(children[1]));
      if (failed(converted) ||
          failed(storeReference(*destination, *converted, location)))
        return failure();
      cf::BranchOp::create(builder, location, resume);
      setCurrent(resume);
      FailureOr<Type> resultType = getNormalizedSemanticType(op);
      return failed(resultType)
                 ? FailureOr<Value>(failure())
                 : convert(success, *resultType, false, location, true);
    }
    if (method == "peek" || method == "get") {
      if (children.size() != 2) {
        emitError(location)
            << "mailbox::" << method << " requires one output argument";
        return failure();
      }
      FailureOr<Value> destination = lowerWriteTarget(children[1]);
      if (failed(destination))
        return failure();
      Type destinationType = getReferenceElementType(*destination);
      if (!destinationType) {
        emitError(location)
            << "mailbox::" << method << " output is not assignable";
        return failure();
      }
      // The blocks below name the message selected here (15.4.5) directly
      // instead of taking it as an argument, which would hide the storage it is
      // part of: a 2-state member of an untagged union has to clear the X and Z
      // bits that a 4-state member left there (6.11.2, 7.3).
      if (untyped) {
        Block *retry = addBlock();
        retry->addArgument(mailbox, location);
        Block *wait = addBlock();
        wait->addArgument(mailbox, location);
        Block *check = addBlock();
        check->addArgument(mailbox.getElementType(), location);
        check->addArgument(mailbox, location);
        Block *store = addBlock();
        store->addArgument(mailbox.getElementType(), location);
        store->addArgument(mailbox, location);
        Block *mismatch = addBlock();
        Block *done = addBlock();
        cf::BranchOp::create(builder, location, retry, ValueRange{*receiver});
        setCurrent(retry);
        auto peek = sim::SimMailboxTryPeekOp::create(
            builder, location,
            TypeRange{builder.getI1Type(), mailbox.getElementType()},
            retry->getArgument(0));
        cf::CondBranchOp::create(
            builder, location, peek.getSuccess(), check,
            ValueRange{peek.getValue(), retry->getArgument(0)}, wait,
            retry->getArguments());
        setCurrent(wait);
        sim::SimSuspendMailboxOp::create(
            builder, location, wait->getArgument(0),
            method == "get" ? sim::MailboxWaitKind::NotEmpty
                            : sim::MailboxWaitKind::Peek,
            wait->getArguments(), schedule::ContinuationSiteAttr{},
            sim::EventRegionAttr{}, retry);
        setCurrent(check);
        FailureOr<Value> matches =
            boxMatches(check->getArgument(0), destinationType, children[1]);
        if (failed(matches))
          return failure();
        cf::CondBranchOp::create(builder, location, *matches, store,
                                 check->getArguments(), mismatch, ValueRange{});
        setCurrent(mismatch);
        sim::SimErrorOp::create(builder, location,
                                function.getBody().front().getArgument(0));
        cf::BranchOp::create(builder, location, done);
        setCurrent(store);
        Value box = store->getArgument(0);
        if (method == "get") {
          auto get = sim::SimMailboxTryGetOp::create(
              builder, location,
              TypeRange{builder.getI1Type(), mailbox.getElementType()},
              store->getArgument(1));
          box = get.getValue();
          // Wait while the message is kept for a process blocked in peek.
          Block *taken = addBlock();
          cf::CondBranchOp::create(builder, location, get.getSuccess(), taken,
                                   ValueRange{}, wait,
                                   ValueRange{store->getArgument(1)});
          setCurrent(taken);
        }
        Value value = unboxValue(box, destinationType);
        if (failed(storeReference(
                *destination, cloneSequentialValue(value, location), location)))
          return failure();
        cf::BranchOp::create(builder, location, done);
        setCurrent(done);
        return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                         builder.getBoolAttr(false))
            .getResult();
      }
      Block *retry = addBlock();
      retry->addArgument(mailbox, location);
      Block *wait = addBlock();
      wait->addArgument(mailbox, location);
      Block *store = addBlock();
      store->addArgument(mailbox.getElementType(), location);
      Block *done = addBlock();
      cf::BranchOp::create(builder, location, retry, ValueRange{*receiver});
      setCurrent(retry);
      Value success;
      Value value;
      if (method == "peek") {
        auto read = sim::SimMailboxTryPeekOp::create(
            builder, location,
            TypeRange{builder.getI1Type(), mailbox.getElementType()},
            retry->getArgument(0));
        success = read.getSuccess();
        value = read.getValue();
      } else {
        auto read = sim::SimMailboxTryGetOp::create(
            builder, location,
            TypeRange{builder.getI1Type(), mailbox.getElementType()},
            retry->getArgument(0));
        success = read.getSuccess();
        value = read.getValue();
      }
      cf::CondBranchOp::create(builder, location, success, store,
                               ValueRange{value}, wait, retry->getArguments());
      setCurrent(wait);
      sim::SimSuspendMailboxOp::create(
          builder, location, wait->getArgument(0),
          method == "get" ? sim::MailboxWaitKind::NotEmpty
                          : sim::MailboxWaitKind::Peek,
          wait->getArguments(), schedule::ContinuationSiteAttr{},
          sim::EventRegionAttr{}, retry);
      setCurrent(store);
      FailureOr<Value> converted =
          convert(cloneSequentialValue(store->getArgument(0), location),
                  destinationType, false, location, isSignedNode(children[1]));
      if (failed(converted) ||
          failed(storeReference(*destination, *converted, location)))
        return failure();
      cf::BranchOp::create(builder, location, done);
      setCurrent(done);
      return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                       builder.getBoolAttr(false))
          .getResult();
    }
    unsupported(op);
    return failure();
  }
  if (referencedPath.starts_with("std::process::")) {
    StringRef method =
        referencedPath.drop_front(StringRef("std::process::").size());
    auto dummyResult = [&]() -> Value {
      return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                       builder.getBoolAttr(false));
    };
    if (method == "self") {
      if (!children.empty()) {
        emitError(location) << "process::self requires no arguments";
        return failure();
      }
      return sim::SimProcessCurrentOp::create(builder, location).getResult();
    }
    if (method == "status") {
      if (children.size() != 1) {
        emitError(location) << "process::status requires one receiver";
        return failure();
      }
      FailureOr<Value> receiver = lowerExpression(children.front());
      FailureOr<Type> resultType = getNormalizedSemanticType(op);
      if (failed(receiver) || failed(resultType) ||
          !isa<sim::ProcessType>((*receiver).getType()))
        return failure();
      recordBuiltinStateRead(*receiver);
      Value status = sim::SimProcessStatusOp::create(
          builder, location, builder.getI32Type(), *receiver);
      return convert(status, *resultType, true, location, true);
    }
    if (method == "get_randstate" || method == "set_randstate" ||
        method == "srandom") {
      size_t expectedChildren = method == "get_randstate" ? 1 : 2;
      if (children.size() != expectedChildren) {
        emitError(location)
            << "process::" << method << " has malformed method arguments";
        return failure();
      }
      FailureOr<Value> receiver = lowerExpression(children.front());
      if (failed(receiver) || !isa<sim::ProcessType>((*receiver).getType())) {
        emitError(location)
            << "process::" << method << " receiver is not a process object";
        return failure();
      }
      Type i64 = builder.getI64Type();
      Type stringType = sim::StringType::get(function.getContext());
      if (method == "get_randstate") {
        auto state =
            sim::SimProcessRandomStateOp::create(builder, location, *receiver);
        Value stateText = sim::SimStringFormatIntegerOp::create(
            builder, location, stringType, state.getState(),
            sim::RadixAttr::get(builder.getContext(), sim::Radix::Hex),
            builder.getBoolAttr(false));
        Value separator = sim::SimStringLiteralOp::create(
            builder, location, stringType, builder.getStringAttr(":"));
        Value incrementText = sim::SimStringFormatIntegerOp::create(
            builder, location, stringType, state.getIncrement(),
            sim::RadixAttr::get(builder.getContext(), sim::Radix::Hex),
            builder.getBoolAttr(false));
        return sim::SimStringConcatOp::create(
                   builder, location, stringType,
                   ValueRange{stateText, separator, incrementText})
            .getResult();
      }
      FailureOr<Value> argument = lowerExpression(children[1]);
      if (failed(argument))
        return failure();
      if (method == "srandom") {
        argument = convert(*argument, builder.getI32Type(),
                           isSignedNode(children[1]), location);
        if (failed(argument))
          return failure();
        Value seed = arith::ExtUIOp::create(builder, location, i64, *argument);
        Value increment = arith::ConstantOp::create(
            builder, location, i64,
            builder.getIntegerAttr(
                i64, APInt(64, TALOS_RT_RANDOM_DEFAULT_INCREMENT)));
        Value multiplier = arith::ConstantOp::create(
            builder, location, i64,
            builder.getIntegerAttr(i64, APInt(64, TALOS_RT_RANDOM_MULTIPLIER)));
        Value state = arith::AddIOp::create(builder, location, increment, seed);
        state = arith::MulIOp::create(builder, location, state, multiplier);
        state = arith::AddIOp::create(builder, location, state, increment);
        sim::SimProcessSetRandomStateOp::create(builder, location, *receiver,
                                                state, increment);
        return dummyResult();
      }
      if (!isa<sim::StringType>((*argument).getType())) {
        emitError(location)
            << "process::set_randstate argument is not a string";
        return failure();
      }
      auto old =
          sim::SimProcessRandomStateOp::create(builder, location, *receiver);
      Type i32 = builder.getI32Type();
      Value cursor = arith::ConstantOp::create(builder, location, i32,
                                               builder.getI32IntegerAttr(0));
      auto stateField = sim::SimStringScanFieldOp::create(
          builder, location, TypeRange{stringType, i32, i32}, *argument, cursor,
          builder.getStringAttr(""), static_cast<uint32_t>('x'), 0);
      auto incrementField = sim::SimStringScanFieldOp::create(
          builder, location, TypeRange{stringType, i32, i32}, *argument,
          stateField.getNextCursor(), builder.getStringAttr(":"),
          static_cast<uint32_t>('x'), 0);
      Value parsedState = sim::SimStringParseIntegerOp::create(
          builder, location, i64, stateField.getField(),
          sim::RadixAttr::get(builder.getContext(), sim::Radix::Hex));
      Value parsedIncrement = sim::SimStringParseIntegerOp::create(
          builder, location, i64, incrementField.getField(),
          sim::RadixAttr::get(builder.getContext(), sim::Radix::Hex));
      Value zero = arith::ConstantOp::create(builder, location, i32,
                                             builder.getI32IntegerAttr(0));
      Value stateMatched =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                stateField.getOk(), zero);
      Value incrementMatched =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                incrementField.getOk(), zero);
      Value matched = arith::AndIOp::create(builder, location, stateMatched,
                                            incrementMatched);
      Value state = arith::SelectOp::create(builder, location, matched,
                                            parsedState, old.getState());
      Value increment = arith::SelectOp::create(
          builder, location, matched, parsedIncrement, old.getIncrement());
      sim::SimProcessSetRandomStateOp::create(builder, location, *receiver,
                                              state, increment);
      return dummyResult();
    }
    if (method == "await") {
      if (children.size() != 1) {
        emitError(location) << "process::await requires one receiver";
        return failure();
      }
      FailureOr<Value> receiver = lowerExpression(children.front());
      if (failed(receiver) || !isa<sim::ProcessType>((*receiver).getType()))
        return failure();
      // IEEE 1800-2023 9.7: a process cannot await its own termination,
      // which would never come; report the error instead of waiting.
      Block *self = addBlock();
      Block *wait = addBlock();
      Block *continuation = addBlock();
      Value current = sim::SimProcessCurrentOp::create(builder, location);
      cf::CondBranchOp::create(
          builder, location,
          sim::SimProcessEqualOp::create(builder, location, *receiver, current),
          self, wait);
      setCurrent(self);
      emitRuntimeError(location, "a process cannot await its own termination");
      cf::BranchOp::create(builder, location, continuation);
      setCurrent(wait);
      sim::SimSuspendAwaitOp::create(builder, location, *receiver, ValueRange{},
                                     schedule::ContinuationSiteAttr{},
                                     sim::EventRegionAttr{}, continuation);
      setCurrent(continuation);
      return dummyResult();
    }
    std::optional<sim::ProcessControlKind> kind =
        llvm::StringSwitch<std::optional<sim::ProcessControlKind>>(method)
            .Case("kill", sim::ProcessControlKind::Kill)
            .Case("suspend", sim::ProcessControlKind::Suspend)
            .Case("resume", sim::ProcessControlKind::Resume)
            .Default(std::nullopt);
    if (kind) {
      if (children.size() != 1) {
        emitError(location)
            << "process::" << method << " requires one receiver";
        return failure();
      }
      FailureOr<Value> receiver = lowerExpression(children.front());
      if (failed(receiver) || !isa<sim::ProcessType>((*receiver).getType()))
        return failure();
      Block *continuation = addBlock();
      // IEEE 1800-2023 9.7: a function cannot suspend its own execution.
      if (*kind == sim::ProcessControlKind::Suspend &&
          function.getEntryKind() == sim::EntryKind::Function) {
        Block *self = addBlock();
        Block *control = addBlock();
        Value current = sim::SimProcessCurrentOp::create(builder, location);
        cf::CondBranchOp::create(builder, location,
                                 sim::SimProcessEqualOp::create(
                                     builder, location, *receiver, current),
                                 self, control);
        setCurrent(self);
        emitRuntimeError(location, "a function cannot suspend its own process");
        cf::BranchOp::create(builder, location, continuation);
        setCurrent(control);
      }
      sim::SimProcessControlOp::create(
          builder, location, *kind, *receiver, ValueRange{},
          schedule::ContinuationSiteAttr{}, continuation);
      setCurrent(continuation);
      return dummyResult();
    }
  }
  if (sim::has<sim::metadata::Randomize>(op) ||
      sim::has<sim::metadata::RandomizeDispatch>(op) ||
      sim::has<sim::metadata::RandomizeNestedDispatch>(op))
    return lowerRandomize(op);
  StringRef covergroupMethod = op.getCalleeName();
  if ((covergroupMethod == "sample" || covergroupMethod == "start" ||
       covergroupMethod == "stop" || covergroupMethod == "set_inst_name" ||
       covergroupMethod == "get_inst_coverage" ||
       covergroupMethod == "get_coverage"))
    if (auto covergroup = findSemanticCovergroup(op))
      return lowerCovergroupCall(op, covergroup);
  if (op.getIsSystemCall() && op.getCalleeName() == "index" &&
      children.size() == 1) {
    auto path = children.front()->getAttrOfType<StringAttr>("referenced_path");
    if (path) {
      auto found = iteratorIndices.find(path.getValue());
      if (found != iteratorIndices.end()) {
        FailureOr<Type> resultType = getNormalizedSemanticType(op);
        if (failed(resultType))
          return failure();
        return convert(found->second, *resultType, true, location, true);
      }
    }
  }
  bool stringBuiltin = false;
  bool containerBuiltin = false;
  bool associativeBuiltin = false;
  // A sequence receiver (`s.triggered`, 16.13.6) has no value type.
  if (op.getIsSystemCall() && !op.getCalleeName().starts_with("$") &&
      !children.empty() && !sim::has<sim::metadata::RandMode>(op) &&
      !sim::has<sim::metadata::ConstraintMode>(op) &&
      !isa<semantic::SVAssertionInstanceExpressionOp>(
          op.getHasIteratorExpression() ? children.back() : children.front())) {
    Operation *receiverNode =
        op.getHasIteratorExpression() ? children.back() : children.front();
    FailureOr<Type> receiverType = queryNormalizedSemanticType(receiverNode);
    stringBuiltin =
        succeeded(receiverType) && isa<sim::StringType>(*receiverType);
    containerBuiltin =
        succeeded(receiverType) &&
        isa<sim::DynamicArrayType, sim::QueueType, sim::UnpackedArrayType>(
            *receiverType);
    associativeBuiltin =
        succeeded(receiverType) && isa<sim::AssocArrayType>(*receiverType);
  }
  if (sim::has<sim::metadata::RandMode>(op) ||
      (op.getIsSystemCall() && op.getCalleeName() == "rand_mode")) {
    if (children.empty() || children.size() > 2) {
      emitError(location) << "rand_mode expects a receiver and optional on/off "
                             "argument";
      return failure();
    }
    auto propertyIndexAttr = sim::get<sim::metadata::RandModeProperty>(op);
    auto staticStorageAttr = sim::get<sim::metadata::RandModeStaticStorage>(op);
    auto staticDispatchAttr =
        sim::get<sim::metadata::RandModeStaticDispatch>(op);
    auto arrayTypeAttr = sim::get<sim::metadata::RandModeArrayType>(op);
    auto arrayModeField = sim::get<sim::metadata::RandModeArrayField>(op);
    auto arrayModeStorage = sim::get<sim::metadata::RandModeArrayStorage>(op);
    auto structureDepth = sim::get<sim::metadata::RandModeStructDepth>(op);
    auto selectionMask = sim::get<sim::metadata::RandModeSelectionMask>(op);
    auto ancestorMask = sim::get<sim::metadata::RandModeAncestorMask>(op);
    auto familyMask = sim::get<sim::metadata::RandModeFamilyMask>(op);
    auto structureElementFields =
        sim::get<sim::metadata::RandModeStructElementFields>(op);
    if (structureDepth || selectionMask || ancestorMask || familyMask) {
      if (!structureDepth || structureDepth.getValue().isNegative() ||
          structureDepth.getValue().getActiveBits() > 32 || !selectionMask ||
          !ancestorMask || !familyMask ||
          selectionMask.getValue().getBitWidth() != 64 ||
          ancestorMask.getValue().getBitWidth() != 64 ||
          familyMask.getValue().getBitWidth() != 64 ||
          (!propertyIndexAttr && !staticStorageAttr)) {
        emitError(location) << "structure rand_mode metadata is malformed";
        return failure();
      }
    }
    if (static_cast<bool>(arrayTypeAttr) !=
        static_cast<bool>(arrayModeField || arrayModeStorage)) {
      emitError(location) << "array rand_mode metadata is malformed";
      return failure();
    }
    if ((propertyIndexAttr && staticStorageAttr) ||
        ((propertyIndexAttr || staticStorageAttr) && staticDispatchAttr)) {
      emitError(location) << "rand_mode metadata is malformed";
      return failure();
    }
    if (!propertyIndexAttr && !staticStorageAttr && children.size() != 2) {
      emitError(location) << "class-wide rand_mode requires an on/off argument";
      return failure();
    }
    Operation *receiverNode = children.front();
    SmallVector<Operation *> arrayIndices;
    while (auto selection =
               dyn_cast<semantic::SVElementSelectExpressionOp>(receiverNode)) {
      auto operands = getChildren(selection);
      if (!arrayTypeAttr || operands.size() != 2) {
        emitError(location) << "selected rand_mode has no array mode inventory";
        return failure();
      }
      arrayIndices.push_back(operands.back());
      receiverNode = operands.front();
    }
    std::reverse(arrayIndices.begin(), arrayIndices.end());
    if (structureDepth)
      for (uint64_t depth = 0; depth < structureDepth.getValue().getZExtValue();
           ++depth) {
        auto operands = getChildren(receiverNode);
        if (!isa<semantic::SVMemberAccessExpressionOp>(receiverNode) ||
            operands.size() != 1) {
          emitError(location)
              << "structure rand_mode receiver path is malformed";
          return failure();
        }
        receiverNode = operands.front();
      }
    bool implicitThisProperty = false;
    if (propertyIndexAttr || staticStorageAttr) {
      auto member =
          dyn_cast<semantic::SVMemberAccessExpressionOp>(receiverNode);
      auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(receiverNode);
      SmallVector<Operation *> memberChildren =
          member ? getChildren(member) : SmallVector<Operation *>{};
      bool classQualifiedStatic = staticStorageAttr && named;
      implicitThisProperty = propertyIndexAttr && named && thisObject;
      if ((!member && !classQualifiedStatic && !implicitThisProperty) ||
          memberChildren.size() > 1 ||
          (propertyIndexAttr && member && memberChildren.empty())) {
        emitError(location) << "property rand_mode has no object receiver";
        return failure();
      }
      if (classQualifiedStatic || implicitThisProperty ||
          memberChildren.empty())
        receiverNode = nullptr;
      else
        receiverNode = memberChildren.front();
    }
    Value loweredReceiver;
    if (implicitThisProperty) {
      loweredReceiver = thisObject;
    } else if (receiverNode) {
      FailureOr<Value> receiver = lowerExpression(receiverNode);
      if (failed(receiver))
        return failure();
      loweredReceiver = *receiver;
    }
    auto objectType =
        loweredReceiver
            ? dyn_cast<sim::ClassHandleType>(loweredReceiver.getType())
            : sim::ClassHandleType{};
    if ((receiverNode || implicitThisProperty) && !objectType) {
      emitError(location) << "rand_mode receiver is not a class object";
      return failure();
    }
    Type i64 = builder.getI64Type();
    auto staticModeReference = [&](uint64_t storage) {
      return staticRandomizationMode(storage, i64, location);
    };

    SmallVector<Value> loweredIndices;
    for (Operation *index : arrayIndices) {
      FailureOr<Value> value = lowerExpression(index);
      auto sourceType = index->getAttrOfType<TypeAttr>("semantic_type");
      FailureOr<Value> normalized =
          succeeded(value)
              ? toArrayIndex(*value,
                             sourceType &&
                                 isSignedSemanticType(sourceType.getValue()),
                             location)
              : FailureOr<Value>(failure());
      if (failed(normalized))
        return failure();
      loweredIndices.push_back(*normalized);
    }

    FailureOr<Value> setterEnabled;
    if (children.size() == 2) {
      FailureOr<Value> argument = lowerExpression(children.back());
      setterEnabled = succeeded(argument) ? truthValue(*argument, location)
                                          : FailureOr<Value>(failure());
      if (failed(setterEnabled))
        return failure();
    }

    if (staticStorageAttr && !arrayTypeAttr && !selectionMask) {
      APInt storage = staticStorageAttr.getValue();
      if (storage.isNegative() || storage.getActiveBits() > 63) {
        emitError(location) << "static property rand_mode storage is malformed";
        return failure();
      }
      Value reference = staticModeReference(storage.getZExtValue());
      Value zero = arith::ConstantOp::create(builder, location, i64,
                                             builder.getI64IntegerAttr(0));
      if (children.size() == 2) {
        Value mode = arith::SelectOp::create(
            builder, location, *setterEnabled, zero,
            arith::ConstantOp::create(builder, location, i64,
                                      builder.getI64IntegerAttr(1)));
        sim::SimRefStoreOp::create(builder, location, mode, reference);
        return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                         builder.getBoolAttr(false))
            .getResult();
      }
      Value mode = loadRandomizationMode(reference, location);
      Value enabled = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, mode, zero);
      FailureOr<Type> resultType = getNormalizedSemanticType(op);
      if (failed(resultType))
        return failure();
      return convert(enabled, *resultType, false, location);
    }

    if (!staticStorageAttr && !receiverNode && !implicitThisProperty) {
      emitError(location) << "rand_mode receiver is not a class object";
      return failure();
    }
    sim::SimClassDeclOp declaration =
        objectType ? lookupNearestSymbolFrom<sim::SimClassDeclOp>(
                         function, objectType.getClassName())
                   : sim::SimClassDeclOp{};
    while (declaration &&
           !sim::has<sim::metadata::RandomModeField>(declaration)) {
      if (!declaration.getBaseAttr())
        break;
      declaration = lookupNearestSymbolFrom<sim::SimClassDeclOp>(
          function, declaration.getBaseAttr());
    }
    auto modeField = declaration
                         ? sim::get<sim::metadata::RandomModeField>(declaration)
                         : FlatSymbolRefAttr{};
    if (!staticStorageAttr && (!declaration || !modeField)) {
      emitError(location) << "rand_mode receiver has no mode state";
      return failure();
    }
    Value reference;
    if (staticStorageAttr) {
      APInt storage = staticStorageAttr.getValue();
      if (storage.isNegative() || storage.getActiveBits() > 63) {
        emitError(location) << "static property rand_mode storage is malformed";
        return failure();
      }
      reference = staticModeReference(storage.getZExtValue());
    } else {
      Type referenceType = sim::ManagedRefType::get(function.getContext(), i64,
                                                    objectType.getClassName());
      reference = sim::SimClassFieldRefOp::create(
          builder, location, referenceType, loweredReceiver, modeField);
    }
    uint64_t propertyBit = staticStorageAttr ? 1 : 0;
    if (propertyIndexAttr) {
      APInt propertyIndex = propertyIndexAttr.getValue();
      if (propertyIndex.isNegative() || propertyIndex.getActiveBits() > 64 ||
          propertyIndex.getZExtValue() >= 64) {
        emitError(location) << "property rand_mode index is malformed";
        return failure();
      }
      propertyBit = uint64_t{1} << propertyIndex.getZExtValue();
    }
    if (selectionMask)
      propertyBit = selectionMask.getValue().getZExtValue();
    uint64_t ancestorBits =
        ancestorMask ? ancestorMask.getValue().getZExtValue() : 0;
    auto constantMode = [&](uint64_t bits) -> Value {
      return arith::ConstantOp::create(
          builder, location, i64, builder.getIntegerAttr(i64, APInt(64, bits)));
    };
    auto materializeAncestorModes = [&](Value oldMode) -> Value {
      if (!ancestorBits)
        return oldMode;
      Value disabled = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne,
          arith::AndIOp::create(builder, location, oldMode,
                                constantMode(ancestorBits)),
          constantMode(0));
      Value inherited = arith::OrIOp::create(
          builder, location, oldMode,
          constantMode(familyMask.getValue().getZExtValue()));
      return arith::SelectOp::create(builder, location, disabled, inherited,
                                     oldMode);
    };
    if (arrayTypeAttr) {
      auto layout = getFixedRandomArrayLayout(arrayTypeAttr.getValue());
      if (!layout ||
          static_cast<bool>(arrayModeField) ==
              static_cast<bool>(arrayModeStorage) ||
          !propertyBit ||
          (arrayModeField && (!objectType || !propertyIndexAttr)) ||
          (arrayModeStorage && !staticStorageAttr) ||
          (arrayModeStorage &&
           (arrayModeStorage.getValue().isNegative() ||
            arrayModeStorage.getValue().getActiveBits() > 63))) {
        emitError(location) << "array rand_mode metadata is malformed";
        return failure();
      }
      Type bitmapType = builder.getIntegerType(layout->elementCount);
      Value bitmapReference;
      if (arrayModeField) {
        Type refType = sim::ManagedRefType::get(
            function.getContext(), bitmapType, objectType.getClassName());
        bitmapReference = sim::SimClassFieldRefOp::create(
            builder, location, refType, loweredReceiver, arrayModeField);
      } else {
        bitmapReference = staticRandomizationMode(
            arrayModeStorage.getValue().getZExtValue(), bitmapType, location);
      }
      auto bitmapConstant = [&](APInt value) -> Value {
        return arith::ConstantOp::create(
            builder, location, bitmapType,
            builder.getIntegerAttr(bitmapType, value));
      };
      Value bitmapZero = bitmapConstant(APInt(layout->elementCount, 0));
      if (arrayIndices.empty()) {
        if (children.size() != 2) {
          emitError(location)
              << "rand_mode() queries require a singular array element";
          return failure();
        }
        if (failed(storeReference(bitmapReference, bitmapZero, location)))
          return failure();
      } else {
        Value valid = arith::ConstantOp::create(
            builder, location, builder.getI1Type(), builder.getBoolAttr(true));
        Value offset = arith::ConstantOp::create(builder, location, i64,
                                                 builder.getI64IntegerAttr(0));
        // Bit zero describes the rightmost integral leaf in the logical
        // bitstream. Each source index contributes its distance from the
        // declared right bound, scaled by the remaining dimensions.
        Type selectedType = arrayTypeAttr.getValue();
        unsigned remaining = layout->elementCount;
        for (Value index : loweredIndices) {
          auto array = dyn_cast<sim::UnpackedArrayType>(selectedType);
          if (!array) {
            emitError(location)
                << "rand_mode selection is not an unpacked array element";
            return failure();
          }
          Value known;
          std::tie(index, known) = splitKnownBits(index, location);
          auto indexType = cast<IntegerType>(index.getType());
          auto indexConstant = [&](int64_t value) -> Value {
            return arith::ConstantOp::create(
                builder, location, indexType,
                builder.getIntegerAttr(
                    indexType, APInt(indexType.getWidth(),
                                     static_cast<uint64_t>(value), true)));
          };
          // Check the widened index before narrowing. Otherwise a large or
          // unknown index could accidentally select an existing mode bit.
          Value aboveLow = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::sge, index,
              indexConstant(std::min(array.getLeft(), array.getRight())));
          Value belowHigh = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::sle, index,
              indexConstant(std::max(array.getLeft(), array.getRight())));
          Value inRange =
              arith::AndIOp::create(builder, location, aboveLow, belowHigh);
          valid = arith::AndIOp::create(
              builder, location, valid,
              arith::AndIOp::create(builder, location, known, inRange));
          Value distance =
              array.getLeft() >= array.getRight()
                  ? arith::SubIOp::create(builder, location, index,
                                          indexConstant(array.getRight()))
                        .getResult()
                  : arith::SubIOp::create(builder, location,
                                          indexConstant(array.getRight()),
                                          index)
                        .getResult();
          remaining /= sim::getAggregateNumElements(array);
          Value ordinal =
              arith::TruncIOp::create(builder, location, i64, distance);
          ordinal = arith::MulIOp::create(
              builder, location, ordinal,
              arith::ConstantOp::create(builder, location, i64,
                                        builder.getI64IntegerAttr(remaining)));
          offset = arith::AddIOp::create(builder, location, offset, ordinal);
          selectedType = array.getElementType();
        }
        if (children.size() == 1 && isa<sim::UnpackedArrayType>(selectedType)) {
          emitError(location)
              << "rand_mode() queries require a singular array element";
          return failure();
        }
        FailureOr<Type> resultType = children.size() == 1
                                         ? getNormalizedSemanticType(op)
                                         : FailureOr<Type>(builder.getI1Type());
        if (failed(resultType))
          return failure();
        Block *active = addBlock();
        Block *inactive = addBlock();
        Block *done = addBlock();
        Value result = done->addArgument(*resultType, location);
        cf::CondBranchOp::create(builder, location, valid, active, ValueRange{},
                                 inactive, ValueRange{});
        setCurrent(inactive);
        Value falseBit = arith::ConstantOp::create(
            builder, location, builder.getI1Type(), builder.getBoolAttr(false));
        FailureOr<Value> falseResult =
            convert(falseBit, *resultType, false, location);
        if (failed(falseResult))
          return failure();
        cf::BranchOp::create(builder, location, done, ValueRange{*falseResult});
        setCurrent(active);
        FailureOr<Value> oldMode = loadReference(reference, location);
        FailureOr<Value> bitmap = loadReference(bitmapReference, location);
        if (failed(oldMode) || failed(bitmap))
          return failure();
        Value parentDisabled = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne,
            arith::AndIOp::create(
                builder, location, *oldMode,
                arith::ConstantOp::create(
                    builder, location, i64,
                    builder.getIntegerAttr(
                        i64, APInt(64, propertyBit | ancestorBits)))),
            arith::ConstantOp::create(builder, location, i64,
                                      builder.getI64IntegerAttr(0)));
        FailureOr<Value> shift = convert(offset, bitmapType, false, location);
        if (failed(shift))
          return failure();
        Value selectionMask =
            arith::ShLIOp::create(builder, location,
                                  bitmapConstant(APInt::getLowBitsSet(
                                      layout->elementCount, remaining)),
                                  *shift);
        Value newResult;
        if (children.size() == 1) {
          Value elementDisabled = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::ne,
              arith::AndIOp::create(builder, location, *bitmap, selectionMask),
              bitmapZero);
          Value disabled = arith::OrIOp::create(
              builder, location, parentDisabled, elementDisabled);
          Value enabled = arith::XOrIOp::create(
              builder, location, disabled,
              arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(true)));
          FailureOr<Value> converted =
              convert(enabled, *resultType, false, location);
          if (failed(converted))
            return failure();
          newResult = *converted;
        } else {
          // The parent bit lazily disables the whole array. Materialize that
          // state before changing a subset, then clear the parent bit so the
          // bitmap alone describes the remaining inactive elements.
          Value oldBitmap = arith::SelectOp::create(
              builder, location, parentDisabled,
              bitmapConstant(APInt::getAllOnes(layout->elementCount)), *bitmap);
          Value enabledBitmap = arith::AndIOp::create(
              builder, location, oldBitmap,
              arith::XOrIOp::create(
                  builder, location, selectionMask,
                  bitmapConstant(APInt::getAllOnes(layout->elementCount))));
          Value disabledBitmap =
              arith::OrIOp::create(builder, location, oldBitmap, selectionMask);
          Value nextBitmap = arith::SelectOp::create(
              builder, location, *setterEnabled, enabledBitmap, disabledBitmap);
          Value nextMode = arith::AndIOp::create(
              builder, location, materializeAncestorModes(*oldMode),
              arith::ConstantOp::create(
                  builder, location, i64,
                  builder.getIntegerAttr(
                      i64, APInt(64, ~(propertyBit | ancestorBits)))));
          if (failed(storeReference(bitmapReference, nextBitmap, location)) ||
              failed(storeReference(reference, nextMode, location)))
            return failure();
          newResult =
              arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(false));
        }
        cf::BranchOp::create(builder, location, done, ValueRange{newResult});
        setCurrent(done);
        return result;
      }
    }
    if (children.size() == 2) {
      Value zero = arith::ConstantOp::create(builder, location, i64,
                                             builder.getI64IntegerAttr(0));
      Value disabled = arith::ConstantOp::create(
          builder, location, i64,
          builder.getIntegerAttr(
              i64, APInt(64, (propertyIndexAttr || staticStorageAttr)
                                 ? propertyBit
                                 : UINT64_MAX)));
      Value mode;
      if (propertyIndexAttr || staticStorageAttr) {
        FailureOr<Value> loaded = loadReference(reference, location);
        if (failed(loaded))
          return failure();
        Value oldMode = arith::AndIOp::create(builder, location,
                                              materializeAncestorModes(*loaded),
                                              constantMode(~ancestorBits));
        Value bit = arith::ConstantOp::create(
            builder, location, i64,
            builder.getIntegerAttr(i64, APInt(64, propertyBit)));
        Value enabledMode = arith::AndIOp::create(
            builder, location, oldMode,
            arith::ConstantOp::create(
                builder, location, i64,
                builder.getIntegerAttr(i64, APInt(64, ~propertyBit))));
        Value disabledMode =
            arith::OrIOp::create(builder, location, oldMode, bit);
        mode = arith::SelectOp::create(builder, location, *setterEnabled,
                                       enabledMode, disabledMode);
      } else {
        mode = arith::SelectOp::create(builder, location, *setterEnabled, zero,
                                       disabled);
      }
      auto storeMode = [&](ArrayRef<int64_t> staticStorages,
                           ArrayAttr elementFields,
                           FlatSymbolRefAttr target) -> LogicalResult {
        if (failed(storeReference(reference, mode, location)))
          return failure();
        Value staticMode = arith::SelectOp::create(
            builder, location, *setterEnabled, zero,
            arith::ConstantOp::create(builder, location, i64,
                                      builder.getI64IntegerAttr(1)));
        for (int64_t storage : staticStorages)
          sim::SimRefStoreOp::create(
              builder, location, staticMode,
              staticModeReference(static_cast<uint64_t>(storage)));
        if (elementFields) {
          Value object = loweredReceiver;
          if (object && target) {
            Type targetType =
                sim::ClassHandleType::get(function.getContext(), target);
            if (object.getType() != targetType)
              object = sim::SimClassCastOp::create(builder, location,
                                                   targetType, object);
          }
          for (auto entry :
               elementFields.getAsRange<sim::RandomElementModesAttr>()) {
            FlatSymbolRefAttr field = entry.getField();
            Type bitmapType = builder.getIntegerType(entry.getWidth());
            Value bitmapReference;
            if (field && (!object || !target)) {
              emitError(location)
                  << "rand_mode element field has no object receiver";
              return failure();
            }
            if (field)
              bitmapReference = sim::SimClassFieldRefOp::create(
                  builder, location,
                  sim::ManagedRefType::get(function.getContext(), bitmapType,
                                           target),
                  object, field);
            else
              bitmapReference = sim::SimContextStorageOp::create(
                  builder, location,
                  sim::RefType::get(function.getContext(), bitmapType),
                  function.getBody().front().getArgument(0),
                  builder.getI64IntegerAttr(*entry.getStorage()));
            Value bitmapZero = arith::ConstantOp::create(
                builder, location, bitmapType,
                builder.getIntegerAttr(
                    bitmapType,
                    APInt(cast<IntegerType>(bitmapType).getWidth(), 0)));
            if (failed(storeReference(bitmapReference, bitmapZero, location)))
              return failure();
          }
        }
        return success();
      };
      if (staticDispatchAttr) {
        Block *done = addBlock();
        for (auto entry :
             staticDispatchAttr.getAsRange<sim::RandModeDispatchAttr>()) {
          FlatSymbolRefAttr target = entry.getTarget();
          Value matches = sim::SimClassIsInstanceOp::create(
              builder, location, loweredReceiver, target);
          Block *selected = addBlock();
          Block *next = addBlock();
          cf::CondBranchOp::create(builder, location, matches, selected,
                                   ValueRange{}, next, ValueRange{});
          setCurrent(selected);
          if (failed(storeMode(entry.getStorages().asArrayRef(),
                               entry.getElements(), target)))
            return failure();
          cf::BranchOp::create(builder, location, done);
          setCurrent(next);
        }
        if (failed(emitRuntimeFatal(location,
                                    "rand_mode called on null class object")))
          return failure();
        setCurrent(addBlock());
        cf::BranchOp::create(builder, location, done);
        setCurrent(done);
      } else {
        if (failed(storeMode(
                {}, structureElementFields,
                objectType ? cast<FlatSymbolRefAttr>(objectType.getClassName())
                           : FlatSymbolRefAttr{})))
          return failure();
      }
      return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                       builder.getBoolAttr(false))
          .getResult();
    }
    FailureOr<Value> loadedMode = loadReference(reference, location);
    if (failed(loadedMode))
      return failure();
    Value mode = *loadedMode;
    Value zero = arith::ConstantOp::create(builder, location, i64,
                                           builder.getI64IntegerAttr(0));
    if (propertyIndexAttr || staticStorageAttr)
      mode = arith::AndIOp::create(
          builder, location, mode,
          arith::ConstantOp::create(
              builder, location, i64,
              builder.getIntegerAttr(i64,
                                     APInt(64, propertyBit | ancestorBits))));
    Value enabled = arith::CmpIOp::create(builder, location,
                                          arith::CmpIPredicate::eq, mode, zero);
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    if (failed(resultType))
      return failure();
    return convert(enabled, *resultType, false, location);
  }
  if (sim::has<sim::metadata::ConstraintMode>(op) ||
      (op.getIsSystemCall() && op.getCalleeName() == "constraint_mode")) {
    if (children.empty() || children.size() > 2) {
      emitError(location)
          << "constraint_mode expects a receiver and an optional block "
             "query or on/off argument";
      return failure();
    }
    auto blockIndexAttr = sim::get<sim::metadata::ConstraintModeBlock>(op);
    if (!blockIndexAttr && children.size() != 2) {
      emitError(location)
          << "class-wide constraint_mode requires an on/off argument";
      return failure();
    }
    Operation *receiverNode = children.front();
    // IEEE 1800-2017 18.9: a method of the owning class may name a constraint
    // block on its own, which the frontend spells as a direct reference to the
    // block symbol rather than as a member access. That form's object is the
    // enclosing method's `this`.
    bool implicitThisBlock = false;
    if (blockIndexAttr) {
      auto member =
          dyn_cast<semantic::SVMemberAccessExpressionOp>(children.front());
      SmallVector<Operation *> memberChildren =
          member ? getChildren(member) : SmallVector<Operation *>{};
      implicitThisBlock =
          !member &&
          isa<semantic::SVArbitrarySymbolExpressionOp>(children.front()) &&
          thisObject;
      if (!implicitThisBlock && (!member || memberChildren.size() != 1)) {
        emitError(location)
            << "constraint-block constraint_mode has no object receiver";
        return failure();
      }
      if (!implicitThisBlock)
        receiverNode = memberChildren.front();
    }
    FailureOr<Value> loweredReceiver = implicitThisBlock
                                           ? FailureOr<Value>(thisObject)
                                           : lowerExpression(receiverNode);
    auto objectType =
        succeeded(loweredReceiver)
            ? dyn_cast<sim::ClassHandleType>((*loweredReceiver).getType())
            : sim::ClassHandleType{};
    if (failed(loweredReceiver) || !objectType) {
      emitError(location) << "constraint_mode receiver is not a class object";
      return failure();
    }
    Type i64 = builder.getI64Type();
    auto staticModeReference = [&](uint64_t storage) {
      return staticRandomizationMode(storage, i64, location);
    };
    auto staticStorageAttr =
        sim::get<sim::metadata::ConstraintModeStaticStorage>(op);
    if (staticStorageAttr) {
      APInt storage = staticStorageAttr.getValue();
      APInt blockIndex =
          blockIndexAttr ? blockIndexAttr.getValue() : APInt(1, 0);
      if (!blockIndexAttr || blockIndex.isNegative() ||
          blockIndex.getActiveBits() > 64 || blockIndex.getZExtValue() >= 64 ||
          storage.isNegative() || storage.getActiveBits() > 63) {
        emitError(location)
            << "static constraint_mode storage metadata is malformed";
        return failure();
      }
      Value reference = staticModeReference(storage.getZExtValue());
      if (children.size() == 2) {
        FailureOr<Value> argument = lowerExpression(children.back());
        FailureOr<Value> enabled = succeeded(argument)
                                       ? truthValue(*argument, location)
                                       : FailureOr<Value>(failure());
        if (failed(enabled))
          return failure();
        Value mode = arith::SelectOp::create(
            builder, location, *enabled,
            arith::ConstantOp::create(builder, location, i64,
                                      builder.getI64IntegerAttr(0)),
            arith::ConstantOp::create(builder, location, i64,
                                      builder.getI64IntegerAttr(1)));
        sim::SimRefStoreOp::create(builder, location, mode, reference);
        return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                         builder.getBoolAttr(false))
            .getResult();
      }
      Value mode = loadRandomizationMode(reference, location);
      Value enabled = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, mode,
          arith::ConstantOp::create(builder, location, i64,
                                    builder.getI64IntegerAttr(0)));
      FailureOr<Type> resultType = getNormalizedSemanticType(op);
      if (failed(resultType))
        return failure();
      return convert(enabled, *resultType, false, location);
    }
    sim::SimClassDeclOp declaration =
        lookupNearestSymbolFrom<sim::SimClassDeclOp>(function,
                                                     objectType.getClassName());
    while (declaration &&
           !sim::has<sim::metadata::ConstraintModeField>(declaration)) {
      if (!declaration.getBaseAttr())
        break;
      declaration = lookupNearestSymbolFrom<sim::SimClassDeclOp>(
          function, declaration.getBaseAttr());
    }
    auto modeField =
        declaration ? sim::get<sim::metadata::ConstraintModeField>(declaration)
                    : FlatSymbolRefAttr{};
    if (!declaration || !modeField) {
      emitError(location) << "constraint_mode receiver has no mode state";
      return failure();
    }
    Type referenceType = sim::ManagedRefType::get(function.getContext(), i64,
                                                  objectType.getClassName());
    Value reference = sim::SimClassFieldRefOp::create(
        builder, location, referenceType, *loweredReceiver, modeField);
    uint64_t blockBit = 0;
    if (blockIndexAttr) {
      APInt blockIndex = blockIndexAttr.getValue();
      if (blockIndex.isNegative() || blockIndex.getActiveBits() > 64 ||
          blockIndex.getZExtValue() >= 64) {
        emitError(location) << "constraint_mode block index is malformed";
        return failure();
      }
      blockBit = uint64_t{1} << blockIndex.getZExtValue();
    }
    if (children.size() == 2) {
      FailureOr<Value> argument = lowerExpression(children.back());
      FailureOr<Value> enabled = succeeded(argument)
                                     ? truthValue(*argument, location)
                                     : FailureOr<Value>(failure());
      if (failed(enabled))
        return failure();
      Value zero = arith::ConstantOp::create(builder, location, i64,
                                             builder.getI64IntegerAttr(0));
      Value disabled = arith::ConstantOp::create(
          builder, location, i64,
          builder.getIntegerAttr(
              i64, APInt(64, blockIndexAttr ? blockBit : UINT64_MAX)));
      Value mode;
      if (blockIndexAttr) {
        Value oldMode =
            sim::SimManagedLoadOp::create(builder, location, i64, reference);
        Value bit = arith::ConstantOp::create(
            builder, location, i64,
            builder.getIntegerAttr(i64, APInt(64, blockBit)));
        Value enabledMode = arith::AndIOp::create(
            builder, location, oldMode,
            arith::ConstantOp::create(
                builder, location, i64,
                builder.getIntegerAttr(i64, APInt(64, ~blockBit))));
        Value disabledMode =
            arith::OrIOp::create(builder, location, oldMode, bit);
        mode = arith::SelectOp::create(builder, location, *enabled, enabledMode,
                                       disabledMode);
      } else {
        mode = arith::SelectOp::create(builder, location, *enabled, zero,
                                       disabled);
      }
      sim::SimManagedStoreOp::create(builder, location, mode, reference);
      if (auto staticStorages =
              sim::get<sim::metadata::ConstraintModeStaticStorages>(op)) {
        Value staticMode = arith::SelectOp::create(
            builder, location, *enabled, zero,
            arith::ConstantOp::create(builder, location, i64,
                                      builder.getI64IntegerAttr(1)));
        for (int64_t storage : staticStorages.asArrayRef()) {
          if (storage == -1)
            continue;
          if (storage < -1) {
            emitError(location)
                << "static constraint_mode storage metadata is malformed";
            return failure();
          }
          sim::SimRefStoreOp::create(
              builder, location, staticMode,
              staticModeReference(static_cast<uint64_t>(storage)));
        }
      }
      return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                       builder.getBoolAttr(false))
          .getResult();
    }
    Value mode = loadRandomizationMode(reference, location);
    Value bit = arith::ConstantOp::create(
        builder, location, i64,
        builder.getIntegerAttr(i64, APInt(64, blockBit)));
    Value selected = arith::AndIOp::create(builder, location, mode, bit);
    Value zero = arith::ConstantOp::create(builder, location, i64,
                                           builder.getI64IntegerAttr(0));
    Value enabled = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, selected, zero);
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    if (failed(resultType))
      return failure();
    return convert(enabled, *resultType, false, location);
  }
  StringRef objectRandomMethod = op.getCalleeName();
  if (objectRandomMethod == "get_randstate" ||
      objectRandomMethod == "set_randstate" ||
      objectRandomMethod == "srandom") {
    size_t expectedChildren = objectRandomMethod == "get_randstate" ? 1 : 2;
    if (children.size() != expectedChildren) {
      emitError(location) << objectRandomMethod
                          << " has malformed object-method arguments";
      return failure();
    }
    FailureOr<Value> loweredReceiver = lowerExpression(children.front());
    if (failed(loweredReceiver) ||
        !isa<sim::ClassHandleType>((*loweredReceiver).getType())) {
      emitError(location) << objectRandomMethod
                          << " receiver is not a class object";
      return failure();
    }
    Type i64 = builder.getI64Type();
    Value methodArgument;
    if (objectRandomMethod == "set_randstate") {
      FailureOr<Value> snapshot = lowerExpression(children[1]);
      if (failed(snapshot) || !isa<sim::StringType>((*snapshot).getType())) {
        emitError(location) << "set_randstate argument is not a string";
        return failure();
      }
      methodArgument = *snapshot;
    } else if (objectRandomMethod == "srandom") {
      FailureOr<Value> seed = lowerExpression(children[1]);
      if (failed(seed))
        return failure();
      seed = convert(*seed, builder.getI32Type(), isSignedNode(children[1]),
                     location);
      if (failed(seed))
        return failure();
      methodArgument = arith::ExtUIOp::create(builder, location, i64, *seed);
    }

    auto emitMethod = [&](Value receiver) -> FailureOr<Value> {
      auto objectType = cast<sim::ClassHandleType>(receiver.getType());
      sim::SimClassDeclOp declaration =
          lookupNearestSymbolFrom<sim::SimClassDeclOp>(
              function, objectType.getClassName());
      while (declaration &&
             !sim::has<sim::metadata::RandomStateField>(declaration)) {
        if (!declaration.getBaseAttr())
          break;
        declaration = lookupNearestSymbolFrom<sim::SimClassDeclOp>(
            function, declaration.getBaseAttr());
      }
      auto stateField =
          declaration ? sim::get<sim::metadata::RandomStateField>(declaration)
                      : FlatSymbolRefAttr{};
      auto incrementField =
          declaration
              ? sim::get<sim::metadata::RandomIncrementField>(declaration)
              : FlatSymbolRefAttr{};
      if (!declaration || !stateField || !incrementField) {
        emitError(location)
            << objectRandomMethod << " receiver has no object-local stream";
        return failure();
      }
      Type referenceType = sim::ManagedRefType::get(function.getContext(), i64,
                                                    objectType.getClassName());
      Value stateReference = sim::SimClassFieldRefOp::create(
          builder, location, referenceType, receiver, stateField);
      Value incrementReference = sim::SimClassFieldRefOp::create(
          builder, location, referenceType, receiver, incrementField);
      auto dummyResult = [&]() -> Value {
        return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                         builder.getBoolAttr(false));
      };
      if (objectRandomMethod == "get_randstate") {
        Value state = sim::SimManagedLoadOp::create(builder, location, i64,
                                                    stateReference);
        Value increment = sim::SimManagedLoadOp::create(builder, location, i64,
                                                        incrementReference);
        Type stringType = sim::StringType::get(function.getContext());
        Value stateText = sim::SimStringFormatIntegerOp::create(
            builder, location, stringType, state,
            sim::RadixAttr::get(builder.getContext(), sim::Radix::Hex),
            builder.getBoolAttr(false));
        Value separator = sim::SimStringLiteralOp::create(
            builder, location, stringType, builder.getStringAttr(":"));
        Value prefix = sim::SimStringConcatOp::create(
            builder, location, stringType, ValueRange{stateText, separator});
        Value incrementText = sim::SimStringFormatIntegerOp::create(
            builder, location, stringType, increment,
            sim::RadixAttr::get(builder.getContext(), sim::Radix::Hex),
            builder.getBoolAttr(false));
        return sim::SimStringConcatOp::create(builder, location, stringType,
                                              ValueRange{prefix, incrementText})
            .getResult();
      }
      if (objectRandomMethod == "set_randstate") {
        Type stringType = sim::StringType::get(function.getContext());
        Type i32 = builder.getI32Type();
        Value cursor = arith::ConstantOp::create(builder, location, i32,
                                                 builder.getI32IntegerAttr(0));
        auto stateField = sim::SimStringScanFieldOp::create(
            builder, location, TypeRange{stringType, i32, i32}, methodArgument,
            cursor, builder.getStringAttr(""), static_cast<uint32_t>('x'), 0);
        auto incrementField = sim::SimStringScanFieldOp::create(
            builder, location, TypeRange{stringType, i32, i32}, methodArgument,
            stateField.getNextCursor(), builder.getStringAttr(":"),
            static_cast<uint32_t>('x'), 0);
        Value parsedState = sim::SimStringParseIntegerOp::create(
            builder, location, i64, stateField.getField(),
            sim::RadixAttr::get(builder.getContext(), sim::Radix::Hex));
        Value parsedIncrement = sim::SimStringParseIntegerOp::create(
            builder, location, i64, incrementField.getField(),
            sim::RadixAttr::get(builder.getContext(), sim::Radix::Hex));
        Value zero = arith::ConstantOp::create(builder, location, i32,
                                               builder.getI32IntegerAttr(0));
        Value stateMatched =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  stateField.getOk(), zero);
        Value incrementMatched =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  incrementField.getOk(), zero);
        Value matched = arith::AndIOp::create(builder, location, stateMatched,
                                              incrementMatched);
        Value oldState = sim::SimManagedLoadOp::create(builder, location, i64,
                                                       stateReference);
        Value oldIncrement = sim::SimManagedLoadOp::create(
            builder, location, i64, incrementReference);
        Value state = arith::SelectOp::create(builder, location, matched,
                                              parsedState, oldState);
        Value increment = arith::SelectOp::create(
            builder, location, matched, parsedIncrement, oldIncrement);
        sim::SimManagedStoreOp::create(builder, location, state,
                                       stateReference);
        sim::SimManagedStoreOp::create(builder, location, increment,
                                       incrementReference);
        return dummyResult();
      }
      Value increment = arith::ConstantOp::create(
          builder, location, i64,
          builder.getIntegerAttr(i64,
                                 APInt(64, TALOS_RT_RANDOM_DEFAULT_INCREMENT)));
      Value multiplier = arith::ConstantOp::create(
          builder, location, i64,
          builder.getIntegerAttr(i64, APInt(64, TALOS_RT_RANDOM_MULTIPLIER)));
      Value state =
          arith::AddIOp::create(builder, location, increment, methodArgument);
      state = arith::MulIOp::create(builder, location, state, multiplier);
      state = arith::AddIOp::create(builder, location, state, increment);
      sim::SimManagedStoreOp::create(builder, location, state, stateReference);
      sim::SimManagedStoreOp::create(builder, location, increment,
                                     incrementReference);
      return dummyResult();
    };

    auto dispatchClasses =
        sim::get<sim::metadata::ObjectRandomDispatchClasses>(op);
    if (!dispatchClasses)
      return emitMethod(*loweredReceiver);

    Type resultType = objectRandomMethod == "get_randstate"
                          ? Type(sim::StringType::get(function.getContext()))
                          : Type(builder.getI1Type());
    Block *done = addBlock();
    Value result = done->addArgument(resultType, location);
    for (auto target : dispatchClasses.getAsRange<FlatSymbolRefAttr>()) {
      Value matches = sim::SimClassIsInstanceOp::create(
          builder, location, *loweredReceiver, target);
      Block *selected = addBlock();
      Block *next = addBlock();
      cf::CondBranchOp::create(builder, location, matches, selected,
                               ValueRange{}, next, ValueRange{});
      setCurrent(selected);
      Type targetType =
          sim::ClassHandleType::get(function.getContext(), target);
      Value receiver = sim::SimClassCastOp::create(
          builder, location, targetType, *loweredReceiver);
      FailureOr<Value> selectedResult = emitMethod(receiver);
      if (failed(selectedResult))
        return failure();
      cf::BranchOp::create(builder, location, done,
                           ValueRange{*selectedResult});
      setCurrent(next);
    }
    if (failed(emitRuntimeFatal(
            location, "object random-stream method called on null object")))
      return failure();
    setCurrent(addBlock());
    Value unreachableResult = objectRandomMethod == "get_randstate"
                                  ? Value(sim::SimManagedNullOp::create(
                                        builder, location, resultType))
                                  : Value(arith::ConstantOp::create(
                                        builder, location, resultType,
                                        builder.getIntegerAttr(resultType, 0)));
    cf::BranchOp::create(builder, location, done,
                         ValueRange{unreachableResult});
    setCurrent(done);
    return result;
  }
  if (op.getIsSystemCall() && !stringBuiltin && !containerBuiltin &&
      !associativeBuiltin)
    return lowerSystemCall(op);
  if (associativeBuiltin)
    return lowerAssociativeArrayMethod(op);
  if (containerBuiltin)
    return lowerArrayMethod(op);
  if (isWeakReferenceCall(op)) {
    StringRef name = op.getCalleeName();
    if (name == "get") {
      if (children.size() != 1)
        return emitError(location)
                   << "weak_reference::get requires one receiver",
               failure();
      FailureOr<Value> weak = lowerExpression(children.front());
      FailureOr<Type> resultType = getNormalizedSemanticType(op);
      if (failed(weak) || failed(resultType) ||
          !isa<sim::ClassHandleType>((*weak).getType()) ||
          !isa<sim::ClassHandleType>(*resultType))
        return failure();
      return sim::SimWeakGetOp::create(builder, location, *resultType, *weak)
          .getResult();
    }
    if (name == "clear") {
      if (children.size() != 1)
        return emitError(location)
                   << "weak_reference::clear requires one receiver",
               failure();
      FailureOr<Value> weak = lowerExpression(children.front());
      if (failed(weak) || !isa<sim::ClassHandleType>((*weak).getType()))
        return failure();
      sim::SimWeakClearOp::create(builder, location, *weak);
      return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                       builder.getBoolAttr(false))
          .getResult();
    }
    if (name == "get_id") {
      if (children.size() != 1)
        return emitError(location)
                   << "weak_reference::get_id requires one object argument",
               failure();
      FailureOr<Value> object = lowerExpression(children.front());
      if (failed(object) || !isa<sim::ClassHandleType>((*object).getType()))
        return failure();
      return sim::SimClassIdOp::create(builder, location, *object).getResult();
    }
    return emitError(location)
               << "unsupported weak_reference built-in method " << name,
           failure();
  }
  auto callee = sim::get<sim::metadata::Callee>(op);
  if (!callee && !children.empty()) {
    FailureOr<Type> receiverType =
        queryNormalizedSemanticType(children.front());
    if (succeeded(receiverType) && isa<sim::StringType>(*receiverType)) {
      StringRef name = op.getCalleeName();
      auto result = [&](Value value) -> FailureOr<Value> {
        FailureOr<Type> resultType = getNormalizedSemanticType(op);
        if (failed(resultType))
          return failure();
        return convert(value, *resultType, false, location);
      };
      auto receiver = [&]() -> FailureOr<Value> {
        return lowerExpression(children.front());
      };
      auto integerArgument = [&](unsigned index,
                                 Type type) -> FailureOr<Value> {
        if (index >= children.size())
          return failure();
        FailureOr<Value> value = lowerExpression(children[index]);
        if (failed(value))
          return failure();
        return convert(*value, type, isSignedNode(children[index]), location);
      };

      if (name == "len" && children.size() == 1) {
        FailureOr<Value> input = receiver();
        if (failed(input))
          return failure();
        return result(sim::SimStringLengthOp::create(
            builder, location, builder.getI64Type(), *input));
      }
      if (name == "getc" && children.size() == 2) {
        FailureOr<Value> input = receiver();
        FailureOr<Value> index = integerArgument(1, builder.getI64Type());
        if (failed(input) || failed(index))
          return failure();
        return result(sim::SimStringGetcOp::create(
            builder, location, builder.getI8Type(), *input, *index));
      }
      if ((name == "toupper" || name == "tolower") && children.size() == 1) {
        FailureOr<Value> input = receiver();
        if (failed(input))
          return failure();
        return result(sim::SimStringCaseConvertOp::create(
            builder, location, sim::StringType::get(function.getContext()),
            *input, builder.getBoolAttr(name == "toupper")));
      }
      if ((name == "compare" || name == "icompare") && children.size() == 2) {
        FailureOr<Value> left = receiver();
        FailureOr<Value> right = lowerExpression(children[1]);
        if (failed(left) || failed(right))
          return failure();
        FailureOr<Value> converted =
            convert(*right, sim::StringType::get(function.getContext()),
                    isSignedNode(children[1]), location);
        if (failed(converted))
          return failure();
        return result(sim::SimStringCompareOp::create(
            builder, location, builder.getI32Type(), *left, *converted,
            builder.getBoolAttr(name == "icompare")));
      }
      if (name == "substr" && children.size() == 3) {
        FailureOr<Value> input = receiver();
        FailureOr<Value> left = integerArgument(1, builder.getI64Type());
        FailureOr<Value> right = integerArgument(2, builder.getI64Type());
        if (failed(input) || failed(left) || failed(right))
          return failure();
        return result(sim::SimStringSubstrOp::create(
            builder, location, sim::StringType::get(function.getContext()),
            *input, *left, *right));
      }
      if ((name == "atoi" || name == "atohex" || name == "atooct" ||
           name == "atobin") &&
          children.size() == 1) {
        FailureOr<Value> input = receiver();
        if (failed(input))
          return failure();
        unsigned radix = name == "atobin"   ? 2
                         : name == "atooct" ? 8
                         : name == "atohex" ? 16
                                            : 10;
        return result(sim::SimStringParseIntegerOp::create(
            builder, location, builder.getI64Type(), *input,
            sim::RadixAttr::get(builder.getContext(),
                                static_cast<sim::Radix>(radix))));
      }
      if (name == "atoreal" && children.size() == 1) {
        FailureOr<Value> input = receiver();
        if (failed(input))
          return failure();
        return result(sim::SimStringParseRealConstantOp::create(
            builder, location, builder.getF64Type(), *input));
      }
      if ((name == "itoa" || name == "hextoa" || name == "octtoa" ||
           name == "bintoa") &&
          children.size() == 2) {
        FailureOr<Value> destination = lowerWriteTarget(children.front());
        FailureOr<Value> input = integerArgument(1, builder.getI64Type());
        if (failed(destination) || failed(input))
          return failure();
        unsigned radix = name == "bintoa"   ? 2
                         : name == "octtoa" ? 8
                         : name == "hextoa" ? 16
                                            : 10;
        // IEEE 1800-2017 6.16.11 through 6.16.14 word the four methods alike,
        // differing only in base: each stores "the ASCII <base> representation
        // of i" for the same signed `integer` formal. The sign therefore
        // survives the radix, so -11 spells "-b" in hex rather than the
        // unsigned reading of its two's-complement pattern.
        Value updated = sim::SimStringFormatIntegerOp::create(
            builder, location, sim::StringType::get(function.getContext()),
            *input,
            sim::RadixAttr::get(builder.getContext(),
                                static_cast<sim::Radix>(radix)),
            builder.getBoolAttr(isSignedNode(children[1])));
        if (failed(storeReference(*destination, updated, location)))
          return failure();
        return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                         builder.getBoolAttr(false))
            .getResult();
      }
      if (name == "realtoa" && children.size() == 2) {
        FailureOr<Value> destination = lowerWriteTarget(children.front());
        FailureOr<Value> input = lowerExpression(children[1]);
        if (failed(destination) || failed(input))
          return failure();
        FailureOr<Value> real =
            convert(*input, builder.getF64Type(), false, location);
        if (failed(real))
          return failure();
        Value updated = sim::SimStringFormatRealOp::create(
            builder, location, sim::StringType::get(function.getContext()),
            *real);
        if (failed(storeReference(*destination, updated, location)))
          return failure();
        return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                         builder.getBoolAttr(false))
            .getResult();
      }
      if (name == "putc" && children.size() == 3) {
        FailureOr<Value> destination = [&] {
          llvm::SaveAndRestore<bool> sensitiveCallTarget(
              sensitiveImplicitEventWriteTarget, observesImplicitEvent());
          return lowerExpression(children.front(), true);
        }();
        FailureOr<Value> index = integerArgument(1, builder.getI64Type());
        FailureOr<Value> character = integerArgument(2, builder.getI8Type());
        if (failed(destination) || failed(index) || failed(character))
          return failure();
        FailureOr<Value> input = loadReference(*destination, location);
        if (failed(input))
          return failure();
        Value updated = sim::SimStringPutcOp::create(
            builder, location, sim::StringType::get(function.getContext()),
            *input, *index, *character);
        if (failed(storeReference(*destination, updated, location)))
          return failure();
        return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                         builder.getBoolAttr(false))
            .getResult();
      }
      emitError(location) << "unsupported string built-in method " << name;
      return failure();
    }
  }
  if (!callee) {
    if (op.getHasThisClass() && !children.empty()) {
      FailureOr<Type> receiverType =
          queryNormalizedSemanticType(children.front());
      auto handle = succeeded(receiverType)
                        ? dyn_cast<sim::VirtualInterfaceType>(*receiverType)
                        : sim::VirtualInterfaceType{};
      // IEEE 1800-2023 25.9: without an elaborated instance the handle can
      // only be null, so the call reaches the runtime null-handle error.
      if (handle && !hasVirtualInterfaceInstance(handle)) {
        if (failed(lowerExpression(children.front())))
          return failure();
        Type resultType;
        if (auto semanticType = op->getAttrOfType<TypeAttr>("semantic_type");
            semanticType && !isa<semantic::VoidType>(semanticType.getValue())) {
          FailureOr<Type> normalized = getNormalizedSemanticType(op);
          if (failed(normalized))
            return failure();
          resultType = *normalized;
        }
        FailureOr<Value> result =
            emitNullVirtualInterfaceAccess(resultType, location);
        if (failed(result) || resultType)
          return result;
        return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                         builder.getBoolAttr(false))
            .getResult();
      }
      if (handle) {
        emitError(location)
            << "virtual-interface method is not imported by the selected "
               "modport (exported methods are not yet supported)";
        return failure();
      }
    }
    // Only the receiver of a built-in hook without effect is evaluated
    // (IEEE 1800-2023 18.6.2).
    if (sim::has<sim::metadata::EmptyRandomizeHook>(op)) {
      if (op.getHasThisClass() && failed(lowerExpression(children.front())))
        return failure();
      return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                       builder.getBoolAttr(false))
          .getResult();
    }
    unsupported(op) << " (indirect or system call)";
    return failure();
  }
  if (sim::has<sim::metadata::ClassInstance>(op)) {
    auto formals = sim::get<sim::metadata::CalleeFormals>(op);
    std::optional<ArrayRef<int64_t>> defaulted = op.getDefaultedArguments();
    bool superCall = sim::has<sim::metadata::ClassSuper>(op);
    bool implicitThis = !superCall && formals && thisObject &&
                        children.size() == formals.size();
    if (!formals) {
      emitError(location) << "instance call has no frozen formal inventory";
      return failure();
    }
    if (!defaulted || defaulted->size() != formals.size() ||
        llvm::any_of(*defaulted,
                     [](int64_t value) { return value != 0 && value != 1; })) {
      emitError(location)
          << "instance call has malformed default argument inventory";
      return failure();
    }
    if (formals.size() + (superCall || implicitThis ? 0 : 1) !=
            children.size() ||
        ((superCall || implicitThis) && !thisObject)) {
      emitError(location)
          << "instance call has no receiver or complete formal inventory";
      return failure();
    }
    FailureOr<Value> receiver =
        superCall || implicitThis
            ? FailureOr<Value>(nestedObjectCall == op ? nestedObject
                                                      : thisObject)
            : lowerExpression(children.front());
    if (failed(receiver) || !isa<sim::ClassHandleType>((*receiver).getType()))
      return failure();
    auto method = sim::get<sim::metadata::ClassMethod>(op);
    auto declaration =
        method ? lookupNearestSymbolFrom<sim::SimClassMethodDeclOp>(function,
                                                                    method)
               : sim::SimClassMethodDeclOp{};
    if (declaration) {
      Type targetType = sim::ClassHandleType::get(function.getContext(),
                                                  declaration.getOwnerAttr());
      if ((*receiver).getType() != targetType)
        receiver = sim::SimClassCastOp::create(builder, location, targetType,
                                               *receiver)
                       .getResult();
    } else if (superCall || implicitThis) {
      emitError(location) << "implicit receiver has no class method descriptor";
      return failure();
    }
    // IEEE 1800-2023 9.4.2: an event expression calling a method reevaluates
    // when an object member it reads changes; the method may read any
    // property of its receiver. So it does when an element or the size of a
    // design array the method reads changes, which changes in place. Implicit
    // always_comb sensitivity (9.2.2.2.1) covers variables, not the members
    // of an object, and a method call adds nothing to it.
    bool sensitiveCall =
        calleeBodyReadsAreSensitive(sim::has<sim::metadata::IsTask>(op));
    if (function.getEntryKind() == sim::EntryKind::AlwaysComb ||
        function.getEntryKind() == sim::EntryKind::AlwaysLatch) {
      if (sensitiveCall)
        recordCalleeWrites(op, CalleeKind::Method, location);
    } else if (sensitiveCall) {
      // A copy of the method that reports what it reads is called instead.
      if (!reportingCall)
        recordObjectPropertyReads(*receiver, location);
      if (auto containers =
              sim::get<sim::metadata::CalleeContainerReadCaptures>(op))
        for (Attribute pathAttr : containers) {
          StringRef path = cast<StringAttr>(pathAttr).getValue();
          Value capture = values.lookup(path);
          if (!capture)
            capture = lvalues.lookup(path);
          if (capture && failed(recordCalleeRead(capture, /*containers=*/true,
                                                 /*windows=*/{}, location)))
            return failure();
        }
      if (failed(recordCalleeVirtualInterfaceReads(op, location)))
        return failure();
    }
    struct ClassCopyOut {
      Operation *actual;
      Value scopeObject;
      Type formalType;
      bool formalSigned;
      ActualSelectors selectors;
    };
    struct TaskCopyOut {
      Value formal;
      Operation *actual;
      Value scopeObject;
      bool formalSigned;
      ActualSelectors selectors;
    };
    SmallVector<Value> arguments;
    SmallVector<ClassCopyOut> copyOuts;
    SmallVector<TaskCopyOut> taskCopyOuts;
    bool classTask = sim::has<sim::metadata::IsTask>(op);
    size_t formalIndex = 0;
    for (auto [actual, formalAttr] :
         llvm::zip_equal(ArrayRef<Operation *>(children).drop_front(
                             superCall || implicitThis ? 0 : 1),
                         formals)) {
      bool usesDefault = (*defaulted)[formalIndex++] != 0;
      Value savedThisObject = thisObject;
      if (usesDefault)
        thisObject = *receiver;
      llvm::scope_exit restoreThisObject([&] { thisObject = savedThisObject; });
      auto formal = cast<sim::CalleeFormalAttr>(formalAttr);
      sim::FormalDirection direction = formal.getDirection();
      Type formalType = formal.getType();
      bool formalSigned = formal.getIsSigned();
      if (direction == sim::FormalDirection::In) {
        FailureOr<Value> argument = lowerExpression(actual);
        if (failed(argument))
          return failure();
        FailureOr<Value> converted =
            convert(*argument, formalType, isSignedNode(actual), location,
                    formalSigned);
        if (failed(converted))
          return failure();
        arguments.push_back(inputValue(actual, *converted));
        continue;
      }

      Operation *destination = getCopyOutActual(actual);
      if (direction == sim::FormalDirection::Ref) {
        llvm::SaveAndRestore passed(referenceActual, destination);
        FailureOr<Value> destinationRef = lowerExpression(destination, true);
        if (failed(destinationRef))
          return failure();
        if (!getReferenceElementType(*destinationRef)) {
          emitError(location)
              << "class method ref actuals must be variable references";
          return failure();
        }
        FailureOr<Value> argument = bindReferenceArgument(
            *destinationRef, formalType, location, reportingCall);
        if (failed(argument)) {
          emitError(location)
              << "class method ref actual type must exactly match the formal "
                 "type";
          return failure();
        }
        arguments.push_back(*argument);
        continue;
      }

      Value initial;
      ActualSelectors selectors;
      if (direction == sim::FormalDirection::Out) {
        bool staticFormal = formal.getIsStatic();
        initial =
            staticFormal && isa<sim::EventType>(formalType)
                ? sim::SimEventNullOp::create(builder, location, formalType)
                      .getResult()
                : createDefaultValue(builder, location, formalType);
        if (!initial) {
          emitError(location)
              << "cannot materialize a class output-formal default for type "
              << formalType;
          return failure();
        }
      } else {
        FailureOr<Value> copied = copyInFromActual(
            destination, formalType, formalSigned, selectors, location);
        if (failed(copied))
          return failure();
        initial = *copied;
      }
      arguments.push_back(cloneSequentialValue(initial, location));
      Value scopeObject = usesDefault ? *receiver : Value();
      if (classTask) {
        // IEEE 1800-2023 13.5.1: a task's changes to a formal stay invisible
        // outside it until it returns, so the formal has its own storage.
        Value temporary = sim::SimRefAllocOp::create(
            builder, location,
            sim::RefType::get(function.getContext(), formalType), initial);
        arguments.push_back(temporary);
        taskCopyOuts.push_back({temporary, destination, scopeObject,
                                formalSigned, std::move(selectors)});
      } else {
        copyOuts.push_back({destination, scopeObject, formalType, formalSigned,
                            std::move(selectors)});
      }
    }
    if (auto captures = sim::get<sim::metadata::CalleeCaptures>(op))
      for (Attribute captureAttr : captures) {
        StringRef path = cast<StringAttr>(captureAttr).getValue();
        Value capture = values.lookup(path);
        if (!capture) {
          emitError(location)
              << "method capture has no frozen local binding: " << path;
          return failure();
        }
        arguments.push_back(capture);
      }
    SmallVector<Type> resultTypes;
    if (auto semanticType = op->getAttrOfType<TypeAttr>("semantic_type");
        semanticType && !isa<semantic::VoidType>(semanticType.getValue())) {
      FailureOr<Type> resultType = getNormalizedSemanticType(op);
      if (failed(resultType))
        return failure();
      resultTypes.push_back(*resultType);
    }
    bool hasFunctionResult = !resultTypes.empty();
    if (!classTask)
      for (const ClassCopyOut &copyOut : copyOuts)
        resultTypes.push_back(copyOut.formalType);
    if (classTask) {
      Block *continuation = addBlock();
      auto finishTask = [&]() -> FailureOr<Value> {
        setCurrent(continuation);
        for (const TaskCopyOut &copyOut : taskCopyOuts) {
          Value returned = sim::SimRefLoadOp::create(
              builder, location,
              cast<sim::RefType>(copyOut.formal.getType()).getElementType(),
              copyOut.formal);
          if (failed(copyOutToActual(copyOut.actual, copyOut.scopeObject,
                                     returned, copyOut.formalSigned,
                                     copyOut.selectors, location)))
            return failure();
        }
        return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                         builder.getBoolAttr(false))
            .getResult();
      };
      auto emitTaskCall = [&](FlatSymbolRefAttr target, Value taskReceiver) {
        SmallVector<Value> operands{function.getBody().front().getArgument(0),
                                    taskReceiver};
        llvm::append_range(operands, arguments);
        retainCallSite(sim::SimTaskCallOp::create(
            builder, location, target, operands,
            builder.getI64IntegerAttr(operands.size()),
            schedule::ContinuationSiteAttr{}, continuation));
      };
      if (!sim::has<sim::metadata::ClassVirtual>(op)) {
        emitTaskCall(callee, *receiver);
        return finishTask();
      }

      auto slot = sim::get<sim::metadata::ClassSlot>(op);
      auto signature = sim::get<sim::metadata::ClassSignature>(op);
      if (!method || !slot || !signature || signature.getValue().isZero())
        return emitError(location)
                   << "virtual class task has no frozen slot and signature",
               failure();
      retainCallSite(sim::SimClassVirtualTaskCallOp::create(
          builder, location, *receiver, method, slot, signature, arguments,
          builder.getI64IntegerAttr(arguments.size()),
          schedule::ContinuationSiteAttr{}, continuation));
      return finishTask();
    }
    ValueRange results;
    if (sim::has<sim::metadata::ClassVirtual>(op)) {
      auto slot = sim::get<sim::metadata::ClassSlot>(op);
      auto signature = sim::get<sim::metadata::ClassSignature>(op);
      if (!method || !slot || !signature || signature.getValue().isZero()) {
        emitError(location)
            << "virtual call has no frozen method slot and signature";
        return failure();
      }
      results = retainCallSite(sim::SimClassVirtualCallOp::create(
                                   builder, location, resultTypes, *receiver,
                                   method, slot, signature, arguments))
                    .getResults();
    } else {
      results = retainCallSite(sim::SimClassDirectCallOp::create(
                                   builder, location, resultTypes, callee,
                                   *receiver, arguments))
                    .getResults();
    }
    if (failed(emitTerminationPoll(location)))
      return failure();
    if (!classTask)
      for (auto [index, copyOut] : llvm::enumerate(copyOuts))
        if (failed(copyOutToActual(copyOut.actual, copyOut.scopeObject,
                                   results[index + (hasFunctionResult ? 1 : 0)],
                                   copyOut.formalSigned, copyOut.selectors,
                                   location)))
          return failure();
    if (hasFunctionResult)
      return results.front();
    return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                     builder.getBoolAttr(false))
        .getResult();
  }
  bool directTask = sim::has<sim::metadata::IsTask>(op);
  SmallVector<Value> operands{function.getBody().front().getArgument(0)};
  auto formals = sim::get<sim::metadata::CalleeFormals>(op);
  auto virtualCallees = sim::get<sim::metadata::VirtualInterfaceCallees>(op);
  bool staticClassReceiver = sim::has<sim::metadata::StaticClassReceiver>(op);
  unsigned receiverCount = staticClassReceiver || virtualCallees ? 1 : 0;
  if (!formals || formals.size() + receiverCount != children.size()) {
    emitError(location)
        << "direct call has no complete frozen formal inventory";
    return failure();
  }
  ArrayRef<Operation *> actuals = children;
  Value virtualScope;
  bool portCall = virtualCallees && modport &&
                  isa<semantic::SVEmptyArgumentExpressionOp>(children.front());
  if (virtualCallees) {
    FailureOr<Value> receiver = portCall ? FailureOr<Value>(modport->handle)
                                         : lowerExpression(children.front());
    if (failed(receiver) ||
        !isa<sim::VirtualInterfaceType>((*receiver).getType()))
      return failure();
    receiver = lowerVirtualInterfaceReceiverMembers(op, *receiver, location);
    if (failed(receiver))
      return failure();
    virtualScope = sim::SimVirtualInterfaceScopeOp::create(
        builder, location, builder.getI64Type(), *receiver);
    actuals = actuals.drop_front();
  } else if (staticClassReceiver) {
    // Static methods do not receive an object, but an object-qualified call
    // still evaluates its prefix expression before the explicit arguments.
    if (failed(lowerExpression(children.front())))
      return failure();
    actuals = actuals.drop_front();
  }
  struct CopyOut {
    Operation *actual;
    Value taskDestination;
    Type resultType;
    bool formalSigned;
    uint32_t dpiCategory;
    uint32_t dpiWidth;
    bool dpiFourState;
    dpi::OpenArrayABIAttr openArray;
    dpi::AggregateABIAttr aggregate;
    ActualSelectors selectors;
  };
  auto getDPITransportWidth = [](Type type) -> std::optional<unsigned> {
    if (isa<sim::StringType, sim::ChandleType, sim::DynamicArrayType,
            sim::QueueType>(type))
      return 64;
    if (type.isF32())
      return 32;
    if (type.isF64())
      return 64;
    return sim::getPackedWidth(type);
  };
  auto isDPIFourState = [](Type type) {
    Type scalar = sim::getPackedScalarType(type);
    return scalar && isa<sim::LogicType>(scalar);
  };
  SmallVector<CopyOut> copyOuts;
  SmallVector<Attribute> dpiOperandABI;
  SmallVector<Attribute> dpiOpenArrayLayouts;
  SmallVector<Attribute> dpiAggregateLayouts;
  auto packOpenArrayActual = [&](Value value) -> FailureOr<Value> {
    std::optional<SmallVector<uint64_t>> plan =
        sim::getDPIAggregateBitStreamPlan(value.getType());
    if (!plan)
      return value;
    uint64_t width = (*plan)[3];
    if (width == 0 || width > std::numeric_limits<unsigned>::max())
      return emitError(location)
                 << "DPI open-array transport width is not representable",
             failure();
    Type packed = streamContainsFourState(value.getType())
                      ? Type(sim::LogicType::get(builder.getContext(), width))
                      : Type(IntegerType::get(builder.getContext(), width));
    SmallVector<int64_t> encoded;
    encoded.reserve(plan->size());
    llvm::transform(*plan, std::back_inserter(encoded),
                    [](uint64_t word) { return static_cast<int64_t>(word); });
    return sim::SimAggregateExportBitstreamOp::create(
               builder, location, packed, value,
               builder.getDenseI64ArrayAttr(encoded))
        .getResult();
  };
  auto makeOpenArrayLayout =
      [&](Type formalSemantic, Type actualSemantic,
          Type transportType) -> FailureOr<dpi::OpenArrayABIAttr> {
    auto unpackedElement = [](Type type) {
      while (Type child =
                 llvm::TypeSwitch<Type, Type>(type)
                     .Case<semantic::RangedUnpackedArrayType,
                           semantic::UnpackedArrayType, semantic::DynArrayType,
                           semantic::QueueType>(
                         [](auto array) { return array.getElementType(); })
                     .Case<semantic::OpenArrayType>([](auto array) {
                       return array.getIsPacked() ? Type{}
                                                  : array.getElementType();
                     })
                     .Default([](Type) { return Type{}; }))
        type = child;
      return type;
    };
    // The import selects the canonical C element type. Only the width of a
    // solitary unsized packed dimension comes from the actual (35.6.1.1).
    Type actualElement = unpackedElement(actualSemantic);
    Type element = unpackedElement(formalSemantic);
    if (auto packed = dyn_cast<semantic::OpenArrayType>(element)) {
      auto width = getSemanticBitstreamWidth(actualElement);
      if (!width || !*width || *width > UINT32_MAX)
        return emitError(location,
                         "DPI packed open-array width is not representable"),
               failure();
      element = semantic::RangedPackedArrayType::get(
          builder.getContext(), packed.getElementType(), *width - 1, 0);
    }
    FailureOr<DPIABIType> elementABI = classifyDPIABIType(element, location);
    if (failed(elementABI))
      return failure();
    FailureOr<Type> normalizedElement =
        normalizeSemanticType(actualElement, location, function);
    if (failed(normalizedElement))
      return failure();
    FailureOr<dpi::AggregateABIAttr> elementLayout =
        makeDPIAggregateABI(element, *normalizedElement, location, builder,
                            /*compactTransport=*/true);
    if (failed(elementLayout))
      return failure();
    SmallVector<SemanticDimension> actualDimensions;
    SmallVector<SemanticDimension> formalDimensions;
    llvm::copy_if(
        getSemanticDimensions(actualSemantic),
        std::back_inserter(actualDimensions),
        [](const SemanticDimension &dimension) { return dimension.unpacked; });
    llvm::copy_if(
        getSemanticDimensions(formalSemantic),
        std::back_inserter(formalDimensions),
        [](const SemanticDimension &dimension) { return dimension.unpacked; });
    if (actualDimensions.size() != formalDimensions.size())
      return emitError(location)
                 << "DPI open-array actual and formal have different "
                    "unpacked dimension counts",
             failure();

    auto fixedExtent =
        [&](const SemanticDimension &dimension) -> FailureOr<uint64_t> {
      uint64_t distance = dimension.left >= dimension.right
                              ? static_cast<uint64_t>(dimension.left) -
                                    static_cast<uint64_t>(dimension.right)
                              : static_cast<uint64_t>(dimension.right) -
                                    static_cast<uint64_t>(dimension.left);
      if (distance == UINT64_MAX)
        return failure();
      return distance + 1;
    };
    auto childType = [](Type type) -> Type {
      return llvm::TypeSwitch<Type, Type>(type)
          .Case<sim::UnpackedArrayType, sim::DynamicArrayType, sim::QueueType>(
              [](auto array) { return array.getElementType(); })
          .Default([](Type) { return Type{}; });
    };

    SmallVector<int64_t> ranges;
    SmallVector<int64_t> sourceRanges;
    SmallVector<int64_t> shapePlan;
    bool hasRuntimeShape = false;
    bool simpleRootRuntime = actualDimensions.size() == 1;
    Type sourceType = transportType;
    for (auto [index, actualDimension] : llvm::enumerate(actualDimensions)) {
      const SemanticDimension &formalDimension = formalDimensions[index];
      bool formalUnsized =
          formalDimension.kind == SemanticDimensionKind::OpenArray;
      bool runtime =
          actualDimension.kind == SemanticDimensionKind::DynamicArray ||
          actualDimension.kind == SemanticDimensionKind::Queue;
      if (index != 0 && runtime && !formalUnsized)
        return emitError(location, "a sized inner DPI dimension requires a "
                                   "fixed-size actual dimension"),
               failure();
      if (!runtime && !actualDimension.isFixed())
        return emitError(location)
                   << "DPI open-array actual has an unsupported runtime "
                      "dimension",
               failure();
      if (!formalUnsized && !formalDimension.isFixed())
        return emitError(location)
                   << "DPI open-array formal has an unsupported dimension",
               failure();

      FailureOr<uint64_t> actualExtent = runtime
                                             ? FailureOr<uint64_t>(uint64_t{0})
                                             : fixedExtent(actualDimension);
      FailureOr<uint64_t> formalExtent = formalUnsized
                                             ? FailureOr<uint64_t>(uint64_t{0})
                                             : fixedExtent(formalDimension);
      if (failed(actualExtent) || failed(formalExtent) ||
          (!runtime && !formalUnsized && *actualExtent != *formalExtent) ||
          (!formalUnsized && *formalExtent > INT32_MAX))
        return emitError(location)
                   << "DPI open-array dimension size is not representable or "
                      "does not match its sized formal",
               failure();

      int64_t descriptorLeft = 0;
      int64_t descriptorRight = 0;
      if (formalUnsized) {
        if (!runtime) {
          descriptorLeft = actualDimension.left;
          descriptorRight = actualDimension.right;
        }
      } else {
        descriptorRight = static_cast<int64_t>(*formalExtent - 1);
      }
      ranges.append({descriptorLeft, descriptorRight});
      // Array assignment pairs elements left-to-left (7.6). C indexes the
      // resulting formal from its lowest SV index (H.7.6). An open dimension
      // takes its bounds and direction from the actual.
      const auto &boundDimension =
          formalUnsized ? actualDimension : formalDimension;
      sourceRanges.append({boundDimension.left, boundDimension.right});
      bool descending = boundDimension.left > boundDimension.right;

      Type child = childType(sourceType);
      std::optional<uint64_t> childSpan =
          child ? sim::getProvenanceSpan(child) : std::nullopt;
      if (!childSpan || *childSpan == 0 || *childSpan > INT64_MAX)
        return emitError(location)
                   << "DPI open-array dimension has no bounded element layout",
               failure();
      // Managed containers are always two-state handle words even when their
      // eventual leaf type is four-state. Only the immediate provenance view
      // determines whether container_export_fixed has an unknown plane.
      bool childFourState = sim::containsFourStateLeaf(child);
      if (runtime) {
        uint32_t kind =
            actualDimension.kind == SemanticDimensionKind::Queue ? 2u : 1u;
        int64_t mode = TALOS_RT_DPI_SHAPE_OPEN;
        if (!formalUnsized)
          mode = descending ? TALOS_RT_DPI_SHAPE_SIZED_REVERSE
                            : TALOS_RT_DPI_SHAPE_SIZED;
        shapePlan.append(
            {static_cast<int64_t>(kind), descriptorLeft, descriptorRight, 0, 0,
             static_cast<int64_t>(*childSpan), childFourState ? 1 : 0, mode});
        hasRuntimeShape = true;
        simpleRootRuntime &= formalUnsized;
      } else {
        auto storageStride = sim::getArrayElementStorageStride(sourceType);
        if (!storageStride)
          return emitError(location)
                     << "DPI open-array fixed dimension has no bounded stride",
                 failure();
        uint64_t stride = *storageStride;
        if (stride == 0 || stride > INT64_MAX ||
            (*actualExtent - 1) > INT64_MAX / stride)
          return emitError(location)
                     << "DPI open-array fixed dimension stride overflows",
                 failure();
        uint64_t start = descending ? (*actualExtent - 1) * stride : 0;
        int64_t signedStride = descending ? -static_cast<int64_t>(stride)
                                          : static_cast<int64_t>(stride);
        shapePlan.append({0, descriptorLeft, descriptorRight,
                          static_cast<int64_t>(start), signedStride,
                          static_cast<int64_t>(*childSpan),
                          childFourState ? 1 : 0,
                          formalUnsized ? TALOS_RT_DPI_SHAPE_OPEN
                                        : TALOS_RT_DPI_SHAPE_SIZED});
      }
      sourceType = child;
    }
    uint32_t elementWidth = elementABI->width;
    uint32_t storage = 0;
    if (hasRuntimeShape) {
      elementLayout =
          makeDPIAggregateABI(element, *normalizedElement, location, builder,
                              /*compactTransport=*/false);
      std::optional<uint64_t> span = sim::getProvenanceSpan(*normalizedElement);
      if (failed(elementLayout) || !span || *span == 0 ||
          *span > std::numeric_limits<uint32_t>::max())
        return emitError(location)
                   << "DPI dynamic open-array element has no bounded layout",
               failure();
      elementWidth = static_cast<uint32_t>(*span);
      storage = simpleRootRuntime ? 1u : 2u;
    }
    std::optional<unsigned> transportWidth;
    if (storage == 0) {
      std::optional<SmallVector<uint64_t>> plan =
          sim::getDPIAggregateBitStreamPlan(transportType);
      uint64_t width = plan ? (*plan)[3] : 0;
      if (width != 0 && width <= UINT_MAX)
        transportWidth = static_cast<unsigned>(width);
      else
        transportWidth = getDPITransportWidth(transportType);
    } else if (storage == 1) {
      transportWidth = 64;
    } else if (std::optional<uint64_t> width =
                   sim::getProvenanceSpan(transportType);
               width && *width <= UINT_MAX) {
      transportWidth = static_cast<unsigned>(*width);
    }
    if (!transportWidth || *transportWidth == 0)
      return emitError(location)
                 << "DPI open-array actual has no bounded transport for "
                 << transportType,
             failure();
    int64_t packedLeft = static_cast<int64_t>(elementABI->width) - 1;
    bool elementFourState = sim::containsFourStateLeaf(*normalizedElement);
    return dpi::OpenArrayABIAttr::get(
        builder.getContext(), storage,
        static_cast<dpi::ABIKind>(elementABI->kind), elementWidth,
        *transportWidth, sim::containsFourStateLeaf(transportType),
        elementFourState, elementLayout->getCSize(),
        elementLayout->getCAlignment(), elementLayout->getStringCount(),
        elementLayout->getLeaves(), packedLeft, 0,
        builder.getDenseI64ArrayAttr(ranges),
        builder.getDenseI64ArrayAttr(sourceRanges),
        builder.getDenseI64ArrayAttr(storage == 2 ? shapePlan
                                                  : ArrayRef<int64_t>{}));
  };
  auto makeAggregateLayout =
      [&](Type semanticType,
          Type normalizedType) -> FailureOr<dpi::AggregateABIAttr> {
    return makeDPIAggregateABI(semanticType, normalizedType, location, builder);
  };
  for (auto [child, formalAttr] : llvm::zip_equal(actuals, formals)) {
    auto formal = cast<sim::CalleeFormalAttr>(formalAttr);
    sim::FormalDirection direction = formal.getDirection();
    bool isInput = direction == sim::FormalDirection::In;
    Operation *actual = isInput ? child : getCopyOutActual(child);
    Type formalType = formal.getType();
    bool formalSigned = formal.getIsSigned();
    Type formalSemantic = formal.getSemanticType();
    uint32_t dpiCategory = 0;
    if (formalSemantic) {
      FailureOr<DPIABIKind> category = getDPIABIKind(formalSemantic, location);
      if (failed(category))
        return failure();
      dpiCategory = static_cast<uint32_t>(*category);
    }
    bool dpiImport = dpi::has<dpi::ImportId>(op);
    bool openFormal = dpiImport && dpiCategory == static_cast<uint32_t>(
                                                      DPIABIKind::OpenArray);
    if (openFormal) {
      // Slang may wrap a dynamic actual in an implicit conversion to a sized
      // outer formal containing open dimensions. Bind the descriptor to the
      // original value so it can check the extent and retain the inner bounds.
      if (auto cast = dyn_cast<semantic::SVConversionExpressionOp>(actual);
          cast && cast.getSemanticType() == formalSemantic) {
        auto implicit = cast->getAttrOfType<BoolAttr>("is_implicit");
        if (implicit && implicit.getValue()) {
          auto children = getChildren(cast);
          if (children.size() != 1)
            return cast.emitOpError("requires one DPI argument to convert"),
                   failure();
          actual = children.front();
        }
      }
      auto semanticType = actual->getAttrOfType<TypeAttr>("semantic_type");
      if (!semanticType)
        return emitError(location,
                         "DPI open-array binding has no semantic shape"),
               failure();

      auto actualType = getNormalizedSemanticType(actual);
      if (failed(actualType))
        return failure();
      bool outputOnly = direction == sim::FormalDirection::Out;
      if (outputOnly && isa<sim::DynamicArrayType, sim::QueueType>(*actualType))
        return emitError(location)
                   << "dynamic-array and queue actuals cannot be passed to "
                      "an output DPI open-array formal with unsized dimensions",
               failure();
      auto layout = makeOpenArrayLayout(formalSemantic, semanticType.getValue(),
                                        *actualType);
      if (failed(layout))
        return failure();

      Value value;
      ActualSelectors selectors;
      // A static output needs only its type on entry. Evaluate the lvalue
      // (including any subscript side effects) when copying back on return.
      if (outputOnly && layout->getStorage() == 0) {
        unsigned width = static_cast<unsigned>(layout->getTransportWidth());
        Type plane =
            layout->getTransportFourState()
                ? Type(sim::LogicType::get(builder.getContext(), width))
                : Type(builder.getIntegerType(width));
        value = createDefaultValue(builder, location, plane);
      } else {
        llvm::SaveAndRestore project(projectingActual);
        llvm::SaveAndRestore capture(actualSelectors);
        if (!isInput) {
          if (failed(prepareActualSelectors(actual, /*increments=*/!outputOnly,
                                            selectors, location)))
            return failure();
          projectingActual = true;
          actualSelectors = selectors;
        }
        auto loaded = lowerExpression(actual);
        if (failed(loaded))
          return failure();
        auto transport =
            layout->getStorage() == 0 ? packOpenArrayActual(*loaded) : loaded;
        if (failed(transport))
          return failure();
        value = *transport;
      }
      dpiOperandABI.push_back(dpi::ABIAttr::get(
          builder.getContext(), dpi::ABIKind::OpenArray,
          static_cast<dpi::ArgumentDirection>(direction),
          layout->getElementWidth(), layout->getFourState(), false));
      dpiOpenArrayLayouts.push_back(*layout);
      dpiAggregateLayouts.push_back(builder.getUnitAttr());
      operands.push_back(inputValue(actual, value));
      if (!isInput)
        copyOuts.push_back({actual,
                            {},
                            value.getType(),
                            false,
                            static_cast<uint32_t>(dpi::ABIKind::OpenArray),
                            layout->getElementWidth(),
                            layout->getFourState(),
                            *layout,
                            {},
                            std::move(selectors)});
      continue;
    }
    dpi::AggregateABIAttr formalAggregateLayout;
    if (dpiImport) {
      if (isa<semantic::DynArrayType, semantic::QueueType,
              semantic::AssocArrayType, sim::DynamicArrayType, sim::QueueType,
              sim::AssocArrayType>(formalType)) {
        emitError(location)
            << "DPI-C dynamic-array, queue, and associative-array "
               "marshalling is unsupported";
        return failure();
      }
      bool aggregateFormal =
          dpiCategory == static_cast<uint32_t>(dpi::ABIKind::UnpackedAggregate);
      std::optional<unsigned> width = getDPITransportWidth(formalType);
      if (aggregateFormal)
        if (std::optional<uint64_t> span = sim::getProvenanceSpan(formalType);
            span && *span <= std::numeric_limits<unsigned>::max())
          width = static_cast<unsigned>(*span);
      if (!width) {
        emitError(location) << "DPI formal has no fixed transport width";
        return failure();
      }
      if (aggregateFormal) {
        if (!formalSemantic)
          return failure();
        FailureOr<dpi::AggregateABIAttr> layout =
            makeAggregateLayout(formalSemantic, formalType);
        if (failed(layout))
          return failure();
        formalAggregateLayout = *layout;
      }
      dpiOperandABI.push_back(dpi::ABIAttr::get(
          builder.getContext(), static_cast<dpi::ABIKind>(dpiCategory),
          static_cast<dpi::ArgumentDirection>(direction), *width,
          aggregateFormal ? streamContainsFourState(formalType)
                          : isDPIFourState(formalType),
          formalSigned));
      dpiOpenArrayLayouts.push_back(builder.getUnitAttr());
      dpiAggregateLayouts.push_back(formalAggregateLayout
                                        ? Attribute(formalAggregateLayout)
                                        : Attribute(builder.getUnitAttr()));
    }

    if (isInput) {
      FailureOr<Value> argument = lowerExpression(actual);
      if (failed(argument))
        return failure();
      FailureOr<Value> converted = convert(
          *argument, formalType, isSignedNode(actual), location, formalSigned);
      if (failed(converted))
        return failure();
      operands.push_back(inputValue(actual, *converted));
      continue;
    }

    if (direction == sim::FormalDirection::Ref) {
      // Repeatable calls have only const ref arguments. Bind the argument
      // to its sampled value, including the default before the first tick
      // (16.5.1, 16.6).
      if (sim::has<sim::metadata::RepeatableCall>(op) &&
          (clockedHistoryRead || sampleAssertionDefaults ||
           sampleAssertionValues)) {
        auto value = lowerExpression(actual);
        if (failed(value))
          return failure();
        auto refType =
            sim::RefType::get(builder.getContext(), value->getType());
        Value copy =
            sim::SimRefAllocOp::create(builder, location, refType, *value);
        auto argument =
            bindReferenceArgument(copy, formalType, location, reportingCall);
        if (failed(argument))
          return failure();
        operands.push_back(*argument);
        continue;
      }
      FailureOr<Value> destination = [&] {
        llvm::SaveAndRestore passed(referenceActual, actual);
        return lowerExpression(actual, true);
      }();
      if (failed(destination))
        return failure();
      bool argumentRef = formal.getArgumentRef();
      if (directTask && !argumentRef) {
        if (!isa<sim::RefType>((*destination).getType())) {
          emitError(location) << "task ref actual must be directly addressable";
          return failure();
        }
        if (failed(recordReferenceRead(*destination, location)))
          return failure();
        operands.push_back(*destination);
        continue;
      }
      FailureOr<Value> argument = bindReferenceArgument(
          *destination, formalType, location, reportingCall);
      if (failed(argument)) {
        emitError(location)
            << "ref actual type must exactly match the formal type";
        return failure();
      }
      operands.push_back(*argument);
      continue;
    }

    Value initial;
    ActualSelectors selectors;
    if (direction == sim::FormalDirection::Out) {
      bool staticFormal = formal.getIsStatic();
      initial = staticFormal && isa<sim::EventType>(formalType)
                    ? sim::SimEventNullOp::create(builder, location, formalType)
                          .getResult()
                    : createDefaultValue(builder, location, formalType);
      if (!initial) {
        emitError(location)
            << "cannot materialize an output-formal default for type "
            << formalType;
        return failure();
      }
    } else {
      FailureOr<Value> copied = copyInFromActual(
          actual, formalType, formalSigned, selectors, location);
      if (failed(copied))
        return failure();
      initial = *copied;
    }
    operands.push_back(cloneSequentialValue(initial, location));
    Value taskDestination;
    if (directTask) {
      // IEEE 1800-2023 13.5.1: a task's changes to a formal stay invisible
      // outside it until it returns, so the formal has its own storage.
      taskDestination = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), formalType), initial);
      operands.push_back(taskDestination);
    }
    copyOuts.push_back(
        {actual,
         taskDestination,
         formalType,
         formalSigned,
         dpiCategory,
         formalAggregateLayout
             ? static_cast<uint32_t>(
                   sim::getProvenanceSpan(formalType).value_or(0))
             : getDPITransportWidth(formalType).value_or(0),
         formalAggregateLayout ? streamContainsFourState(formalType)
                               : isDPIFourState(formalType),
         {},
         formalAggregateLayout,
         std::move(selectors)});
  }

  llvm::StringSet<> readCaptures;
  if (auto reads = sim::get<sim::metadata::CalleeReadCaptures>(op))
    for (Attribute read : reads)
      readCaptures.insert(cast<StringAttr>(read).getValue());
  auto pathSet = [](ArrayAttr paths) {
    llvm::StringSet<> set;
    if (paths)
      for (Attribute path : paths)
        set.insert(cast<StringAttr>(path).getValue());
    return set;
  };
  llvm::StringSet<> writtenCaptures =
      pathSet(sim::get<sim::metadata::CalleeWrittenCaptures>(op));
  llvm::StringSet<> partWrittenCaptures =
      pathSet(sim::get<sim::metadata::CalleePartWrittenCaptures>(op));
  // Of a select with constant bounds the function reads the longest static
  // prefix (11.5.3), which the process watches.
  auto readWindows = sim::get<sim::metadata::CalleeReadWindows>(op);
  auto readWindow = [&](StringRef path) {
    return readWindows ? readWindows.getAs<DenseI64ArrayAttr>(path)
                       : DenseI64ArrayAttr{};
  };
  // The dynamic arrays a read variable holds are watched for the function
  // only when it may read into them.
  llvm::StringSet<> containerReadCaptures =
      pathSet(sim::get<sim::metadata::CalleeContainerReadCaptures>(op));
  bool excludeWrittenSensitivity =
      function.getEntryKind() == sim::EntryKind::AlwaysComb ||
      function.getEntryKind() == sim::EntryKind::AlwaysLatch;
  bool includeCalleeReadSensitivity = calleeBodyReadsAreSensitive(
      sim::has<sim::metadata::IsTask>(op) || dpi::has<dpi::Task>(op));
  // 9.2.2.2.1(b): what a called function writes is not an input of
  // always_comb or always_latch. A variable it writes only in part stays one
  // for its other parts (11.5.3).
  // Nor is what only method calls of objects in the function read (9.2.2.2.1).
  llvm::StringSet<> methodReads =
      pathSet(sim::get<sim::metadata::CalleeMethodReads>(op));
  auto excludedRead = [&](StringRef path) {
    return excludeWrittenSensitivity && (methodReads.contains(path) ||
                                         (writtenCaptures.contains(path) &&
                                          !partWrittenCaptures.contains(path)));
  };
  if (!virtualCallees)
    for (const auto &read : readCaptures) {
      if (!includeCalleeReadSensitivity || excludedRead(read.getKey()))
        continue;
      Value capture = values.lookup(read.getKey());
      if (!capture)
        capture = lvalues.lookup(read.getKey());
      if (capture && failed(recordCalleeRead(
                         capture, containerReadCaptures.contains(read.getKey()),
                         readWindow(read.getKey()), location)))
        return failure();
    }
  if (!virtualCallees)
    if (auto captures = sim::get<sim::metadata::CalleeCaptures>(op))
      for (Attribute captureAttr : captures) {
        StringRef path = cast<StringAttr>(captureAttr).getValue();
        Value capture = values.lookup(path);
        if (!capture) {
          emitError(location)
              << "direct callee capture has no frozen local binding: " << path;
          return failure();
        }
        if (includeCalleeReadSensitivity && readCaptures.contains(path) &&
            !excludedRead(path) &&
            failed(recordCalleeRead(capture,
                                    containerReadCaptures.contains(path),
                                    readWindow(path), location)))
          return failure();
        operands.push_back(capture);
      }
  // A callee that drives a net through a clocking output also takes that
  // output's driver (IEEE 1800-2023 14.16), after its other captures. A caller
  // that does not drive the net holds none: take it from the design.
  auto appendDrivers = [&](FlatSymbolRefAttr target,
                           SmallVectorImpl<Value> &arguments) {
    const auto *signature = snapshot.getCallable(target);
    if (!signature)
      return;
    for (unsigned position = arguments.size(),
                  end = signature->type.getNumInputs();
         position < end; ++position) {
      auto driverType =
          dyn_cast<sim::DriverType>(signature->type.getInput(position));
      auto attrs =
          signature->argAttrs
              ? dyn_cast_or_null<DictionaryAttr>(signature->argAttrs[position])
              : DictionaryAttr{};
      auto descriptor = attrs ? attrs.getAs<IntegerAttr>(
                                    sim::metadata::DescriptorId::getNameStr())
                              : IntegerAttr{};
      if (!driverType || !descriptor)
        return;
      arguments.push_back(getVirtualInterfaceHandle(
          descriptor.getValue().getZExtValue(), driverType, location));
    }
  };
  if (!virtualCallees)
    appendDrivers(callee, operands);
  // What the function reaches through a virtual interface handle is read and
  // written as a variable it captures is.
  if (includeCalleeReadSensitivity) {
    if (!excludeWrittenSensitivity &&
        failed(recordCalleeVirtualInterfaceReads(op, location)))
      return failure();
    recordCalleeWrites(op, CalleeKind::Function, location);
  }
  bool dpiTask = dpi::has<dpi::Task>(op);
  const auto *callable = snapshot.getCallable(callee);
  bool voidFunction = callable && callable->voidFunction;
  bool hasFunctionResult = !dpiTask && !directTask && !voidFunction;
  SmallVector<Type> callResultTypes;
  if (hasFunctionResult) {
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    if (failed(resultType))
      return failure();
    callResultTypes.push_back(*resultType);
  }
  if (!directTask)
    for (const CopyOut &copyOut : copyOuts)
      callResultTypes.push_back(copyOut.resultType);
  SmallVector<Value> callResults;
  auto selectVirtualCandidate = [&](sim::VirtualInterfaceCalleeAttr candidate) {
    Block *matched = addBlock();
    Block *next = addBlock();
    Value expected = arith::ConstantOp::create(
        builder, location, builder.getI64IntegerAttr(candidate.getScope()));
    Value equal = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, virtualScope, expected);
    cf::CondBranchOp::create(builder, location, equal, matched, ValueRange{},
                             next, ValueRange{});
    setCurrent(matched);
    return next;
  };
  auto dispatchVirtualCall = [&](auto emitCall) -> LogicalResult {
    Block *merge = addBlock();
    for (Type type : callResultTypes)
      merge->addArgument(type, location);
    // The port access has already checked the handle (25.9).
    size_t remaining = virtualCallees.size();
    for (auto candidate :
         virtualCallees.getAsRange<sim::VirtualInterfaceCalleeAttr>()) {
      Block *next = portCall && --remaining == 0
                        ? nullptr
                        : selectVirtualCandidate(candidate);
      FailureOr<ResultRange> results = emitCall(candidate);
      if (failed(results))
        return failure();
      cf::BranchOp::create(builder, location, merge, *results);
      if (next)
        setCurrent(next);
    }
    if (!portCall &&
        failed(emitRuntimeFatal(
            location, "virtual interface call used a null or invalid handle.")))
      return failure();
    setCurrent(merge);
    llvm::append_range(callResults, merge->getArguments());
    return success();
  };
  if (IntegerAttr importID = dpi::get<dpi::ImportId>(op)) {
    if (operands.empty())
      return emitError(location) << "DPI call is missing its runtime context",
             failure();
    Value runtimeContext = operands.front();
    operands.erase(operands.begin());
    SmallVector<Attribute> signature(dpiOperandABI);
    if (hasFunctionResult) {
      Type resultType = callResultTypes.front();
      std::optional<unsigned> width = getDPITransportWidth(resultType);
      if (!width)
        return emitError(location)
                   << "DPI function result has no fixed transport width",
               failure();
      auto semanticResult = op->getAttrOfType<TypeAttr>("semantic_type");
      if (!semanticResult)
        return emitError(location)
                   << "DPI function result has no semantic ABI type",
               failure();
      FailureOr<DPIABIKind> resultCategory =
          getDPIABIKind(semanticResult.getValue(), location);
      if (failed(resultCategory))
        return failure();
      signature.push_back(dpi::ABIAttr::get(
          builder.getContext(), static_cast<dpi::ABIKind>(*resultCategory),
          dpi::ArgumentDirection::Result, *width, isDPIFourState(resultType),
          isSignedSemanticType(semanticResult.getValue())));
      dpiOpenArrayLayouts.push_back(builder.getUnitAttr());
      dpiAggregateLayouts.push_back(builder.getUnitAttr());
    }
    for (const CopyOut &copyOut : copyOuts) {
      if (copyOut.dpiWidth == 0)
        return emitError(location)
                   << "DPI copy-out has no fixed transport width",
               failure();
      signature.push_back(dpi::ABIAttr::get(
          builder.getContext(), static_cast<dpi::ABIKind>(copyOut.dpiCategory),
          dpi::ArgumentDirection::Output, copyOut.dpiWidth,
          copyOut.dpiFourState, copyOut.formalSigned));
      dpiOpenArrayLayouts.push_back(copyOut.openArray
                                        ? Attribute(copyOut.openArray)
                                        : Attribute(builder.getUnitAttr()));
      dpiAggregateLayouts.push_back(copyOut.aggregate
                                        ? Attribute(copyOut.aggregate)
                                        : Attribute(builder.getUnitAttr()));
    }
    FileLineColLoc fileLocation = dyn_cast<FileLineColLoc>(location);
    StringRef sourceFile =
        fileLocation ? fileLocation.getFilename() : StringRef{};
    uint32_t sourceLine = fileLocation ? fileLocation.getLine() : 0;
    uint32_t sourceColumn = fileLocation ? fileLocation.getColumn() : 0;
    SmallVector<Type> dpiResultTypes(callResultTypes);
    dpiResultTypes.push_back(runtime::StatusType::get(builder.getContext()));
    auto emitImport = [&](IntegerAttr scope) -> ResultRange {
      auto call = retainCallSite(sim::SimDPICallOp::create(
          builder, location, dpiResultTypes, importID,
          dpi::get<dpi::CIdentifier>(op), scope,
          builder.getArrayAttr(signature),
          builder.getBoolAttr(dpi::has<dpi::Pure>(op)),
          builder.getBoolAttr(dpi::has<dpi::Context>(op)),
          builder.getBoolAttr(dpiTask), builder.getStringAttr(sourceFile),
          builder.getI32IntegerAttr(sourceLine),
          builder.getI32IntegerAttr(sourceColumn), runtimeContext, operands,
          builder.getArrayAttr(dpiOpenArrayLayouts),
          builder.getArrayAttr(dpiAggregateLayouts),
          /*logical_inputs=*/IntegerAttr{}));
      sim::SimStatusCheckOp::create(builder, location,
                                    call.getResults().back());
      return call.getResults().drop_back();
    };
    if (!virtualCallees)
      llvm::append_range(callResults, emitImport(dpi::get<dpi::ScopeId>(op)));
    else if (failed(dispatchVirtualCall(
                 [&](sim::VirtualInterfaceCalleeAttr candidate)
                     -> FailureOr<ResultRange> {
                   const auto *signature =
                       snapshot.getCallable(candidate.getCallee());
                   auto scope = signature ? signature->dpiScope : IntegerAttr{};
                   if (!scope)
                     return emitError(
                                location,
                                "virtual DPI import has no declaration scope"),
                            failure();
                   return emitImport(scope);
                 })))
      return failure();
  } else if (!directTask) {
    if (!virtualCallees) {
      FlatSymbolRefAttr targetCallee = callee;
      SmallVector<Value> callOperands(operands);
      if (auto sampledReads = sim::get<sim::metadata::SampledExternalReads>(op);
          sampledReads && !sampledReads.empty() &&
          (clockedHistoryRead || sampleAssertionDefaults)) {
        SmallVector<Type> extraTypes;
        SmallVector<DictionaryAttr> extraArgAttrs;
        std::string stubKey = callee.getValue().str();
        for (Attribute entryAttr : sampledReads) {
          auto entry = cast<DictionaryAttr>(entryAttr);
          FailureOr<Value> sampledVal =
              lowerSampledExternalRead(entry, location);
          if (failed(sampledVal))
            return failure();
          callOperands.push_back(*sampledVal);
          extraTypes.push_back((*sampledVal).getType());
          extraArgAttrs.push_back(
              captureMetadata(builder, sim::CaptureKind::Value));
          auto id = entry.getAs<IntegerAttr>("id").getValue().getZExtValue();
          bool isNet = entry.getAs<BoolAttr>("is_net").getValue();
          stubKey += (isNet ? "|n:" : "|s:") + std::to_string(id);
        }
        auto existingStub = sampledCallStubs.find(stubKey);
        if (existingStub != sampledCallStubs.end()) {
          targetCallee = existingStub->second;
        } else {
          MLIRContext *context = function.getContext();
          uint64_t stubID = stableCodeUnitID(
              (Twine("$sampled_call|") + stubKey).str());
          std::string stubSym =
              (function.getSymName() + ".$sampled_call." + Twine(stubID)).str();
          SmallVector<Type> stubInputs;
          for (Value operand : operands)
            stubInputs.push_back(operand.getType());
          llvm::append_range(stubInputs, extraTypes);
          SmallVector<DictionaryAttr> stubArgAttrs;
          const auto *callableInfo = snapshot.getCallable(callee);
          if (callableInfo && callableInfo->argAttrs &&
              callableInfo->argAttrs.size() == operands.size()) {
            for (Attribute attr : callableInfo->argAttrs)
              stubArgAttrs.push_back(cast<DictionaryAttr>(attr));
          } else {
            for (size_t idx = 0; idx < operands.size(); ++idx)
              stubArgAttrs.push_back(captureMetadata(
                  builder,
                  idx == 0 ? sim::CaptureKind::Context
                           : sim::CaptureKind::Value));
          }
          llvm::append_range(stubArgAttrs, extraArgAttrs);
          OpBuilder outlineBuilder = getOutlineBuilder();
          uint64_t codeUnitID = stableCodeUnitID(
              (Twine("$sampled_call_fn|") + stubSym).str());
          sim::SimCodeUnitDeclOp::create(
              outlineBuilder, location, codeUnitID, getCodeUnit().scopeID,
              sim::EntryKind::Function, outlineBuilder.getStringAttr(stubSym),
              outlineBuilder.getStringAttr("sampled call"),
              outlineBuilder.getUnitAttr());
          SmallVector<NamedAttribute> stubAttrs{
              outlineBuilder.getNamedAttr("internal",
                                          outlineBuilder.getUnitAttr()),
              outlineBuilder.getNamedAttr(
                  "code_unit_id",
                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
              outlineBuilder.getNamedAttr(
                  "home_region",
                  sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
              outlineBuilder.getNamedAttr(
                  "domain", sim::ExecutionDomainAttr::get(
                                context, sim::ExecutionDomain::Design)),
              sim::named<sim::metadata::HierarchicalName>(
                  outlineBuilder.getStringAttr(stubSym)),
              sim::named<sim::metadata::SampledCallTarget>(callee),
              sim::named<sim::metadata::SampledCallReads>(sampledReads),
          };
          if (sim::has<sim::metadata::VoidFunction>(op))
            stubAttrs.push_back(sim::named<sim::metadata::VoidFunction>(
                outlineBuilder.getUnitAttr()));
          sim::SimFuncOp stub = sim::SimFuncOp::create(
              outlineBuilder, location, stubSym,
              FunctionType::get(context, stubInputs, callResultTypes),
              sim::EntryKind::Function, stubAttrs, stubArgAttrs);
          SymbolTable::setSymbolVisibility(stub,
                                           SymbolTable::Visibility::Private);
          stub.getBody().getBlocks().clear();
          sim::mark<sim::metadata::Lowered>(stub);
          targetCallee = FlatSymbolRefAttr::get(stub.getSymNameAttr());
          sampledCallStubs[stubKey] = targetCallee;
        }
      }
      auto call = retainCallSite(
          sim::SimCallOp::create(builder, location, callResultTypes,
                                 targetCallee, callOperands, ArrayAttr{},
                                 ArrayAttr{}));
      if (targetCallee != callee)
        sim::remove<sim::metadata::VpiCallSite>(call);
      llvm::append_range(callResults, call.getResults());
    } else {
      auto emitFunction = [&](sim::VirtualInterfaceCalleeAttr candidate)
          -> FailureOr<ResultRange> {
        SmallVector<Value> candidateOperands(operands);
        for (Attribute captureAttr : candidate.getCaptures()) {
          StringRef path = cast<StringAttr>(captureAttr).getValue();
          Value capture = values.lookup(path);
          if (!capture)
            return emitError(location)
                       << "virtual-interface callee capture has no binding: "
                       << path,
                   failure();
          candidateOperands.push_back(capture);
        }
        appendDrivers(candidate.getCallee(), candidateOperands);
        llvm::StringSet<> candidateWrites;
        if (ArrayAttr writes = candidate.getWrites())
          for (Attribute writeAttr : writes)
            candidateWrites.insert(cast<StringAttr>(writeAttr).getValue());
        for (Attribute readAttr : candidate.getReads()) {
          StringRef path = cast<StringAttr>(readAttr).getValue();
          if (!includeCalleeReadSensitivity ||
              (excludeWrittenSensitivity && candidateWrites.contains(path) &&
               !partWrittenCaptures.contains(path)))
            continue;
          Value capture = values.lookup(path);
          if (excludeWrittenSensitivity && methodReads.contains(path))
            continue;
          if (capture && failed(recordCalleeRead(capture, /*containers=*/false,
                                                 readWindow(path), location)))
            return failure();
        }
        auto selected = retainCallSite(sim::SimCallOp::create(
            builder, location, callResultTypes, candidate.getCallee(),
            candidateOperands, ArrayAttr{}, ArrayAttr{}));
        return selected.getResults();
      };
      if (failed(dispatchVirtualCall(emitFunction)))
        return failure();
    }
  } else {
    Block *continuation = addBlock();
    if (!virtualCallees) {
      retainCallSite(sim::SimTaskCallOp::create(
          builder, location, callee, operands,
          builder.getI64IntegerAttr(operands.size()),
          schedule::ContinuationSiteAttr{}, continuation));
    } else {
      for (auto candidate :
           virtualCallees.getAsRange<sim::VirtualInterfaceCalleeAttr>()) {
        Block *next = selectVirtualCandidate(candidate);
        SmallVector<Value> candidateOperands(operands);
        for (Attribute captureAttr : candidate.getCaptures()) {
          StringRef path = cast<StringAttr>(captureAttr).getValue();
          Value capture = values.lookup(path);
          if (!capture)
            return emitError(location)
                       << "virtual-interface task capture has no binding: "
                       << path,
                   failure();
          candidateOperands.push_back(capture);
        }
        appendDrivers(candidate.getCallee(), candidateOperands);
        llvm::StringSet<> candidateWrites;
        if (ArrayAttr writes = candidate.getWrites())
          for (Attribute writeAttr : writes)
            candidateWrites.insert(cast<StringAttr>(writeAttr).getValue());
        for (Attribute readAttr : candidate.getReads()) {
          StringRef path = cast<StringAttr>(readAttr).getValue();
          if (!includeCalleeReadSensitivity ||
              (excludeWrittenSensitivity && candidateWrites.contains(path) &&
               !partWrittenCaptures.contains(path)))
            continue;
          Value capture = values.lookup(path);
          if (excludeWrittenSensitivity && methodReads.contains(path))
            continue;
          if (capture && failed(recordCalleeRead(capture, /*containers=*/false,
                                                 readWindow(path), location)))
            return failure();
        }
        retainCallSite(sim::SimTaskCallOp::create(
            builder, location, candidate.getCallee(), candidateOperands,
            builder.getI64IntegerAttr(candidateOperands.size()),
            schedule::ContinuationSiteAttr{}, continuation));
        setCurrent(next);
      }
      if (failed(emitRuntimeFatal(
              location,
              "virtual interface task call used a null or invalid handle.")))
        return failure();
    }
    setCurrent(continuation);
  }
  if (!directTask && failed(emitTerminationPoll(location)))
    return failure();
  if (!directTask) {
    for (auto [index, copyOut] : llvm::enumerate(copyOuts)) {
      Value result = callResults[index + (hasFunctionResult ? 1 : 0)];
      if (failed(copyOutToActual(
              copyOut.actual, {}, result, copyOut.formalSigned,
              copyOut.selectors, location,
              copyOut.openArray && copyOut.openArray.getStorage() == 0)))
        return failure();
    }
  } else {
    for (const CopyOut &copyOut : copyOuts) {
      FailureOr<Value> returned =
          loadReference(copyOut.taskDestination, location);
      if (failed(returned) ||
          failed(copyOutToActual(copyOut.actual, {}, *returned,
                                 copyOut.formalSigned, copyOut.selectors,
                                 location)))
        return failure();
    }
  }
  if (hasFunctionResult)
    return callResults.front();
  return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                   builder.getBoolAttr(false))
      .getResult();
}

FailureOr<Value>
UnitLowering::lowerNewClass(semantic::SVNewClassExpressionOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  auto recordReadCaptures = [&](Operation *source) {
    if (!methodBodyReadsAreSensitive())
      return;
    if (auto reads = sim::get<sim::metadata::CalleeReadCaptures>(source))
      for (Attribute readAttr : reads) {
        StringRef path = cast<StringAttr>(readAttr).getValue();
        Value capture = values.lookup(path);
        if (!capture)
          capture = lvalues.lookup(path);
        if (capture)
          recordSensitivity(capture);
      }
  };
  if (children.empty()) {
    sim::ClassHandleType receiverType;
    Value receiver;
    sim::SimClassDeclOp declaration;
    if (op.getIsSuperClass()) {
      if (!thisObject || !(receiverType = dyn_cast<sim::ClassHandleType>(
                               thisObject.getType()))) {
        emitError(location) << "implicit super.new has no current this object";
        return failure();
      }
      sim::SimClassDeclOp derived =
          lookupNearestSymbolFrom<sim::SimClassDeclOp>(
              function, receiverType.getClassName());
      if (!derived || !derived.getBaseAttr()) {
        emitError(location) << "implicit super.new has no resolved base class";
        return failure();
      }
      declaration = lookupNearestSymbolFrom<sim::SimClassDeclOp>(
          function, derived.getBaseAttr());
      receiverType = sim::ClassHandleType::get(function.getContext(),
                                               derived.getBaseAttr());
      receiver = sim::SimClassCastOp::create(builder, location, receiverType,
                                             thisObject);
    } else {
      FailureOr<Type> resultType = getNormalizedSemanticType(op);
      if (failed(resultType) ||
          !(receiverType = dyn_cast<sim::ClassHandleType>(*resultType)))
        return failure();
      declaration = lookupNearestSymbolFrom<sim::SimClassDeclOp>(
          function, receiverType.getClassName());
      receiver = sim::SimClassAllocOp::create(
          builder, location, receiverType,
          function.getBody().front().getArgument(0));
      if (failed(initializeObjectRandomStream(receiver, location)))
        return failure();
    }
    auto constructor = declaration ? declaration.getImplicitConstructorAttr()
                                   : FlatSymbolRefAttr{};
    if (!constructor) {
      emitError(location)
          << "implicit class constructor has no executable implementation";
      return failure();
    }
    SmallVector<Value> arguments;
    recordReadCaptures(op);
    if (calleeBodyReadsAreSensitive(/*task=*/false))
      recordCalleeWrites(op, CalleeKind::Method, location);
    if (auto captures = sim::get<sim::metadata::CalleeCaptures>(op))
      for (Attribute captureAttr : captures) {
        StringRef path = cast<StringAttr>(captureAttr).getValue();
        Value capture = values.lookup(path);
        if (!capture) {
          emitError(location)
              << "implicit constructor capture has no frozen local binding: "
              << path;
          return failure();
        }
        arguments.push_back(capture);
      }
    sim::SimClassDirectCallOp::create(builder, location, TypeRange{},
                                      constructor, receiver, arguments);
    if (failed(emitTerminationPoll(location)))
      return failure();
    if (!op.getIsSuperClass())
      return receiver;
    return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                     builder.getBoolAttr(false))
        .getResult();
  }
  if (children.size() != 1) {
    unsupported(op) << " (constructor inventory)";
    return failure();
  }
  auto call = dyn_cast<semantic::SVCallExpressionOp>(children.front());
  if (call && isMailboxCall(call) && call.getCalleeName() == "new") {
    SmallVector<Operation *> actuals = getChildren(call);
    FailureOr<Type> resultType = queryNormalizedSemanticType(op);
    auto mailbox = succeeded(resultType)
                       ? dyn_cast<sim::MailboxType>(*resultType)
                       : sim::MailboxType{};
    if (actuals.size() != 1 || failed(resultType) || !mailbox)
      return emitError(location)
                 << "mailbox constructor requires one resolved bound",
             failure();
    FailureOr<Value> bound = lowerExpression(actuals.front());
    bound = succeeded(bound)
                ? convert(*bound, builder.getI64Type(),
                          isSignedNode(actuals.front()), location, true)
                : FailureOr<Value>(failure());
    FailureOr<ContainerElementDescriptor> descriptor =
        describeContainerElement(mailbox.getElementType(), location);
    if (failed(bound) || failed(descriptor))
      return failure();
    descriptor->typeID = mailbox.getMessageTypeID();
    return sim::SimMailboxCreateOp::create(
               builder, location, mailbox, *bound, descriptor->typeID,
               descriptor->kind, descriptor->flags, descriptor->valueSize,
               descriptor->alignment, descriptor->bitWidth,
               builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
               builder.getDenseI32ArrayAttr(descriptor->traceKinds))
        .getResult();
  }
  if (call && isSemaphoreCall(call) && call.getCalleeName() == "new") {
    SmallVector<Operation *> actuals = getChildren(call);
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    if (actuals.size() != 1 || failed(resultType) ||
        !isa<sim::SemaphoreType>(*resultType))
      return emitError(location)
                 << "semaphore constructor requires one resolved key count",
             failure();
    FailureOr<Value> keys = lowerExpression(actuals.front());
    keys = succeeded(keys)
               ? convert(*keys, builder.getI32Type(),
                         isSignedNode(actuals.front()), location, true)
               : FailureOr<Value>(failure());
    if (failed(keys))
      return failure();
    return sim::SimSemaphoreCreateOp::create(builder, location, *keys)
        .getResult();
  }
  if (call && isWeakReferenceCall(call) && call.getCalleeName() == "new") {
    SmallVector<Operation *> actuals = getChildren(call);
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    if (actuals.size() != 1 || failed(resultType) ||
        !isa<sim::ClassHandleType>(*resultType))
      return emitError(location)
                 << "weak_reference constructor requires one class handle",
             failure();
    FailureOr<Value> referent = lowerExpression(actuals.front());
    if (failed(referent) || !isa<sim::ClassHandleType>((*referent).getType()))
      return failure();
    return sim::SimWeakCreateOp::create(
               builder, location, *resultType,
               function.getBody().front().getArgument(0), *referent)
        .getResult();
  }
  auto callee =
      call ? sim::get<sim::metadata::Callee>(call) : FlatSymbolRefAttr{};
  auto formals =
      call ? sim::get<sim::metadata::CalleeFormals>(call) : ArrayAttr{};
  if (!call || !callee || !formals) {
    unsupported(op) << " (unresolved constructor"
                    << (!call ? ": missing call" : "")
                    << (call && !callee ? ": missing callee" : "")
                    << (call && !formals ? ": missing formals" : "") << ")";
    return failure();
  }

  SmallVector<Operation *> actuals = getChildren(call);
  std::optional<ArrayRef<int64_t>> defaulted = call.getDefaultedArguments();
  if (!defaulted || defaulted->size() != formals.size() ||
      llvm::any_of(*defaulted,
                   [](int64_t value) { return value != 0 && value != 1; })) {
    emitError(location)
        << "constructor has malformed default argument inventory";
    return failure();
  }
  if (actuals.size() != formals.size()) {
    emitError(location)
        << "constructor has no complete frozen formal inventory";
    return failure();
  }

  Value receiver;
  if (op.getIsSuperClass()) {
    if (!thisObject) {
      emitError(location) << "super.new has no current this object";
      return failure();
    }
    receiver = thisObject;
  } else {
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    if (failed(resultType) || !isa<sim::ClassHandleType>(*resultType))
      return failure();
    receiver =
        sim::SimClassAllocOp::create(builder, location, *resultType,
                                     function.getBody().front().getArgument(0));
    if (failed(initializeObjectRandomStream(receiver, location)))
      return failure();
  }

  struct ConstructorCopyOut {
    Operation *actual;
    Value scopeObject;
    Type formalType;
    bool formalSigned;
    ActualSelectors selectors;
  };
  SmallVector<Value> arguments;
  SmallVector<ConstructorCopyOut> copyOuts;
  size_t formalIndex = 0;
  for (auto [actual, formalAttr] : llvm::zip_equal(actuals, formals)) {
    bool usesDefault = (*defaulted)[formalIndex++] != 0;
    Value savedThisObject = thisObject;
    if (usesDefault)
      thisObject = receiver;
    llvm::scope_exit restoreThisObject([&] { thisObject = savedThisObject; });
    auto formal = cast<sim::CalleeFormalAttr>(formalAttr);
    sim::FormalDirection direction = formal.getDirection();
    Type formalType = formal.getType();
    bool formalSigned = formal.getIsSigned();
    if (direction == sim::FormalDirection::In) {
      FailureOr<Value> argument = lowerExpression(actual);
      if (failed(argument))
        return failure();
      FailureOr<Value> converted = convert(
          *argument, formalType, isSignedNode(actual), location, formalSigned);
      if (failed(converted))
        return failure();
      arguments.push_back(cloneSequentialValue(*converted, location));
      continue;
    }

    Operation *destination = getCopyOutActual(actual);
    if (direction == sim::FormalDirection::Ref) {
      FailureOr<Value> destinationRef = [&] {
        llvm::SaveAndRestore passed(referenceActual, destination);
        return lowerExpression(destination, true);
      }();
      if (failed(destinationRef))
        return failure();
      if (!getReferenceElementType(*destinationRef))
        return emitError(location)
                   << "constructor ref actuals must be variable references",
               failure();
      FailureOr<Value> argument =
          bindReferenceArgument(*destinationRef, formalType, location);
      if (failed(argument))
        return emitError(location)
                   << "constructor ref actual type must exactly match the "
                      "formal type",
               failure();
      arguments.push_back(*argument);
      continue;
    }

    Value initial;
    ActualSelectors selectors;
    if (direction == sim::FormalDirection::Out) {
      bool staticFormal = formal.getIsStatic();
      initial = staticFormal && isa<sim::EventType>(formalType)
                    ? sim::SimEventNullOp::create(builder, location, formalType)
                          .getResult()
                    : createDefaultValue(builder, location, formalType);
      if (!initial)
        return emitError(location)
                   << "cannot materialize a constructor output-formal "
                      "default for type "
                   << formalType,
               failure();
    } else {
      FailureOr<Value> copied = copyInFromActual(
          destination, formalType, formalSigned, selectors, location);
      if (failed(copied))
        return failure();
      initial = *copied;
    }
    arguments.push_back(cloneSequentialValue(initial, location));
    copyOuts.push_back({destination, usesDefault ? receiver : Value(),
                        formalType, formalSigned, std::move(selectors)});
  }
  recordReadCaptures(call);
  if (calleeBodyReadsAreSensitive(/*task=*/false))
    recordCalleeWrites(call, CalleeKind::Method, location);
  if (auto captures = sim::get<sim::metadata::CalleeCaptures>(call))
    for (Attribute captureAttr : captures) {
      StringRef path = cast<StringAttr>(captureAttr).getValue();
      Value capture = values.lookup(path);
      if (!capture) {
        emitError(location)
            << "constructor capture has no frozen local binding: " << path;
        return failure();
      }
      arguments.push_back(capture);
    }
  const auto *signature = snapshot.getCallable(callee);
  if (!signature || signature->type.getNumInputs() < 2 ||
      !isa<sim::ClassHandleType>(signature->type.getInput(1))) {
    emitError(location) << "constructor implementation has no this parameter";
    return failure();
  }
  FailureOr<Value> adjustedReceiver =
      convert(receiver, signature->type.getInput(1), false, location);
  if (failed(adjustedReceiver))
    return failure();
  SmallVector<Type> resultTypes;
  for (const ConstructorCopyOut &copyOut : copyOuts)
    resultTypes.push_back(copyOut.formalType);
  if (signature->type.getNumResults() != resultTypes.size()) {
    emitError(location)
        << "constructor implementation has inconsistent copy-out results";
    return failure();
  }
  auto invocation = sim::SimClassDirectCallOp::create(
      builder, location, resultTypes, callee, *adjustedReceiver, arguments);
  if (failed(emitTerminationPoll(location)))
    return failure();
  for (auto [result, copyOut] :
       llvm::zip_equal(invocation.getResults(), copyOuts))
    if (failed(copyOutToActual(copyOut.actual, copyOut.scopeObject, result,
                               copyOut.formalSigned, copyOut.selectors,
                               location)))
      return failure();
  if (!op.getIsSuperClass())
    return receiver;
  return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                   builder.getBoolAttr(false))
      .getResult();
}

LogicalResult UnitLowering::initializeObjectRandomStream(Value object,
                                                         Location location) {
  auto objectType = dyn_cast<sim::ClassHandleType>(object.getType());
  if (!objectType)
    return failure();
  sim::SimClassDeclOp declaration =
      lookupNearestSymbolFrom<sim::SimClassDeclOp>(function,
                                                   objectType.getClassName());
  while (declaration &&
         !sim::has<sim::metadata::RandomStateField>(declaration)) {
    if (!declaration.getBaseAttr())
      break;
    declaration = lookupNearestSymbolFrom<sim::SimClassDeclOp>(
        function, declaration.getBaseAttr());
  }
  auto stateField = declaration
                        ? sim::get<sim::metadata::RandomStateField>(declaration)
                        : FlatSymbolRefAttr{};
  auto incrementField =
      declaration ? sim::get<sim::metadata::RandomIncrementField>(declaration)
                  : FlatSymbolRefAttr{};
  if (!declaration || !stateField || !incrementField) {
    emitError(location) << "class hierarchy has no inline random stream";
    return failure();
  }

  Value context = function.getBody().front().getArgument(0);
  Value state = sim::SimRandomNextOp::create(builder, location,
                                             builder.getI64Type(), context);
  Value increment = sim::SimRandomNextOp::create(builder, location,
                                                 builder.getI64Type(), context);
  Value one = arith::ConstantOp::create(builder, location, builder.getI64Type(),
                                        builder.getI64IntegerAttr(1));
  increment = arith::OrIOp::create(builder, location, increment, one);
  Type referenceType = sim::ManagedRefType::get(
      function.getContext(), builder.getI64Type(), objectType.getClassName());
  Value stateReference = sim::SimClassFieldRefOp::create(
      builder, location, referenceType, object, stateField);
  Value incrementReference = sim::SimClassFieldRefOp::create(
      builder, location, referenceType, object, incrementField);
  sim::SimManagedStoreOp::create(builder, location, state, stateReference);
  sim::SimManagedStoreOp::create(builder, location, increment,
                                 incrementReference);
  return success();
}

} // namespace talos::simlowering
