//===- ReportCalleeReads.cpp - Report what a wait's subroutines read ------===//
//
// An event expression or wait condition is evaluated again when an object
// member, an aggregate element, or the size of a dynamically sized array that
// a method or function it calls reads changes (IEEE 1800-2023 9.4.2). Its
// observer reports the managed values its own expression reads. A call it
// makes, marked `reports_callee_reads`, calls a copy of the callee instead,
// which also reports each class property it loads and each dynamic array,
// queue or associative array it reads, and whose own calls call such copies.
// A virtual call selects the copy of the implementation for the receiver's
// dynamic class. The waiting process makes the same calls when it evaluates
// the condition before it waits, and the runtime keeps what they report.
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"

#include <limits>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMREPORTCALLEEREADSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

bool isContainer(Type type) {
  return isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(type);
}

/// Whether `operation` reads a container held in storage or in an aggregate
/// read from it, rather than making one.
bool readsStoredContainer(Operation *operation) {
  return isa<sim::SimManagedLoadOp, sim::SimRefLoadOp,
             sim::SimArgumentRefLoadOp, sim::SimContainerReadOp,
             sim::SimAssocReadOp, sim::SimAssocTryReadOp,
             sim::SimAggregateExtractOp, sim::SimArrayDynExtractOp,
             sim::SimUnionExtractOp>(operation);
}

/// Whether a loaded container handle is used only to store elements into it
/// (e.g. `dst[i] = x`), never read, queried, or copied elsewhere.
bool isWriteOnlyContainerLoad(Operation *read, Value container) {
  Value sourceRef =
      isa<sim::SimRefLoadOp, sim::SimArgumentRefLoadOp, sim::SimManagedLoadOp>(
          read)
          ? read->getOperand(0)
          : Value{};
  SmallVector<Value, 4> worklist{container};
  SmallPtrSet<Value, 8> visited;
  visited.insert(container);
  bool hasWrite = false;
  while (!worklist.empty()) {
    Value current = worklist.pop_back_val();
    for (OpOperand &use : current.getUses()) {
      Operation *user = use.getOwner();
      if (isa<sim::SimManagedIsNullOp>(user))
        continue;
      if (auto write = dyn_cast<sim::SimContainerWriteOp>(user);
          write && use.getOperandNumber() == 0) {
        hasWrite = true;
        continue;
      }
      if (auto write = dyn_cast<sim::SimAssocWriteOp>(user);
          write && use.getOperandNumber() == 0) {
        hasWrite = true;
        continue;
      }
      // Publishing a newly created container back into the exact reference it
      // was loaded from does not read or expose its contents.
      if (sourceRef &&
          isa<sim::SimRefStoreOp, sim::SimArgumentRefStoreOp,
              sim::SimManagedStoreOp>(user) &&
          use.getOperandNumber() == 0 && user->getOperand(1) == sourceRef)
        continue;
      if (auto branch = dyn_cast<BranchOpInterface>(user)) {
        for (unsigned succIdx = 0, e = branch->getNumSuccessors(); succIdx != e;
             ++succIdx) {
          SuccessorOperands ops = branch.getSuccessorOperands(succIdx);
          unsigned start = ops.getProducedOperandCount();
          for (unsigned i = 0, n = ops.size(); i != n; ++i)
            if (ops[i] == current) {
              Value arg = branch->getSuccessor(succIdx)->getArgument(start + i);
              if (visited.insert(arg).second)
                worklist.push_back(arg);
            }
        }
        continue;
      }
      return false;
    }
  }
  return hasWrite;
}

class TalosSimReportCalleeReadsPass final
    : public impl::TalosSimReportCalleeReadsPassBase<
          TalosSimReportCalleeReadsPass> {
public:
  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    SmallVector<Operation *> calls;
    design.walk([&](Operation *operation) {
      if (isa<sim::SimCallOp, sim::SimClassDirectCallOp,
              sim::SimClassVirtualCallOp>(operation) &&
          sim::has<sim::metadata::ReportsCalleeReads>(operation))
        calls.push_back(operation);
    });
    if (calls.empty()) {
      markAllAnalysesPreserved();
      return;
    }
    SymbolTable symbols(design);
    copies.clear();
    scopes.clear();
    nextCodeUnit = 1;
    for (auto unit : design.getOps<sim::SimCodeUnitDeclOp>()) {
      if (unit.getId() == std::numeric_limits<uint64_t>::max()) {
        design.emitError("no code-unit identity is left for a reporting copy");
        return signalPassFailure();
      }
      nextCodeUnit = std::max(nextCodeUnit, unit.getId() + 1);
      scopes[unit.getId()] = unit.getScopeId();
    }
    const auto &classes = getAnalysis<analysis::ClassDispatchAnalysis>();
    dispatch = &classes;
    SmallVector<sim::SimFuncOp> pending;
    for (Operation *call : calls) {
      sim::remove<sim::metadata::ReportsCalleeReads>(call);
      retarget(call, symbols, design, pending);
    }
    while (!pending.empty()) {
      sim::SimFuncOp copy = pending.pop_back_val();
      if (failed(instrument(copy, symbols, design, pending)))
        return signalPassFailure();
    }
    dispatch = nullptr;
    markAnalysesPreserved<analysis::ClassDispatchAnalysis>();
  }

private:
  /// The copy of `name` that reports its reads, or null when `name` is no
  /// function with a body.
  FlatSymbolRefAttr getCopy(StringAttr name, SymbolTable &symbols,
                            sim::SimDesignOp design,
                            SmallVectorImpl<sim::SimFuncOp> &pending) {
    if (auto found = copies.find(name); found != copies.end())
      return found->second;
    auto callee = symbols.lookup<sim::SimFuncOp>(name);
    if (!callee || callee.getBody().empty() ||
        callee.getEntryKind() != sim::EntryKind::Function ||
        callee.getBody().front().getNumArguments() == 0 ||
        !isa<sim::ContextType>(
            callee.getBody().front().getArgument(0).getType()))
      return copies[name] = FlatSymbolRefAttr{};

    OpBuilder builder(callee.getContext());
    builder.setInsertionPointAfter(callee);
    auto copy = cast<sim::SimFuncOp>(builder.clone(*callee));
    SmallString<64> base;
    (callee.getSymName() + ".__talos_reports_reads").toVector(base);
    unsigned counter = 0;
    copy.setSymName(SymbolTable::generateSymbolName<64>(
        base,
        [&](StringRef candidate) {
          return symbols.lookup(candidate) != nullptr;
        },
        counter));
    symbols.insert(copy);
    SymbolTable::setSymbolVisibility(copy, SymbolTable::Visibility::Private);
    // The copy implements no class method and no DPI export, and VPI shows
    // the source function's frame, not the copy's (37.43).
    sim::remove<sim::metadata::ClassMethod>(copy);
    sim::remove<sim::metadata::Bindings>(copy);
    for (NamedAttribute attribute :
         llvm::to_vector(copy->getDiscardableAttrs()))
      if (isa_and_nonnull<dpi::DPIDialect>(attribute.getNameDialect()))
        copy->removeDiscardableAttr(attribute.getName());
    uint64_t codeUnit = nextCodeUnit++;
    copy.setCodeUnitIdAttr(builder.getI64IntegerAttr(codeUnit));
    builder.setInsertionPointToEnd(&design.getBody().front());
    sim::SimCodeUnitDeclOp::create(
        builder, callee.getLoc(), codeUnit,
        scopes.lookup(callee.getCodeUnitId().value_or(0)),
        sim::EntryKind::Function, copy.getSymName(),
        builder.getStringAttr("function reporting its reads to a wait"),
        builder.getUnitAttr());
    pending.push_back(copy);
    return copies[name] = FlatSymbolRefAttr::get(copy.getSymNameAttr());
  }

  /// Calls `copy` with the receiver and arguments of a method call.
  sim::SimCallOp createCopyCall(OpBuilder &builder, Location location,
                                FlatSymbolRefAttr copy, SymbolTable &symbols,
                                Value context, Value receiver,
                                ValueRange arguments, TypeRange results) {
    auto function = symbols.lookup<sim::SimFuncOp>(copy.getAttr());
    Type expected = function.getFunctionType().getInput(1);
    if (receiver.getType() != expected)
      receiver =
          sim::SimClassCastOp::create(builder, location, expected, receiver);
    SmallVector<Value> operands{context, receiver};
    llvm::append_range(operands, arguments);
    return sim::SimCallOp::create(builder, location, results, copy, operands,
                                  ArrayAttr{}, ArrayAttr{});
  }

  /// Makes `call` call the copies of its callees. A call whose callee has no
  /// copy stays as it is and reports every property of its receiver instead,
  /// any of which the callee may read.
  void retarget(Operation *call, SymbolTable &symbols, sim::SimDesignOp design,
                SmallVectorImpl<sim::SimFuncOp> &pending) {
    auto caller = call->getParentOfType<sim::SimFuncOp>();
    if (!caller || caller.getBody().empty() ||
        caller.getBody().front().getNumArguments() == 0)
      return;
    Value context = caller.getBody().front().getArgument(0);
    if (!isa<sim::ContextType>(context.getType()))
      return;
    if (auto direct = dyn_cast<sim::SimCallOp>(call)) {
      if (FlatSymbolRefAttr copy = getCopy(direct.getCalleeAttr().getAttr(),
                                           symbols, design, pending)) {
        direct.setCalleeAttr(copy);
        // VPI shows the source function's frame, not the copy's (37.43).
        sim::remove<sim::metadata::VpiCallSite>(direct);
      } else if (direct.getNumOperands() > 1) {
        reportReceiverProperties(direct, context, direct->getOperand(1),
                                 design);
      }
      return;
    }
    if (auto direct = dyn_cast<sim::SimClassDirectCallOp>(call)) {
      FlatSymbolRefAttr copy =
          getCopy(direct.getCalleeAttr().getAttr(), symbols, design, pending);
      auto function =
          copy ? symbols.lookup<sim::SimFuncOp>(copy.getAttr()) : nullptr;
      if (!function || function.getFunctionType().getNumInputs() < 2)
        return reportReceiverProperties(direct, context, direct.getReceiver(),
                                        design);
      OpBuilder builder(direct);
      sim::SimCallOp replacement = createCopyCall(
          builder, direct.getLoc(), copy, symbols, context,
          direct.getReceiver(), direct.getArguments(), direct.getResultTypes());
      direct->replaceAllUsesWith(replacement);
      direct->erase();
      return;
    }
    auto virtualCall = cast<sim::SimClassVirtualCallOp>(call);
    if (!retargetVirtual(virtualCall, context, symbols, design, pending))
      reportReceiverProperties(virtualCall, context, virtualCall.getReceiver(),
                               design);
  }

  /// Before `call`, reports each property of the class of `receiver` and of
  /// its bases.
  void reportReceiverProperties(Operation *call, Value context, Value receiver,
                                sim::SimDesignOp design) {
    auto handle = dyn_cast<sim::ClassHandleType>(receiver.getType());
    if (!handle)
      return;
    llvm::SmallPtrSet<Attribute, 8> owners;
    for (sim::SimClassDeclOp declaration = dispatch->lookup(handle);
         declaration && owners.insert(declaration.getSymNameAttr()).second;
         declaration =
             declaration.getBaseAttr()
                 ? dispatch->lookup(declaration.getBaseAttr().getValue())
                 : sim::SimClassDeclOp{})
      ;
    OpBuilder builder(call);
    auto watchType = sim::ManagedWatchType::get(call->getContext());
    for (auto field : design.getOps<sim::SimClassFieldDeclOp>()) {
      // Compiler-owned fields carry no source-visible value.
      std::optional<StringRef> name = field.getDebugName();
      if (field.getIsStatic() || (name && name->starts_with("__talos_")) ||
          !owners.contains(field.getOwnerAttr().getAttr()))
        continue;
      Type referenceType = sim::ManagedRefType::get(
          call->getContext(), field.getType(), handle.getClassName());
      Value reference = sim::SimClassFieldRefOp::create(builder, call->getLoc(),
                                                        referenceType, receiver,
                                                        field.getSymNameAttr());
      Value watch = sim::SimManagedWatchOp::create(
          builder, call->getLoc(), watchType, reference,
          sim::ManagedWatchKind::Field);
      sim::SimObserverManagedReadOp::create(builder, call->getLoc(), context,
                                            watch);
    }
  }

  /// Dispatches a virtual call to the copy of the implementation that the
  /// receiver's dynamic class selects. Each concrete class compatible with
  /// the receiver is tested, a derived class before its bases, so the first
  /// that the object is an instance of is its own class. A null receiver
  /// keeps the virtual call, which reports it. False when some implementation
  /// has no copy, and the call stays as it is.
  bool retargetVirtual(sim::SimClassVirtualCallOp call, Value context,
                       SymbolTable &symbols, sim::SimDesignOp design,
                       SmallVectorImpl<sim::SimFuncOp> &pending) {
    auto receiverType =
        dyn_cast<sim::ClassHandleType>(call.getReceiver().getType());
    sim::SimClassDeclOp staticClass =
        receiverType ? dispatch->lookup(receiverType) : sim::SimClassDeclOp{};
    if (!staticClass)
      return false;
    uint64_t slot = call.getSlot();
    uint64_t signature = call.getSignatureId();
    llvm::MapVector<sim::SimClassDeclOp, FlatSymbolRefAttr> targets;
    for (sim::SimClassDeclOp candidate :
         dispatch->compatibleConcreteClasses(staticClass)) {
      sim::SimClassMethodDeclOp method =
          dispatch->resolve(candidate, slot, signature);
      if (!method || method.getIsTask() || method.getIsPure() ||
          !method.getImplementationAttr())
        return false;
      FlatSymbolRefAttr copy = getCopy(method.getImplementationAttr().getAttr(),
                                       symbols, design, pending);
      auto function =
          copy ? symbols.lookup<sim::SimFuncOp>(copy.getAttr()) : nullptr;
      if (!function || function.getFunctionType().getNumInputs() < 2)
        return false;
      targets[candidate] = copy;
    }
    // No object can be of the class: the call only reports a null receiver.
    if (targets.empty())
      return true;

    Location location = call.getLoc();
    Block *before = call->getBlock();
    Block *merge = before->splitBlock(std::next(call->getIterator()));
    for (Value result : call->getResults())
      result.replaceAllUsesWith(merge->addArgument(result.getType(), location));
    Region *region = before->getParent();
    auto addBlock = [&] {
      Block *block = new Block();
      region->getBlocks().insertAfter(merge->getIterator(), block);
      return block;
    };

    // Most derived classes first; ties keep the analysis order.
    DenseMap<Operation *, unsigned> depths;
    auto depth = [&](sim::SimClassDeclOp declaration) {
      unsigned count = 0;
      for (auto current = declaration; current && current.getBaseAttr();
           current = dispatch->lookup(current.getBaseAttr().getValue()))
        ++count;
      return count;
    };
    SmallVector<sim::SimClassDeclOp> order;
    for (auto &entry : targets) {
      depths[entry.first] = depth(entry.first);
      order.push_back(entry.first);
    }
    llvm::stable_sort(order,
                      [&](sim::SimClassDeclOp lhs, sim::SimClassDeclOp rhs) {
                        return depths.lookup(lhs) > depths.lookup(rhs);
                      });

    OpBuilder builder(call->getContext());
    // One block per copy calls it and continues at the merge.
    llvm::MapVector<FlatSymbolRefAttr, Block *> callers;
    for (sim::SimClassDeclOp declaration : order) {
      FlatSymbolRefAttr copy = targets.lookup(declaration);
      if (callers.count(copy))
        continue;
      Block *caller = addBlock();
      builder.setInsertionPointToEnd(caller);
      sim::SimCallOp direct = createCopyCall(
          builder, location, copy, symbols, context, call.getReceiver(),
          call.getArguments(), call.getResultTypes());
      cf::BranchOp::create(builder, location, merge, direct.getResults());
      callers[copy] = caller;
    }
    Block *fallback = addBlock();
    call->moveBefore(fallback, fallback->end());
    builder.setInsertionPointToEnd(fallback);
    cf::BranchOp::create(builder, location, merge, call->getResults());

    // The first test ends `before`; each failed test goes on to the next.
    Block *test = before;
    for (auto [index, declaration] : llvm::enumerate(order)) {
      Block *next = index + 1 == order.size() ? fallback : addBlock();
      builder.setInsertionPointToEnd(test);
      Value instance = sim::SimClassIsInstanceOp::create(
          builder, location, builder.getI1Type(), call.getReceiver(),
          FlatSymbolRefAttr::get(declaration.getSymNameAttr()));
      cf::CondBranchOp::create(builder, location, instance,
                               callers.lookup(targets.lookup(declaration)),
                               ValueRange{}, next, ValueRange{});
      test = next;
    }
    return true;
  }

  /// Makes `copy` report each managed value it reads, then calls the copies
  /// of its callees.
  LogicalResult instrument(sim::SimFuncOp copy, SymbolTable &symbols,
                           sim::SimDesignOp design,
                           SmallVectorImpl<sim::SimFuncOp> &pending) {
    Value context = copy.getBody().front().getArgument(0);
    auto watchType = sim::ManagedWatchType::get(copy.getContext());
    OpBuilder builder(copy.getContext());
    auto report = [&](Location location, Value watched,
                      sim::ManagedWatchKind kind) {
      Value watch = sim::SimManagedWatchOp::create(builder, location, watchType,
                                                   watched, kind);
      sim::SimObserverManagedReadOp::create(builder, location, context, watch);
    };
    SmallVector<Operation *> reads;
    SmallVector<Operation *> calls;
    SmallVector<Operation *> builtinReads;
    SmallVector<sim::SimEventTriggeredOp> triggered;
    SmallVector<sim::SimProcessStatusOp> statuses;
    SmallVector<Operation *> coverageQueries;
    copy.walk([&](Operation *operation) {
      if (isa<sim::SimCallOp, sim::SimClassDirectCallOp,
              sim::SimClassVirtualCallOp>(operation))
        calls.push_back(operation);
      else if (isa<sim::SimMailboxNumOp, sim::SimMailboxTryPutOp,
                   sim::SimMailboxTryPeekOp, sim::SimMailboxTryGetOp,
                   sim::SimSemaphoreTryGetOp>(operation))
        builtinReads.push_back(operation);
      else if (auto event = dyn_cast<sim::SimEventTriggeredOp>(operation))
        triggered.push_back(event);
      else if (auto status = dyn_cast<sim::SimProcessStatusOp>(operation))
        statuses.push_back(status);
      else if (isa<sim::SimCovergroupInstanceQueryOp,
                   sim::SimCovergroupTypeQueryOp,
                   sim::SimFunctionalCoverageGetOp>(operation))
        coverageQueries.push_back(operation);
      else if (isa<sim::SimManagedLoadOp, sim::SimArgumentRefFromManagedOp>(
                   operation) ||
               (readsStoredContainer(operation) &&
                llvm::any_of(operation->getResultTypes(), isContainer)))
        reads.push_back(operation);
    });
    // The copy's own automatics are no member or array of the design.
    llvm::erase_if(reads, [](Operation *read) {
      auto load = dyn_cast<sim::SimRefLoadOp>(read);
      return load && load.getReference().getDefiningOp<sim::SimRefAllocOp>();
    });
    for (Operation *read : reads) {
      // A ref argument aliases the property (IEEE 1800-2023 13.5.2).
      // Only the caller still has the managed reference to watch. The
      // callee reports any containers it loads through the argument.
      if (isa<sim::SimManagedLoadOp, sim::SimArgumentRefFromManagedOp>(read)) {
        builder.setInsertionPoint(read);
        Value watched = read->getOperand(0);
        // Watch the live object's property rather than a Preponed sampled copy
        // so writes to the live property notify the wait (16.5.1, 21.2.3).
        if (auto field = watched.getDefiningOp<sim::SimClassFieldRefOp>())
          if (auto sampled =
                  field.getObject().getDefiningOp<sim::SimClassSampledOp>())
            watched = sim::SimClassFieldRefOp::create(
                builder, read->getLoc(), field.getType(), sampled.getSource(),
                field.getFieldAttr());
        report(read->getLoc(), watched, sim::ManagedWatchKind::Field);
      }
      // A container: any change to it may change what the callee reads, unless
      // the handle was loaded solely to write an element into it.
      builder.setInsertionPointAfter(read);
      for (Value result : read->getResults())
        if (isContainer(result.getType()) &&
            !isWriteOnlyContainerLoad(read, result))
          report(read->getLoc(), result, sim::ManagedWatchKind::ContainerSize);
    }
    // A mailbox's messages change when one is put or taken, and a
    // semaphore's keys when they are put or taken. The mailbox or semaphore
    // is the first operand.
    for (Operation *read : builtinReads) {
      builder.setInsertionPoint(read);
      report(read->getLoc(), read->getOperand(0),
             sim::ManagedWatchKind::ContainerSize);
    }
    // An event's triggered state changes when it is triggered.
    for (sim::SimEventTriggeredOp event : triggered) {
      builder.setInsertionPoint(event);
      report(event.getLoc(), event.getEvent(), sim::ManagedWatchKind::Event);
    }
    // A process's status changes as it runs, waits, is suspended or ends.
    for (sim::SimProcessStatusOp status : statuses) {
      builder.setInsertionPoint(status);
      report(status.getLoc(), status.getProcess(),
             sim::ManagedWatchKind::ProcessState);
    }
    for (Operation *query : coverageQueries) {
      builder.setInsertionPoint(query);
      Value design = arith::ConstantIntOp::create(builder, query->getLoc(),
                                                  /*value=*/0, /*width=*/64);
      report(query->getLoc(), design, sim::ManagedWatchKind::Coverage);
    }
    for (Operation *call : calls)
      retarget(call, symbols, design, pending);
    return success();
  }

  DenseMap<StringAttr, FlatSymbolRefAttr> copies;
  DenseMap<uint64_t, uint64_t> scopes;
  uint64_t nextCodeUnit = 1;
  const analysis::ClassDispatchAnalysis *dispatch = nullptr;
};

} // namespace

} // namespace talos
