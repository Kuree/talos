//===- SimulationDialect.cpp - Executable simulation dialect ------------===//

#include "SimulationVerifiers.h"
#include "talos/Analysis/OperationAttributes.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationContextCache.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Math/IR/Math.h"
#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/DataLayoutInterfaces.h"
#include "mlir/Interfaces/FunctionImplementation.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/InliningUtils.h"

#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/ADT/bit.h"

#include <algorithm>
#include <limits>
#include <mutex>
#include <optional>

using namespace mlir;

#include "talos/Dialect/Simulation/SimulationDialect.cpp.inc"
#include "talos/Dialect/Simulation/SimulationEnums.cpp.inc"

#define GET_ATTRDEF_CLASSES
#include "talos/Dialect/Simulation/SimulationAttrs.cpp.inc"

#define GET_TYPEDEF_CLASSES
#include "talos/Dialect/Simulation/SimulationTypes.cpp.inc"

// The op definitions are compiled by the SimulationOpDefs*.cpp shards.

namespace talos::sim {

bool isTypedSuspensionOp(Operation *operation) {
  return operation->hasTrait<OpTrait::TypedSuspension>();
}

bool isSuspensionOp(Operation *operation) {
  return isTypedSuspensionOp(operation) ||
         isa<SimTaskCallOp, SimClassVirtualTaskCallOp, SimProcessControlOp,
             SimControlBoundaryOp, schedule::NativeSuspendDelayOp,
             schedule::NativeSuspendChangeOp, schedule::NativeSuspendEdgeOp,
             schedule::NativeSuspendEdgeIffOp, schedule::NativeSuspendAnyOp,
             schedule::NativeSuspendClockSetOp, schedule::NativeSuspendEventOp,
             schedule::NativeSuspendEventOrderOp,
             schedule::NativeSuspendMailboxOp,
             schedule::NativeSuspendSemaphoreOp,
             schedule::NativeSuspendForeverOp, schedule::NativeSuspendAwaitOp,
             schedule::NativeSuspendJoinOp, schedule::NativeSuspendChildrenOp,
             schedule::NativeSuspendObserveOp, schedule::NativeProcessControlOp,
             schedule::NativeControlBoundaryOp, schedule::NativeTaskCallOp,
             schedule::NativeClassVirtualTaskCallOp>(operation);
}

bool returnsToScheduler(Operation *operation) {
  return isa<SimSuspendDelayOp, SimSuspendChangeOp, SimSuspendEdgeOp,
             SimSuspendEdgeIffOp, SimSuspendClockSetOp, SimSuspendEventOp,
             SimSuspendEventOrderOp, SimSuspendAnyOp, SimSuspendObserveOp,
             SimSuspendForeverOp>(operation);
}

bool isDeferredReportSpawn(SimSpawnOp spawn) {
  return llvm::any_of(spawn.getOperands(), [](Value operand) {
    return operand.getDefiningOp<SimDeferredEnqueueOp>() != nullptr;
  });
}

bool isPostponedDisplaySpawn(SimSpawnOp spawn) {
  return has<metadata::PostponedDisplay>(spawn);
}

bool isMonitorSpawn(SimSpawnOp spawn) {
  return llvm::any_of(spawn.getProcess().getUsers(), [&](Operation *user) {
    return isa<SimMonitorRegisterOp>(user) &&
           user->getBlock() == spawn->getBlock();
  });
}

bool isColdRuntimeCheckpoint(Operation *operation) {
  if (auto check = dyn_cast<SimStatusCheckOp>(operation)) {
    if (auto call = check.getStatus().getDefiningOp<SimDPICallOp>())
      if (schedule::has<schedule::Field::EvalInlineWordImport>(call))
        return false;
    // Registering an activation's managed root range fails only when the
    // heap is exhausted, which ends the simulation on every route; the
    // activation never continues at the runtime from there.
    if (check.getRootRangePush())
      return false;
  }
  if (auto spawn = dyn_cast<SimSpawnOp>(operation))
    return isDeferredReportSpawn(spawn) || isPostponedDisplaySpawn(spawn) ||
           isMonitorSpawn(spawn);
  // Format value snapshots (21.3.3) in the managed checkpoint. A net
  // can query drive strength (21.2.1.4), and containers need heap access.
  if (auto format = dyn_cast<SimStringOutputFormatOp>(operation))
    return llvm::all_of(format.getItems(), [](Value item) {
      return isa<BytesType, StringType, IntegerType, LogicType, Float64Type>(
          item.getType());
    });
  return isa<SimFinishOp, SimStopOp, SimFatalOp, SimProgramExitOp, SimErrorOp,
             SimStatusCheckOp, SimDisplayOp, SimStringScanFieldOp,
             SimSampledHistoryOp, SimClockedSampleReadOp, SimDeferredEnqueueOp,
             SimMonitorRegisterOp>(operation);
}

bool isInlineStringOperation(Operation *operation) {
  return isa<SimStringLiteralOp, SimStringFromPackedOp, SimStringScanSourceOp,
             SimStringConcatOp, SimStringRepeatOp, SimStringPutcOp,
             SimStringSubstrOp, SimStringCaseConvertOp,
             SimStringFormatIntegerOp, SimStringFormatRealOp,
             SimStringToPackedOp, SimStringToPackedExactOp, SimStringLengthOp,
             SimStringGetcOp, SimStringCompareOp>(operation);
}

bool isPrioritySignalResumeActor(SimFuncOp function) {
  if (!function->hasAttr("internal") ||
      !schedule::has<schedule::Field::DetachedControls>(function) ||
      function.getEntryKind() != EntryKind::Fork)
    return false;
  bool assertion = schedule::has<schedule::Field::ConcurrentCancel>(function) ||
                   schedule::has<schedule::Field::ConcurrentAbort>(function);
  if (has<metadata::PowerMonitor>(function))
    return !assertion && function.getHomeRegion() == EventRegion::Active;
  // Disable bookkeeping is asynchronous: an NBA pulse must cancel existing
  // attempts before a new Observed attempt starts (IEEE 1800-2023 16.12).
  // Reactive remains accepted for older explicit helper IR; generated cancel
  // actors use Active. Assertion action callbacks are a separate role.
  bool activeCancel =
      schedule::has<schedule::Field::ConcurrentCancel>(function) &&
      function.getHomeRegion() == EventRegion::Active;
  return assertion &&
         (activeCancel || function.getHomeRegion() == EventRegion::Reactive);
}

bool isStartupEntryKind(EntryKind kind) {
  switch (kind) {
  case EntryKind::Always:
  case EntryKind::AlwaysFF:
  case EntryKind::Continuous:
  case EntryKind::PortInput:
  case EntryKind::PortOutput:
  case EntryKind::PortInitialize:
    return true;
  default:
    return false;
  }
}

bool isUrgentStartupActor(EntryKind kind, EventRegion homeRegion) {
  // IEEE 1800-2023 4.4.2.1, 4.5: only the Active region set may run ahead of
  // the other queued work, because Reactive set work starts once the Active
  // set is quiescent. A Reactive home keeps its region's ordering, where it
  // already precedes the initial procedures spawned after it.
  if (homeRegion == EventRegion::Reactive)
    return false;
  return isStartupEntryKind(kind) ||
         (kind == EntryKind::Initial && homeRegion == EventRegion::Active);
}

bool isVPIVisibleEntryKind(EntryKind kind) {
  switch (kind) {
  case EntryKind::Initial:
  case EntryKind::Final:
  case EntryKind::Always:
  case EntryKind::AlwaysComb:
  case EntryKind::AlwaysFF:
  case EntryKind::AlwaysLatch:
  case EntryKind::Function:
  case EntryKind::Task:
    return true;
  default:
    return false;
  }
}

uint32_t getWaitEntryCount(Operation *operation) {
  return TypeSwitch<Operation *, uint32_t>(operation)
      .Case<SimSuspendChangeOp, SimSuspendEdgeOp, SimSuspendEventOp,
            SimSuspendMailboxOp, SimSuspendSemaphoreOp, SimSuspendAwaitOp>(
          [](auto) { return 1; })
      .Case<SimSuspendEdgeIffOp>([](auto) { return 2; })
      .Case<SimSuspendAnyOp>(
          [](auto op) { return static_cast<uint32_t>(op.getWatched().size()); })
      .Case<SimSuspendClockSetOp>([](auto op) {
        return static_cast<uint32_t>(op.getPrimaries().size() +
                                     op.getConditions().size());
      })
      .Case<SimSuspendEventOrderOp>(
          [](auto op) { return static_cast<uint32_t>(op.getEvents().size()); })
      .Case<SimSuspendJoinOp>([](auto op) {
        return static_cast<uint32_t>(op.getProcesses().size());
      })
      .Default([](Operation *) { return 0; });
}

namespace {

bool containsLateInlineMetadata(SimDesignOp design) {
  if (design.getComputeGraphAttr())
    return true;
  return design
      .walk([&](Operation *operation) {
        if (auto function = dyn_cast<SimFuncOp>(operation))
          if (function.getEffectSummaryAttr() || function.getFragmentAbiAttr())
            return WalkResult::interrupt();
        for (NamedAttribute named : analysis::collectAttributes(operation))
          if (isa<schedule::ContinuationSiteAttr, schedule::TimingSiteAttr,
                  schedule::NBASiteAttr, schedule::EventSiteAttr>(
                  named.getValue()))
            return WalkResult::interrupt();
        return WalkResult::advance();
      })
      .wasInterrupted();
}

bool hasUnknownInlineMetadata(Operation *operation) {
  for (NamedAttribute named : operation->getAttrs()) {
    StringRef name = named.getName().strref();
    if (!metadata::isCompilerMetadata(name))
      continue;
    if (metadata::isKnownOperation(name))
      continue;
    return true;
  }
  return false;
}

bool hasUnknownInlineBoundaryMetadata(ArrayAttr dictionaries) {
  if (!dictionaries)
    return false;
  for (Attribute attribute : dictionaries) {
    auto dictionary = dyn_cast<DictionaryAttr>(attribute);
    if (!dictionary)
      return true;
    for (NamedAttribute named : dictionary) {
      StringRef name = named.getName().strref();
      if (metadata::isCompilerMetadata(name) &&
          !metadata::isKnownBoundary(name))
        return true;
    }
  }
  return false;
}

template <typename Callback>
void forEachDirectCall(SimFuncOp function, Callback &&callback) {
  function.getBody().walk([&](Operation *operation) {
    if (isa<SimFuncOp>(operation))
      return WalkResult::skip();
    if (auto call = dyn_cast<SimCallOp>(operation))
      callback(call);
    return WalkResult::advance();
  });
}

bool reaches(SimFuncOp from, SimFuncOp target,
             const llvm::StringMap<SimFuncOp> &functions) {
  SmallVector<SimFuncOp> pending{from};
  llvm::SmallPtrSet<Operation *, 16> visited;
  while (!pending.empty()) {
    SimFuncOp current = pending.pop_back_val();
    if (!visited.insert(current.getOperation()).second)
      continue;
    if (current == target)
      return true;
    forEachDirectCall(current, [&](SimCallOp call) {
      auto found = functions.find(call.getCallee());
      if (found != functions.end())
        pending.push_back(found->second);
    });
  }
  return false;
}

bool isRecursive(SimFuncOp function, SimDesignOp design) {
  llvm::StringMap<SimFuncOp> functions;
  for (SimFuncOp candidate : design.getBody().front().getOps<SimFuncOp>())
    functions[candidate.getSymName()] = candidate;
  bool recursive = false;
  forEachDirectCall(function, [&](SimCallOp call) {
    auto found = functions.find(call.getCallee());
    if (found != functions.end() && reaches(found->second, function, functions))
      recursive = true;
  });
  return recursive;
}

} // namespace

bool hasLateInlineMetadata(SimDesignOp design) {
  return containsLateInlineMetadata(design);
}

std::optional<uint64_t> getCapturedDescriptor(SimFuncOp function,
                                              unsigned index) {
  auto id = function.getArgAttrOfType<IntegerAttr>(
      index, metadata::DescriptorId::getNameStr());
  return id ? std::optional<uint64_t>(id.getValue().getZExtValue())
            : std::nullopt;
}

std::optional<uint64_t> getNamedDescriptor(Value reference) {
  while (Operation *source = reference.getDefiningOp()) {
    if (auto storage = dyn_cast<SimContextStorageOp>(source))
      return storage.getId();
    if (!isPure(source) || source->getNumOperands() == 0 ||
        !isa<RefType>(source->getOperand(0).getType()))
      return std::nullopt;
    reference = source->getOperand(0);
  }
  auto argument = cast<BlockArgument>(reference);
  auto function = dyn_cast<SimFuncOp>(argument.getOwner()->getParentOp());
  if (!function || !argument.getOwner()->isEntryBlock())
    return std::nullopt;
  return getCapturedDescriptor(function, argument.getArgNumber());
}

/// The allocation, argument of a function or design variable that `reference`
/// refers to, as a whole or in part.
static Value getReferenceRoot(Value reference) {
  while (Operation *source = reference.getDefiningOp()) {
    if (isa<SimArgumentRefFromRefOp, SimArgumentRefRetypeOp,
            SimArgumentRefFromPathOp>(source)) {
      reference = source->getOperand(0);
      continue;
    }
    // An element belongs to the array that the owner reference names.
    Value owner =
        llvm::TypeSwitch<Operation *, Value>(source)
            .Case<SimReferencePathIndexOp, SimReferencePathAssocOp,
                  SimReferencePathStringCharacterOp,
                  SimReferencePathAggregateElementOp,
                  SimReferencePathAggregateSliceOp>(
                [](auto path) -> Value { return path.getOwnerReference(); })
            .Default([](Operation *) { return Value{}; });
    if (owner) {
      reference = owner;
      continue;
    }
    if (!isPure(source) || source->getNumOperands() == 0 ||
        !isa<RefType, ArgumentRefType>(source->getOperand(0).getType()))
      break;
    reference = source->getOperand(0);
  }
  return reference;
}

namespace {

/// A subroutine that a Postponed evaluation reaches.
struct PostponedCallee {
  explicit PostponedCallee(SimFuncOp function, Operation *call = nullptr)
      : privateArgs(function.getNumArguments(), call != nullptr), call(call),
        designCalls(function.getNumArguments()) {}

  /// The parameters that refer to storage of the evaluation at all calls.
  llvm::BitVector privateArgs;
  /// The call that led here first, null for the evaluation itself.
  Operation *call;
  /// For each parameter the calls that pass a reference to other storage.
  SmallVector<SmallVector<Operation *, 1>> designCalls;
};

/// What the evaluation of a function in the Postponed region changes in the
/// design (IEEE 1800-2023 4.4.2.9): each variable and net, and each object that
/// a variable of the design surely holds. The runtime checks the others, since
/// only it knows whether the evaluation made them.
class PostponedChanges {
public:
  explicit PostponedChanges(SimFuncOp root) : root(root) {}

  /// Reports each change. Fails if there is one.
  LogicalResult report() {
    findCallees();
    for (auto &[function, callee] : callees)
      cast<SimFuncOp>(function).getBody().walk([&](Operation *operation) {
        if (isa<SimFuncOp>(operation))
          return WalkResult::skip();
        check(operation);
        return WalkResult::advance();
      });
    return failure(changed);
  }

private:
  /// A variable of the design, and the operation of the evaluation itself that
  /// leads to its change.
  struct Target {
    Value reference;
    Operation *site;
  };

  SimClassDeclOp getClass(SymbolRefAttr name) {
    return SymbolTable::lookupNearestSymbolFrom<SimClassDeclOp>(root, name);
  }

  bool extends(SymbolRefAttr derived, SymbolRefAttr base) {
    llvm::SmallPtrSet<Attribute, 8> seen;
    while (derived && seen.insert(derived).second) {
      if (derived == base)
        return true;
      SimClassDeclOp declaration = getClass(derived);
      derived = declaration ? SymbolRefAttr(declaration.getBaseAttr())
                            : SymbolRefAttr{};
    }
    return false;
  }

  /// The arguments of `call` and the parameter that takes the first of them.
  /// Those of a method follow the context and the object.
  static std::pair<ValueRange, unsigned> getActuals(Operation *call) {
    return llvm::TypeSwitch<Operation *, std::pair<ValueRange, unsigned>>(call)
        .Case([](SimCallOp op) {
          return std::pair<ValueRange, unsigned>(op.getOperands(), 0);
        })
        .Case([](SimTaskCallOp op) {
          return std::pair<ValueRange, unsigned>(op.getArguments(), 0);
        })
        .Case<SimClassDirectCallOp, SimClassVirtualCallOp,
              SimClassVirtualTaskCallOp>([](auto op) {
          return std::pair<ValueRange, unsigned>(op.getArguments(), 2);
        });
  }

  /// Calls `visit` for each subroutine that `operation` can call. Returns false
  /// if it can call one that has no body here.
  bool forEachCallee(Operation *operation,
                     llvm::function_ref<void(SimFuncOp)> visit) {
    if (isa<SimCallOp, SimTaskCallOp, SimClassDirectCallOp>(operation)) {
      auto callee = SymbolTable::lookupNearestSymbolFrom<SimFuncOp>(
          operation, operation->getAttrOfType<FlatSymbolRefAttr>("callee"));
      if (!callee || callee.isExternal())
        return false;
      visit(callee);
      return true;
    }
    auto visitMethods = [&](auto call) {
      // A provably null receiver always fails before invoking any method body
      // (IEEE 1800-2023 8.4).
      if (call.getReceiver().template getDefiningOp<SimClassNullOp>())
        return true;
      // The methods a virtual call may select have its signature.
      if (!families) {
        families.emplace();
        if (auto design = root->getParentOfType<SimDesignOp>())
          for (auto method :
               design.getBody().front().getOps<SimClassMethodDeclOp>())
            if (method.getSignatureId() && method.getImplementationAttr())
              (*families)[*method.getSignatureId()].push_back(method);
      }
      // Unrelated classes may share a signature. An object that a class handle
      // holds runs a method of that class, a base or an extension. One that an
      // interface class handle holds may inherit its method from a class that
      // does not implement the interface.
      SymbolRefAttr handle = call.getReceiver().getType().getClassName();
      SimClassDeclOp handleClass = getClass(handle);
      bool known = true;
      for (SimClassMethodDeclOp method :
           families->lookup(call.getSignatureId())) {
        if (handleClass && !handleClass.getIsInterface() &&
            !extends(handle, method.getOwnerAttr()) &&
            !extends(method.getOwnerAttr(), handle))
          continue;
        auto callee = SymbolTable::lookupNearestSymbolFrom<SimFuncOp>(
            method, method.getImplementationAttr());
        if (callee && !callee.isExternal())
          visit(callee);
        else
          known = false;
      }
      return known;
    };
    return llvm::TypeSwitch<Operation *, bool>(operation)
        .Case<SimClassVirtualCallOp, SimClassVirtualTaskCallOp>(visitMethods)
        .Default([](Operation *) { return true; });
  }

  /// Whether `reference` refers to storage of the evaluation at every call.
  bool isPrivate(Value reference) {
    Value storage = getReferenceRoot(reference);
    if (Operation *source = storage.getDefiningOp())
      return isa<SimRefAllocOp>(source);
    auto argument = cast<BlockArgument>(storage);
    auto callee = callees.find(argument.getOwner()->getParentOp());
    return argument.getOwner()->isEntryBlock() && callee != callees.end() &&
           callee->second.privateArgs.test(argument.getArgNumber());
  }

  /// Calls `visit` for each parameter of a callee of `call` that gets a
  /// reference to storage outside the evaluation.
  void
  forEachDesignArgument(Operation *call,
                        llvm::function_ref<void(SimFuncOp, unsigned)> visit) {
    forEachCallee(call, [&](SimFuncOp callee) {
      auto [actuals, first] = getActuals(call);
      for (auto [index, actual] : llvm::enumerate(actuals))
        if (isa<RefType, ArgumentRefType>(actual.getType()) &&
            first + index < callee.getNumArguments() && !isPrivate(actual))
          visit(callee, first + index);
    });
  }

  /// Finds what the evaluation can call, and which parameters refer only to its
  /// own storage.
  void findCallees() {
    callees.try_emplace(root.getOperation(), PostponedCallee(root));
    SmallVector<Operation *> calls;
    auto addCalls = [&](SimFuncOp function) {
      function.getBody().walk([&](Operation *operation) {
        if (isa<SimFuncOp>(operation))
          return WalkResult::skip();
        if (isa<SimCallOp, SimTaskCallOp, SimClassDirectCallOp,
                SimClassVirtualCallOp, SimClassVirtualTaskCallOp>(operation))
          calls.push_back(operation);
        return WalkResult::advance();
      });
    };
    addCalls(root);
    for (size_t index = 0; index != calls.size(); ++index)
      forEachCallee(calls[index], [&](SimFuncOp callee) {
        if (callees
                .try_emplace(callee.getOperation(),
                             PostponedCallee(callee, calls[index]))
                .second)
          addCalls(callee);
      });
    for (bool again = true; again;) {
      again = false;
      for (Operation *call : calls)
        forEachDesignArgument(call, [&](SimFuncOp callee, unsigned index) {
          llvm::BitVector &privateArgs =
              callees.find(callee.getOperation())->second.privateArgs;
          again |= privateArgs.test(index);
          privateArgs.reset(index);
        });
    }
    for (Operation *call : calls)
      forEachDesignArgument(call, [&](SimFuncOp callee, unsigned index) {
        callees.find(callee.getOperation())
            ->second.designCalls[index]
            .push_back(call);
      });
  }

  /// The operation of the evaluation itself that leads to `operation`.
  Operation *getSite(Operation *operation) {
    while (Operation *call =
               callees
                   .find(operation->getParentOfType<SimFuncOp>().getOperation())
                   ->second.call)
      operation = call;
    return operation;
  }

  /// Adds the variables of the design that `reference`, which `user` uses, can
  /// refer to.
  void addTargets(Value reference, Operation *user,
                  SmallVectorImpl<Target> &targets,
                  llvm::SmallPtrSetImpl<Operation *> &seen) {
    if (isPrivate(reference))
      return;
    if (auto argument = dyn_cast<BlockArgument>(getReferenceRoot(reference));
        argument && argument.getOwner()->isEntryBlock()) {
      ArrayRef<Operation *> calls =
          callees.find(argument.getOwner()->getParentOp())
              ->second.designCalls[argument.getArgNumber()];
      for (Operation *call : calls)
        if (seen.insert(call).second) {
          auto [actuals, first] = getActuals(call);
          addTargets(actuals[argument.getArgNumber() - first], call, targets,
                     seen);
        }
      if (!calls.empty())
        return;
    }
    targets.push_back({reference, getSite(user)});
  }

  SmallVector<Target> getTargets(Value reference, Operation *user) {
    SmallVector<Target> targets;
    llvm::SmallPtrSet<Operation *, 8> seen;
    addTargets(reference, user, targets, seen);
    return targets;
  }

  /// The source name of the variable that `reference` refers to, or of the one
  /// that holds the element or the object's property. Empty if it has none.
  static std::string getName(Value reference) {
    auto nameOf = [](auto declaration) -> std::string {
      std::optional<StringRef> name = declaration.getHierarchicalName();
      if (!name)
        name = declaration.getDebugName();
      return name ? name->str() : std::string();
    };
    auto design = reference.getParentRegion()->getParentOfType<SimDesignOp>();
    std::optional<uint64_t> id = isa<RefType>(reference.getType())
                                     ? getNamedDescriptor(reference)
                                     : std::nullopt;
    if (id && design)
      for (auto storage : design.getOps<SimStorageDeclOp>())
        if (storage.getId() == *id)
          return nameOf(storage);
    Operation *source = reference.getDefiningOp();
    if (!source)
      return {};
    if (auto field = dyn_cast<SimClassFieldRefOp>(source)) {
      auto declaration =
          SymbolTable::lookupNearestSymbolFrom<SimClassFieldDeclOp>(
              field, field.getFieldAttr());
      std::optional<StringRef> name =
          declaration ? declaration.getDebugName() : std::nullopt;
      return name ? name->str() : std::string();
    }
    if (auto driver = dyn_cast<SimContextDriverOp>(source); driver && design)
      for (auto declaration : design.getOps<SimDriverDeclOp>())
        if (declaration.getId() == driver.getId())
          return nameOf(declaration);
    for (Value operand : source->getOperands())
      if (isReference(operand.getType()))
        return getName(operand);
    return {};
  }

  static bool isReference(Type type) {
    return isa<RefType, ManagedRefType, ArgumentRefType, ReferencePathType,
               DriverType>(type);
  }

  /// Reports at the operation of the evaluation itself. The note tells where
  /// the change is.
  void refuse(Operation *operation, Operation *site, const Twine &effect) {
    changed = true;
    // An inlined call stands at the call site.
    Location outer = site->getLoc(), inner = operation->getLoc();
    while (auto call = dyn_cast<CallSiteLoc>(outer))
      outer = call.getCaller();
    while (auto call = dyn_cast<CallSiteLoc>(inner))
      inner = call.getCallee();
    // One write in the source can take several operations.
    auto text = StringAttr::get(operation->getContext(), effect);
    if (!reported.insert({LocationAttr(outer), LocationAttr(inner), text})
             .second)
      return;
    InFlightDiagnostic error = emitError(outer)
                               << "this " << text.getValue()
                               << ", which is not allowed in the Postponed "
                                  "region";
    if (outer != inner)
      error.attachNote(inner) << "it happens here";
  }

  void refuse(Operation *operation, const Twine &effect) {
    refuse(operation, getSite(operation), effect);
  }

  /// Reports that `operation` changes what `reference` refers to, once for each
  /// variable.
  void refuseWrite(Operation *operation, Value reference, StringRef part = "") {
    llvm::StringSet<> names;
    for (Target target : getTargets(reference, operation)) {
      std::string name = getName(target.reference);
      if (!names.insert(name).second)
        continue;
      // The generator of an object is a hidden property (18.14).
      if (StringRef(name).starts_with("__talos_rng"))
        refuse(operation, target.site,
               "changes the state of a random number generator");
      else if (!name.empty())
        refuse(operation, target.site, "changes " + part + "'" + name + "'");
      else
        refuse(operation, target.site,
               isa<ManagedRefType>(target.reference.getType())
                   ? "changes a property of an object"
                   : "changes a variable or net");
    }
  }

  /// A reference to the variable or property that holds `array`, or null if it
  /// is one of the evaluation. A variable holds its own copy of an array, and
  /// a caller passes a copy.
  Value getArrayHolder(Value array) {
    SmallVector<Value> pending{array};
    llvm::SmallPtrSet<Value, 8> seen;
    while (!pending.empty()) {
      Value value = pending.pop_back_val();
      if (!seen.insert(value).second)
        continue;
      if (auto argument = dyn_cast<BlockArgument>(value)) {
        if (argument.getOwner()->isEntryBlock())
          continue;
        for (Block *block : argument.getOwner()->getPredecessors())
          if (auto branch = dyn_cast<BranchOpInterface>(block->getTerminator()))
            for (auto [index, successor] :
                 llvm::enumerate(block->getSuccessors()))
              if (successor == argument.getOwner())
                if (Value incoming = branch.getSuccessorOperands(
                        index)[argument.getArgNumber()])
                  pending.push_back(incoming);
        continue;
      }
      Operation *source = value.getDefiningOp();
      if (isa<SimRefLoadOp, SimArgumentRefLoadOp>(source)) {
        if (!isPrivate(source->getOperand(0)))
          return source->getOperand(0);
      } else if (isa<SimManagedLoadOp, SimManagedElementLoadOp>(source)) {
        return source->getOperand(0);
      } else if (isSelection(source)) {
        pending.push_back(source->getOperand(0));
      } else if (auto select = dyn_cast<arith::SelectOp>(source)) {
        pending.push_back(select.getTrueValue());
        pending.push_back(select.getFalseValue());
      }
    }
    return {};
  }

  /// Whether `source` reads an element or member of its first operand.
  static bool isSelection(Operation *source) {
    return isa<SimContainerReadOp, SimAssocReadOp, SimAssocTryReadOp,
               SimAggregateExtractOp, SimArrayDynExtractOp, SimUnionExtractOp>(
        source);
  }

  /// A reference to the variable of the design that the handle `object` comes
  /// from directly, or null.
  Value getHandleHolder(Value object) {
    while (Operation *source = object.getDefiningOp()) {
      if (isa<SimRefLoadOp, SimArgumentRefLoadOp>(source))
        return isPrivate(source->getOperand(0)) ? Value{}
                                                : source->getOperand(0);
      if (!isSelection(source) &&
          !isa<SimClassCastOp, SimCovergroupCastOp>(source))
        break;
      object = source->getOperand(0);
    }
    return {};
  }

  /// Reports a change of the object behind `object` if a variable of the design
  /// surely holds it.
  void checkObject(Operation *operation, Value object, StringRef part = "") {
    if (Value holder = getHandleHolder(object))
      refuseWrite(operation, holder, part);
  }

  /// Reports a change of the process behind `process` if it is surely one.
  void checkProcess(Operation *operation, Value process, StringRef effect) {
    if (process.getDefiningOp<SimProcessCurrentOp>())
      return refuse(operation, effect);
    checkObject(operation, process, "the process in ");
  }

  void checkArray(Operation *operation, Value array) {
    if (Value holder = getArrayHolder(array))
      refuseWrite(operation, holder);
  }

  void check(Operation *operation) {
    // The empty array that a reference to an element needs changes no value,
    // and the runtime refuses to make a missing entry of an array of the design
    // (7.8.7). What writes through the reference is an error of its own.
    if (has<metadata::MakesReferencedElement>(operation))
      return;
    // A final deferred assertion may call a task (IEEE 1800-2023 16.4).
    // Its callees must finish without suspending (4.4.2.9). The root
    // itself may be a monitor waiting for the next change (21.2.3).
    if (isa<SimSuspendDelayOp>(operation) ||
        (operation->getParentOfType<SimFuncOp>() != root &&
         isTypedSuspensionOp(operation)))
      return refuse(operation, "waits");
    if (!forEachCallee(operation, [](SimFuncOp) {}))
      return refuse(
          operation,
          isa<SimClassVirtualCallOp, SimClassVirtualTaskCallOp>(operation)
              ? "calls a method that may change variables"
              : "calls a subroutine that may change variables");
    llvm::TypeSwitch<Operation *>(operation)
        .Case([&](SimRefStoreOp store) {
          // A monitor keeps the values of its last line in private storage
          // (4.4.2.9, 21.2.3).
          if (operation->getParentOfType<SimFuncOp>() == root &&
              has<metadata::PersistentMonitor>(root) &&
              isLocalAllocation(store.getReference()))
            return;
          refuseWrite(operation, store.getReference());
        })
        .Case([&](SimRefCopyOp copy) {
          refuseWrite(operation, copy.getDestination());
        })
        .Case([&](SimArgumentRefStoreOp store) {
          refuseWrite(operation, store.getReference());
        })
        .Case<SimManagedStoreOp, SimManagedElementStoreOp,
              SimManagedBitsDynStoreOp, SimManagedNBAEnqueueOp,
              SimManagedNBAEnqueueMaskedOp, SimReferencePathNBAEnqueueOp,
              SimContainerNotifyOwnerOp, SimContinuousUpdateOp,
              SimDriverDriveOp, SimDriverDriveInertialOp,
              SimRefStoreProceduralPathOp, SimProceduralPathRegisterOp,
              SimDriverDriveInertialStrengthPairOp,
              SimDriverDriveDelayedNetOp, SimDriverDriveChangedOp,
              SimMosDriveDelayedOp, SimNBAEnqueueOp, SimNetWriteOp,
              SimOverrideOp, SimDynamicOverrideOp, SimReleaseOverrideOp>(
            [&](Operation *) { checkScheduled(operation); })
        .Case(
            [&](SimEventTriggerOp) { refuse(operation, "triggers an event"); })
        .Case([&](SimSpawnOp) { refuse(operation, "starts a process"); })
        .Case([&](SimRandomSetStateOp) {
          refuse(operation, "changes the state of a random number generator");
        })
        // An evaluation starts no process, so each belongs to the design.
        .Case([&](SimProcessControlOp control) {
          checkProcess(control, control.getProcess(), "controls a process");
        })
        .Case([&](SimProcessSetRandomStateOp set) {
          checkProcess(set, set.getProcess(),
                       "changes the state of a random number generator");
        })
        // Methods change arrays, mailboxes and semaphores in place.
        .Case<SimContainerSwapOp, SimContainerDeleteOp, SimContainerWriteOp,
              SimContainerImportFixedOp, SimQueuePopOp, SimQueuePushBackOp>(
            [&](auto op) { checkArray(operation, op.getContainer()); })
        .Case<SimQueueDeleteOp, SimQueueInsertOp>(
            [&](auto op) { checkArray(operation, op.getQueue()); })
        .Case<SimAssocWriteOp, SimAssocDeleteOp, SimAssocSetDefaultOp>(
            [&](auto op) { checkArray(operation, op.getArray()); })
        .Case<SimMailboxTryPutOp, SimMailboxTryGetOp>(
            [&](auto op) { checkObject(operation, op.getMailbox()); })
        .Case<SimSemaphorePutOp, SimSemaphoreTryGetOp>(
            [&](auto op) { checkObject(operation, op.getSemaphore()); })
        .Case([&](SimWeakClearOp op) { checkObject(operation, op.getWeak()); })
        .Case<SimCovergroupSetNameOp, SimCovergroupSetIntegerOptionOp,
              SimCovergroupSetStringOptionOp>([&](auto op) {
          checkObject(operation, op.getHandle(), "an option of ");
        })
        .Case([&](SimDPICallOp call) {
          if (!call.getIsPure())
            refuse(operation, "calls '" + call.getCIdentifier() +
                                  "', an import that is not pure");
        })
        .Default([](Operation *) {});
  }

  /// Reports a write that no local variable can have.
  void checkScheduled(Operation *operation) {
    for (Value operand : llvm::reverse(operation->getOperands()))
      if (isReference(operand.getType()) && !isPrivate(operand))
        return refuseWrite(operation, operand);
    refuse(operation, "changes a variable or net");
  }

  SimFuncOp root;
  llvm::MapVector<Operation *, PostponedCallee> callees;
  std::optional<llvm::DenseMap<uint64_t, SmallVector<SimClassMethodDeclOp>>>
      families;
  /// The places and the text of each error.
  llvm::DenseSet<std::tuple<Attribute, Attribute, Attribute>> reported;
  bool changed = false;
};

} // namespace

LogicalResult verifyPostponedChanges(SimDesignOp design) {
  if (has<metadata::PostponedChecked>(design))
    return success();
  bool changed = false;
  for (auto function : design.getOps<SimFuncOp>())
    if (function.getHomeRegion() == EventRegion::Postponed ||
        has<metadata::CovergroupStrobeSampleEvaluator>(function))
      changed |= failed(PostponedChanges(function).report());
  return failure(changed);
}

InlineLegality getInlineCalleeLegality(SimFuncOp callee, bool calleeIsRecursive,
                                       bool designHasLateMetadata) {
  if (designHasLateMetadata)
    return InlineLegality::LateMetadata;
  if (calleeIsRecursive)
    return InlineLegality::Recursive;
  if (sim::has<sim::metadata::VpiFrameInstrumentation>(callee))
    return InlineLegality::VPIFrameActivation;
  if (hasUnknownInlineMetadata(callee))
    return InlineLegality::UnknownMetadata;

  InlineLegality legality = InlineLegality::Legal;
  callee.getBody().walk([&](Operation *operation) {
    if (isa<SimFuncOp>(operation))
      return WalkResult::skip();
    if (legality != InlineLegality::Legal)
      return WalkResult::interrupt();
    if (isa<SimVPIFrameEnterPreparedOp, SimVPIFrameEnterOp>(operation))
      legality = InlineLegality::VPIFrameActivation;
    else if (auto display = dyn_cast<SimDisplayOp>(operation);
             display && !display.getScopeAttr())
      legality = InlineLegality::UnfrozenDisplayScope;
    else if (auto format = dyn_cast<SimStringOutputFormatOp>(operation);
             format && !format.getScopeAttr())
      legality = InlineLegality::UnfrozenDisplayScope;
    else if (hasUnknownInlineMetadata(operation))
      legality = InlineLegality::UnknownMetadata;
    return legality == InlineLegality::Legal ? WalkResult::advance()
                                             : WalkResult::interrupt();
  });
  return legality;
}

InlineLegality getInlineLegality(SimCallOp call, SimFuncOp callee,
                                 InlineLegality calleeLegality) {
  SimFuncOp caller = call ? call->getParentOfType<SimFuncOp>() : SimFuncOp{};
  auto design = caller ? caller->getParentOfType<SimDesignOp>() : SimDesignOp{};
  // Function entries are zero-time, but process.control is an intentional
  // control-flow terminator that may be inlined into the calling process CFG.
  // Legality therefore focuses on recursion and frozen metadata rather than a
  // second operation-family allowlist.
  if (!caller || !callee || !design || callee.isExternal() ||
      callee->getParentOfType<SimDesignOp>() != design ||
      callee.getEntryKind() != EntryKind::Function)
    return InlineLegality::NotDefinedFunction;
  if (calleeLegality != InlineLegality::Legal)
    return calleeLegality;
  // An observer entry, which the runtime evaluates for a wait expression, may
  // not hold process control (SimProcessControlOp::verify). The control stays
  // in the called function, whose callable lowering asks the runtime (IEEE
  // 1800-2023 9.7).
  if (caller.getEntryKind() == EntryKind::Observer &&
      callee.getBody()
          .walk([](Operation *operation) {
            if (isa<SimFuncOp>(operation))
              return WalkResult::skip();
            return isa<SimProcessControlOp>(operation) ? WalkResult::interrupt()
                                                       : WalkResult::advance();
          })
          .wasInterrupted())
    return InlineLegality::ObserverProcessControl;
  if (hasUnknownInlineMetadata(call) ||
      hasUnknownInlineBoundaryMetadata(call.getArgAttrsAttr()) ||
      hasUnknownInlineBoundaryMetadata(call.getResAttrsAttr()) ||
      hasUnknownInlineBoundaryMetadata(callee.getArgAttrsAttr()) ||
      hasUnknownInlineBoundaryMetadata(callee.getResAttrsAttr()))
    return InlineLegality::UnknownBoundaryMetadata;
  return InlineLegality::Legal;
}

InlineLegality getInlineLegality(SimCallOp call, SimFuncOp callee,
                                 bool calleeIsRecursive) {
  auto design = callee ? callee->getParentOfType<SimDesignOp>() : SimDesignOp{};
  InlineLegality calleeLegality =
      callee && design
          ? getInlineCalleeLegality(callee, calleeIsRecursive,
                                    containsLateInlineMetadata(design))
          : InlineLegality::NotDefinedFunction;
  return getInlineLegality(call, callee, calleeLegality);
}

InlineLegality getInlineLegality(SimCallOp call, SimFuncOp callee) {
  auto design = callee ? callee->getParentOfType<SimDesignOp>() : SimDesignOp{};
  return getInlineLegality(call, callee, design && isRecursive(callee, design));
}

StringRef getInlineLegalityReason(InlineLegality legality) {
  switch (legality) {
  case InlineLegality::Legal:
    return {};
  case InlineLegality::NotDefinedFunction:
    return "callee is not a defined zero-time function";
  case InlineLegality::LateMetadata:
    return "compute-graph or compiled-site metadata already exists";
  case InlineLegality::Recursive:
    return "call is in a recursive SCC";
  case InlineLegality::UnknownMetadata:
    return "callee contains unknown simulation metadata";
  case InlineLegality::UnfrozenDisplayScope:
    return "display has no frozen lexical scope";
  case InlineLegality::UnknownBoundaryMetadata:
    return "call boundary contains unknown simulation metadata";
  case InlineLegality::VPIFrameActivation:
    return "callee owns an observable procedural activation";
  case InlineLegality::ObserverProcessControl:
    return "an observer entry cannot hold the callee's process control";
  }
  llvm_unreachable("unknown simulation inline legality");
}

static LogicalResult normalizeClassDirectCallImpl(SimClassDirectCallOp call,
                                                  SimFuncOp callee) {
  SimFuncOp caller = call->getParentOfType<SimFuncOp>();
  if (!caller || caller.getBody().empty() ||
      caller.getBody().front().getNumArguments() == 0 ||
      !isa<ContextType>(caller.getBody().front().getArgument(0).getType()))
    return call.emitError(
        "direct class call has no dominating simulation context");
  if (!callee || callee.getEntryKind() != EntryKind::Function)
    return call.emitError(
        "direct class call does not reference a zero-time function");

  SmallVector<Value> operands{caller.getBody().front().getArgument(0),
                              call.getReceiver()};
  llvm::append_range(operands, call.getArguments());
  IRRewriter rewriter(call.getContext());
  rewriter.setInsertionPoint(call);
  auto replacement = SimCallOp::create(
      rewriter, call.getLoc(), call.getResultTypes(), call.getCalleeAttr(),
      operands, ArrayAttr{}, ArrayAttr{});
  rewriter.replaceOp(call, replacement.getResults());
  return success();
}

LogicalResult normalizeClassDirectCall(SimClassDirectCallOp call) {
  return normalizeClassDirectCallImpl(
      call, SymbolTable::lookupNearestSymbolFrom<SimFuncOp>(
                call, call.getCalleeAttr()));
}

LogicalResult normalizeClassDirectCalls(Operation *root, uint64_t *count) {
  SmallVector<SimClassDirectCallOp> calls;
  DenseMap<Operation *, llvm::StringMap<SimFuncOp>> functionsByDesign;
  root->walk([&](Operation *operation) {
    if (auto call = dyn_cast<SimClassDirectCallOp>(operation))
      calls.push_back(call);
    else if (auto function = dyn_cast<SimFuncOp>(operation)) {
      auto design = function->getParentOfType<SimDesignOp>();
      if (design)
        functionsByDesign[design.getOperation()][function.getSymName()] =
            function;
    }
  });
  for (SimClassDirectCallOp call : calls) {
    SimFuncOp callee;
    auto design = call->getParentOfType<SimDesignOp>();
    auto functions = design ? functionsByDesign.find(design.getOperation())
                            : functionsByDesign.end();
    if (functions != functionsByDesign.end()) {
      auto found = functions->second.find(call.getCallee());
      if (found != functions->second.end())
        callee = found->second;
    }
    if (failed(normalizeClassDirectCallImpl(call, callee)))
      return failure();
    if (count)
      ++*count;
  }
  return success();
}

bool expandManagedSelects(Operation *root) {
  SmallVector<arith::SelectOp> selects;
  root->walk([&](arith::SelectOp select) {
    if (isManagedHandleType(select.getType()))
      selects.push_back(select);
  });
  IRRewriter rewriter(root->getContext());
  for (arith::SelectOp select : selects) {
    Block *head = select->getBlock();
    Block *continuation = rewriter.splitBlock(head, select->getIterator());
    BlockArgument merged =
        continuation->addArgument(select.getType(), select.getLoc());
    rewriter.setInsertionPointToEnd(head);
    cf::CondBranchOp::create(rewriter, select.getLoc(), select.getCondition(),
                             continuation, ValueRange{select.getTrueValue()},
                             continuation, ValueRange{select.getFalseValue()});
    rewriter.replaceOp(select, merged);
  }
  return !selects.empty();
}

/// Enforce unconditional simulation legality for every MLIR inlining client
/// and supply CFG/SSA rewriting mechanics. The Talos pass separately owns
/// profitability, budgets, diagnostics, and statistics.
struct TalosSimulationInlinerInterface final : public DialectInlinerInterface {
  using DialectInlinerInterface::DialectInlinerInterface;

  bool isLegalToInline(Operation *call, Operation *callable, bool) const final {
    auto callOp = dyn_cast<SimCallOp>(call);
    auto function = dyn_cast<SimFuncOp>(callable);
    if (!callOp || !function)
      return false;
    if (auto cached = sim::get<sim::metadata::InlineLegalityCache>(function))
      return getInlineLegality(callOp, function,
                               static_cast<InlineLegality>(cached.getInt())) ==
             InlineLegality::Legal;
    // The generic inliner owns recursive-SCC convergence. Recursive expansion
    // is a policy rejection, not a semantic illegality of cloning one call.
    return getInlineLegality(callOp, function,
                             /*calleeIsRecursive=*/false) ==
           InlineLegality::Legal;
  }

  bool isLegalToInline(Region *dest, Region *src, bool,
                       IRMapping &) const final {
    return isa<SimFuncOp>(dest->getParentOp()) &&
           isa<SimFuncOp>(src->getParentOp());
  }

  bool isLegalToInline(Operation *, Region *dest, bool,
                       IRMapping &) const final {
    return isa<SimFuncOp>(dest->getParentOp());
  }

  void handleTerminator(Operation *op, Block *newDest) const final {
    auto returnOp = dyn_cast<SimReturnOp>(op);
    if (!returnOp)
      return;
    OpBuilder builder(op);
    cf::BranchOp::create(builder, op->getLoc(), newDest,
                         returnOp.getOperands());
    op->erase();
  }

  void handleTerminator(Operation *op, ValueRange valuesToReplace) const final {
    auto returnOp = cast<SimReturnOp>(op);
    assert(returnOp.getNumOperands() == valuesToReplace.size());
    for (auto [replacement, value] :
         llvm::zip_equal(valuesToReplace, returnOp.getOperands()))
      replacement.replaceAllUsesWith(value);
  }

  void processInlinedCallBlocks(
      Operation *call,
      iterator_range<Region::iterator> inlinedBlocks) const final {
    auto sourceOwner =
        ::talos::schedule::get<schedule::metadata::evalSourceOwner>(call);
    if (!sourceOwner)
      return;
    for (Block &block : inlinedBlocks)
      block.walk([&](Operation *operation) {
        // A nested fused call may already carry the more precise identity of
        // the logical process from which it was cloned. Preserve that fact;
        // otherwise inherit the caller's identity through arbitrary helper
        // depth before the call operation is erased by the inliner.
        if (::talos::schedule::has<schedule::metadata::evalSourceOwner>(
                operation))
          return;
        Attribute inheritedOwner = sourceOwner;
        for (Operation *parent = operation->getParentOp(); parent;
             parent = parent->getParentOp())
          if (auto parentOwner =
                  ::talos::schedule::get<schedule::metadata::evalSourceOwner>(
                      parent)) {
            inheritedOwner = parentOwner;
            break;
          }
        ::talos::schedule::set<schedule::metadata::evalSourceOwner>(
            operation, cast<schedule::SourceOwnerAttr>(inheritedOwner));
      });
  }
};

/// Payload checks of the declared simulation attributes.
static const llvm::StringMap<discardable::PayloadCheck> &declarations() {
  return discardable::declarations<
      metadata::AssocReadSite, metadata::IntegerRange, metadata::ResultRanges,
      metadata::ResultExprs, metadata::KnownLogicResult, metadata::GCPolled,
      metadata::SnapshotPublications, metadata::TransitionObservable,
      metadata::InlineLegalityCache, metadata::PulseRejectPercent,
      metadata::PulseErrorPercent, metadata::PulseOnDetect,
      metadata::PulseShowCancelled, metadata::NoNegativeTimingChecks,
      metadata::ConstraintMode, metadata::ConstraintModeBlock,
      metadata::ConstraintModeField, metadata::ConstraintModeStaticStorage,
      metadata::ConstraintModeStaticStorages,
      metadata::ObjectRandomDispatchClasses, metadata::RandMode,
      metadata::RandModeAncestorMask, metadata::RandModeArrayField,
      metadata::RandModeArrayStorage, metadata::RandModeArrayType,
      metadata::RandModeFamilyMask, metadata::RandModeProperty,
      metadata::RandModeSelectionMask, metadata::RandModeStaticDispatch,
      metadata::RandModeStaticStorage, metadata::RandModeStructDepth,
      metadata::RandModeStructElementFields, metadata::RandomArithmeticLogical,
      metadata::RandomArithmeticNode, metadata::RandomArithmeticOperand,
      metadata::RandomArithmeticPlane, metadata::RandomObjectIndex,
      metadata::RandomObjectIndexBit, metadata::RandomObjectRead,
      metadata::RandomExcludedContainers, metadata::RandomSequenceMatch,
      metadata::RandomArrayElementWidth, metadata::RandomArrayModeField,
      metadata::RandomConstraintBlock, metadata::RandomConstraintCount,
      metadata::RandomContainerProperties, metadata::RandomCycleKeyField,
      metadata::RandomElementPlanContainer,
      metadata::RandomElementPlanDimensions, metadata::RandomClassElementPlan,
      metadata::RandomElementPlanSize, metadata::RandomCyclePositionField,
      metadata::RandomEvaluationError, metadata::RandomEvaluationInputs,
      metadata::RandomFixedConstraintModes,
      metadata::RandomFunctionCaseCondition,
      metadata::RandomFunctionConditional, metadata::RandomFunctionExpression,
      metadata::RandomFunctionOrder, metadata::RandomFunctionState,
      metadata::RandomNativeFunction, metadata::RandomGuardInputs,
      metadata::RandomIncrementField, metadata::RandomModeField,
      metadata::RandomModeIndex, metadata::RandomNestedConstraintModes,
      metadata::RandomNestedHooks, metadata::RandomNestedStateConcreteType,
      metadata::RandomNestedStateElement, metadata::RandomNestedStateField,
      metadata::RandomNestedStatePath, metadata::RandomNestedStateStorageType,
      metadata::RandomObjectEdge, metadata::RandomPostHook,
      metadata::RandomPreHook, metadata::RandomPriorityArguments,
      metadata::RandomPriorityCondition, metadata::RandomPriorityContexts,
      metadata::RandomPriorityPaths, metadata::RandomPriorityInputs,
      metadata::RandomProperties, metadata::RandomRealFinite,
      metadata::RandomReceiverIndex, metadata::RandomRecursiveAliasGuards,
      metadata::RandomStateField, metadata::RandomStructMembers,
      metadata::RandomTotalWidth, metadata::RandomVariable,
      metadata::RandomVariableBitOffset, metadata::RandomVariableKind,
      metadata::RandomVariableSigned, metadata::Randomize,
      metadata::RandomizeCheckerOnly, metadata::RandomizeConstraintTemplate,
      metadata::RandomizeDispatch, metadata::RandomizeExplicitProperties,
      metadata::RandomizeHelper, metadata::RandomizeHelperCaptures,
      metadata::RandomizeHelperReadCaptures, metadata::RandomizeHelperReceiver,
      metadata::RandomizeNestedDispatch, metadata::RandomizeNestedDispatchField,
      metadata::RandomizeNestedDispatchPath,
      metadata::RandomizeNestedDispatchSelectionPath,
      metadata::RandomizeNestedDispatchStorageType,
      metadata::RandomizeNestedPlans, metadata::RandomizePlanClass,
      metadata::RandomizeScope, metadata::StaticConstraintStorage,
      metadata::StaticRandomArrayModeStorage, metadata::StaticRandomModeStorage,
      metadata::AssertionActionControlled, metadata::AssertionVacuityControlled,
      metadata::AssertionControlAction,
      metadata::AssertionControlActionArgument,
      metadata::AssertionControlAssertionTypes,
      metadata::AssertionControlAssertionTypesArgument,
      metadata::AssertionControlDepths,
      metadata::AssertionControlDirectiveTypes,
      metadata::AssertionControlDirectiveTypesArgument,
      metadata::AssertionControlIds, metadata::AssertionControlLevelsArgument,
      metadata::AssertionControlTargetId, metadata::AssertionControlled,
      metadata::AssertionCoverageReport, metadata::AssertionKillControlled,
      metadata::AssertionLocalTypes, metadata::AssertionPath,
      metadata::AssertionTargetId, metadata::AsynchronousPropertyAbort,
      metadata::BooleanMinimizations, metadata::BoundedAntecedentHorizon,
      metadata::BranchingAntecedentAlternatives,
      metadata::BranchingAntecedentBackedge,
      metadata::BranchingAntecedentChannel,
      metadata::BranchingAntecedentConsequentEosStrength,
      metadata::BranchingAntecedentConsequentTrigger,
      metadata::BranchingAntecedentEosCoalescer,
      metadata::BranchingAntecedentEosReport,
      metadata::BranchingAntecedentEosResult,
      metadata::BranchingAntecedentEosSourceAge,
      metadata::BranchingAntecedentExistentialFailure,
      metadata::BranchingAntecedentExistentialSuccess,
      metadata::BranchingAntecedentMatchChannels,
      metadata::BranchingAntecedentMatchedHistory,
      metadata::BranchingAntecedentMonitor,
      metadata::BranchingAntecedentResultCancel,
      metadata::BranchingAntecedentResultCoalescer,
      metadata::BranchingAntecedentResultHorizon,
      metadata::BranchingAntecedentUniversalFailure,
      metadata::BranchingAntecedentUniversalSuccess,
      metadata::BranchingAntecedentVacuity,
      metadata::BranchingConsequentAlternative,
      metadata::BranchingConsequentAlternativeCancel,
      metadata::BranchingConsequentAlternatives,
      metadata::BranchingConsequentBackedge,
      metadata::BranchingConsequentEosCoalescer,
      metadata::BranchingConsequentIntrinsicEosStrength,
      metadata::BranchingConsequentMonitor,
      metadata::BranchingConsequentNonoverlapped,
      metadata::BranchingConsequentTrigger,
      metadata::BranchingSequenceAlternatives,
      metadata::BranchingSequenceMonitor, metadata::ClockingEventMonitor,
      metadata::ClockingEventMonitorPath,
      metadata::CombinedBooleanBranchingMonitor,
      metadata::CombinedBooleanBranchingPairs,
      metadata::CombinedBooleanBranchingPairsBeforeMinimization,
      metadata::CombinedBoundedBranchingMonitor,
      metadata::CombinedBoundedBranchingPairs,
      metadata::CombinedBoundedBranchingPairsBeforeMinimization,
      metadata::ConcurrentAbortCounted, metadata::ConcurrentActionClass,
      metadata::ConcurrentActionControl, metadata::ConcurrentAttemptActionState,
      metadata::ConcurrentAttemptActionStateLoad,
      metadata::ConcurrentAttemptActionStateNext,
      metadata::ConcurrentAttemptActionStateStorage,
      metadata::ConcurrentAttemptActionStateStore,
      metadata::ConcurrentAttemptEnable, metadata::ConcurrentAttemptStart,
      metadata::ConcurrentEosForcedCompletion, metadata::ConcurrentEosReport,
      metadata::ConcurrentEosVacuous, metadata::ConcurrentKillEpoch,
      metadata::ConcurrentKillEpochCheck, metadata::ConcurrentKillEpochStorage,
      metadata::ConcurrentMatchCall, metadata::ConcurrentMatchCallChain,
      metadata::ConcurrentMatchCallKillEpoch,
      metadata::ConcurrentReportKillEpoch,
      metadata::ConsequentEndOfSimulationStrength,
      metadata::ConsequentFirstMatchEquivalence,
      metadata::CoverSequencePerMatch, metadata::DefaultAssertionFailure,
      metadata::AssertionEpochStorage, metadata::DeferredEpochStorage,
      metadata::DeferredEvaluator, metadata::DeferredResult,
      metadata::EmptyAntecedentNonoverlap, metadata::EndOfSimulationStrength,
      metadata::ExpectBoundedAlternatives, metadata::ExpectBoundedBranching,
      metadata::ExpectBoundedHorizon, metadata::ExpectBoundedStateWords,
      metadata::ExpectDonePath, metadata::ExpectEosCoordinator,
      metadata::ExpectMonitor, metadata::ExpectMonitorActor,
      metadata::ExpectOneCycleAlternatives, metadata::ExpectOneCycleBranching,
      metadata::ExpectOperandStrength, metadata::ExpectResultPath,
      metadata::FirstMatchMonitor, metadata::FirstMatchPriority,
      metadata::FirstMatchPriorityGroups, metadata::FollowedByMonitor,
      metadata::GlobalFutureMonitor, metadata::GlobalFutureResolver,
      metadata::GlobalFutureWait, metadata::ImplicationAntecedent,
      metadata::ImplicationAntecedentFailure, metadata::MatchedTracker,
      metadata::MixedEmptyAntecedentCurrentTickChannels,
      metadata::MixedEmptyAntecedentHandoffChannels,
      metadata::MixedEmptyAntecedentNonoverlap, metadata::MonitorCallback,
      metadata::MulticlockSequenceCoordinator,
      metadata::MulticlockSequenceEosCoordinator,
      metadata::NegatedOperandEndOfSimulationStrength,
      metadata::OverlappedEmptyMatchesIgnored,
      metadata::PersistentAntecedentFinalHandoff,
      metadata::PersistentAntecedentHandoff,
      metadata::PersistentAntecedentHandoffStates,
      metadata::PersistentDelayAggregateTokens,
      metadata::PersistentDelayAllMatches, metadata::PersistentDelayImplication,
      metadata::PersistentDelayMinimum, metadata::PersistentDelayMonitor,
      metadata::PersistentDelayNonoverlapped,
      metadata::PersistentDelayPrefixHorizon,
      metadata::PersistentFirstMatchEquivalence,
      metadata::PersistentImplicationActivation,
      metadata::PersistentImplicationAntecedentResult,
      metadata::PersistentImplicationHandoff, metadata::PersistentMonitor,
      metadata::PostponedDisplay, metadata::WaveformSource,
      metadata::PostponedWaveformAlias,
      metadata::PersistentRepetitionAllMatches,
      metadata::PersistentRepetitionAntecedent,
      metadata::PersistentRepetitionDfa,
      metadata::PersistentRepetitionImplication,
      metadata::PersistentRepetitionKind, metadata::PersistentRepetitionMax,
      metadata::PersistentRepetitionMin, metadata::PersistentRepetitionMonitor,
      metadata::PersistentRepetitionNonoverlapped,
      metadata::PersistentRepetitionStates,
      metadata::PersistentRepetitionUnbounded,
      metadata::PersistentUnaryAggregateTokens,
      metadata::PersistentUnaryImplication, metadata::PersistentUnaryKind,
      metadata::PersistentUnaryMinimum, metadata::PersistentUnaryMonitor,
      metadata::PersistentUnaryNonoverlapped,
      metadata::PersistentUntilAggregateTokens,
      metadata::PersistentUntilImplication, metadata::PersistentUntilInclusive,
      metadata::PersistentUntilKind, metadata::PersistentUntilMonitor,
      metadata::PersistentUntilNonoverlapped, metadata::PersistentUntilStrong,
      metadata::ProceduralAssertionAttempt,
      metadata::ProceduralAssertionEpochReference,
      metadata::ReleaseEpochStorage, metadata::ReleaseOwnerStorage,
      metadata::ReleaseReevaluatedBits, metadata::ProceduralAssertionEpochValue,
      metadata::PropertyAbortAction, metadata::SampleDefaultConstant,
      metadata::SampleDefaultCurrent, metadata::SampleDefaultDynamic,
      metadata::SampleDefaultSnapshot, metadata::SequenceEndpointDefaultClock,
      metadata::SequenceEndpointEvent, metadata::SequenceEndpointMonitor,
      metadata::SequenceEndpointPath, metadata::StrongWeakMonitor,
      metadata::SvaTransitionNormalForm, metadata::SynchronousPropertyAbort,
      metadata::TemporalPropertyNegation,
      metadata::TemporalPropertyNegationOutsideAbort,
      metadata::VacuousSequenceAlternatives, metadata::SteadyUnknown,
      metadata::ContributionMirrorsNet, metadata::ContinuousStore,
      metadata::PowerMonitor, metadata::ComputedPortInput,
      metadata::DelayQuantum, metadata::DelayScale, metadata::DelayedNet,
      metadata::InitiallyUndriven, metadata::InitialValue,
      metadata::InitialDriverX, metadata::InterconnectLeafPath,
      metadata::InterconnectLeaves, metadata::InterconnectNettype,
      metadata::InterconnectVpiType, metadata::MosTopologyIds,
      metadata::DelayedSignalSource, metadata::NegativeTimingAdjusted,
      metadata::NegativeTimingDelayCommit, metadata::NegativeTimingDelayMonitor,
      metadata::NegativeTimingTransportActivation, metadata::PassSwitchIds,
      metadata::PropagationDelays, metadata::RuntimePropagationUnitDelay,
      metadata::RuntimeChargeDecay, metadata::ResolutionFunctionPath,
      metadata::ResolutionFunctionSymbol, metadata::SkewDeadlineHelper,
      metadata::StrengthBank, metadata::StrengthDriverBank,
      metadata::StrengthGroup, metadata::TimingAdjustedTicks,
      metadata::TimingCheckArgTicks, metadata::TimingCheckCoordinator,
      metadata::TimingDelayedSourceDelays, metadata::TimingDelayedStorageIds,
      metadata::TimingDelayedTerminalIndices, metadata::TimingTimerHelper,
      metadata::TimingTimerStorage, metadata::UdpMetadata,
      metadata::UserDefinedNet, metadata::UserNetDriver,
      metadata::UserNetRawDrive, metadata::AggregateMemberInitializers,
      metadata::AutomaticReferenceCapture, metadata::Bindings, metadata::Callee,
      metadata::CalleeCaptures, metadata::CalleeMethodReads,
      metadata::CalleeReadWindows, metadata::CalleeContainerReadCaptures,
      metadata::CalleeFormals, metadata::CalleeNonblockingWrittenCaptures,
      metadata::CalleePartWrittenCaptures, metadata::CalleeReadCaptures,
      metadata::CalleeVirtualInterfaceNonblockingWrites,
      metadata::CalleeVirtualInterfaceMethodWrites,
      metadata::CalleeVirtualInterfacePartWrites,
      metadata::CalleeVirtualInterfaceReads,
      metadata::CalleeVirtualInterfaceWholeWrites,
      metadata::CalleeWholeWrittenCaptures, metadata::CalleeWrittenCaptures,
      metadata::CaptureKind, metadata::ClassBitstreamAllowHiddenRoot,
      metadata::ClassBitstreamBytecodeFunction,
      metadata::ClassBitstreamBytecodeSite, metadata::ClassBitstreamMember,
      metadata::EmbeddedCovergroup, metadata::CheckerProcedure,
      metadata::ClassBitstreamSource, metadata::ClassBitstreamVisibility,
      metadata::ClassBitstreamWidth, metadata::ClassField,
      metadata::ClassInstance, metadata::ClassMethod, metadata::ClassSignature,
      metadata::ClassSlot, metadata::ClassSuper, metadata::ClassVirtual,
      metadata::ConstantValue, metadata::Constructor, metadata::ControlTargetId,
      metadata::CovergroupBlockEventSampleEvaluator,
      metadata::CovergroupEventSampleEvaluator,
      metadata::CovergroupStrobeSampleEvaluator,
      metadata::EventExplicitInitializer,
      metadata::ForeachIteratorObserverCapture, metadata::ForkCodeUnitId,
      metadata::InitializeField, metadata::InitializeNet,
      metadata::InitializeSampleDefault, metadata::InitializeStatic,
      metadata::InitializeSubelement, metadata::InitializeTypeOptionKind,
      metadata::InitializeTypeOptionOwner, metadata::IsTask, metadata::Lowered,
      metadata::MakesReferencedElement, metadata::NbaEventAction,
      metadata::ClockingEdgeSampler, metadata::ImplicitEventWait,
      metadata::ImplicitWrites, metadata::NoImplicitSensitivity,
      metadata::NbaEventCodeUnitId, metadata::NbaEventHierarchy,
      metadata::ClockingIndex, metadata::Observer, metadata::ObserverCaptures,
      metadata::ObserverCoercedType, metadata::ObserverDependencies,
      metadata::ObserverReadsOnly, metadata::ObserverResult,
      metadata::Placeholder, metadata::PostponedChecked,
      metadata::PreparedInitializer,
      metadata::ResumableControlTarget, metadata::ExternalControlTarget,
      metadata::OutermostScopeDisable, metadata::ReturnVariablePath,
      metadata::ReportsManagedReads, metadata::ReportsCalleeReads,
      metadata::RepeatableCall, metadata::SampledExternalReads,
      metadata::SampledCallTarget, metadata::SampledCallReads,
      metadata::AlwaysTrueGate, metadata::UnwrittenTrueGate,
      metadata::SampledObserver, metadata::StaticClassProperty,
      metadata::StaticClassReceiver, metadata::EmptyRandomizeHook,
      metadata::StaticInitializer, metadata::StaticNetConstant,
      metadata::StaticSiteId, metadata::SubroutineStorage,
      metadata::UnstoredVariable, metadata::AwaitedStorage,
      metadata::StaticArguments, metadata::ThisArgument,
      metadata::TypeOptionItemQualifier, metadata::UnknownBitReferences,
      metadata::VirtualInterfaceCallees, metadata::VirtualInterfaceClockEvents,
      metadata::ValueSetsStrength,
      metadata::VirtualInterfaceClockingOutput, metadata::VirtualInterfacePorts,
      metadata::ClockingSampleBlock, metadata::VirtualInterfaceMember,
      metadata::VirtualInterfaceParentMember,
      metadata::VirtualInterfaceReceiverMembers, metadata::VoidFunction,
      metadata::PassesWritableReference, metadata::ActivationDefaultSlot,
      metadata::BytecodeReadOnly, metadata::DescriptorAggregateType,
      metadata::DescriptorId, metadata::DescriptorIndices,
      metadata::DescriptorLow, metadata::DescriptorPackedLow,
      metadata::DescriptorRootType, metadata::FlushedPrivateSlot,
      metadata::GcPollFree, metadata::HierarchicalName,
      metadata::FailedStatement, metadata::DisplayPaths,
      metadata::Rematerialized, metadata::VpiAnchor,
      metadata::VpiDefinitionMember, metadata::VpiExpressionIdentifier,
      metadata::VpiStatementId, metadata::VpiStatementOwner,
      metadata::VpiStatementScope, metadata::VpiCallSite,
      metadata::VpiInventoryPruned, metadata::VpiResolutionNet,
      metadata::VpiDelayCells, metadata::VpiDelaySite,
      metadata::VpiDelaySiteDrivers, metadata::VpiPrimitiveDelays,
      metadata::VpiPrimitiveDelayCodeUnit, metadata::VpiPrimitiveDelaySource,
      metadata::VpiPrimitiveDelayCorners,
      metadata::VpiPrimitiveDelayWritePolicy, metadata::BasicTimingCheck,
      metadata::VpiTimingCheckLimits, metadata::VpiTimingCheckLimitCorners,
      metadata::VpiTimingCheckHasNotifier, metadata::VpiTimingCheckWritePolicy,
      metadata::VpiLocal, metadata::VpiDeclaredType, metadata::VpiIODirection,
      metadata::VpiUdpDefinition, metadata::VpiUdpRows, metadata::VpiUdpInitial,
      metadata::VpiUdpRow, metadata::VpiEnumTypespec,
      metadata::VpiStringConstant, metadata::VpiExpressionMemberIndex,
      metadata::VpiFrameInstrumentation, metadata::VpiAutomatic,
      metadata::VpiCellInstance, metadata::VpiImplicitGenerate,
      metadata::VpiAssertionLabel, metadata::VpiAssertionClock,
      metadata::VpiAssertionClockInferred, metadata::VpiAssertionClockOrigin,
      metadata::VpiDefDelayMode, metadata::DefaultDecayTime,
      metadata::DefaultTriregStrength, metadata::VpiDefinitionName,
      metadata::VpiDefNetType, metadata::VpiUnconnDrive,
      metadata::VpiDefaultClocking, metadata::VpiIdentityDelegated,
      metadata::InternalState, metadata::VpiBoxType,
      metadata::VpiSourceTypeIdentity, metadata::VpiTop,
      metadata::DumpportsScope, metadata::DynamicCastEnumValues,
      metadata::DynamicCastTask, metadata::EnumFormatNames,
      metadata::EnumFormatValues, metadata::EnumFormats,
      metadata::EnumMethodNames, metadata::EnumMethodValues>();
}

/// Check that a simulation attribute is declared and has its payload kind.
static LogicalResult verifyDeclaredAttribute(Operation *operation,
                                             NamedAttribute attribute) {
  using namespace metadata;
  StringRef name = attribute.getName().strref();
  if (failed(discardable::verify(declarations(), operation, attribute)))
    return failure();
  Attribute value = attribute.getValue();
  if (name == VpiDefinitionMember::getNameStr() &&
      cast<VPIObjectRefAttr>(value).getKind() !=
          VPIObjectRefKind::DefinitionMember)
    return operation->emitOpError(
        "vpi_definition_member requires an exact contextual member reference");
  auto error = [&]() {
    return operation->emitOpError("attribute '") << name << "' ";
  };
  if (name == PostponedWaveformAlias::getNameStr()) {
    if (!isa<SimStorageDeclOp>(operation))
      return error() << "belongs on a storage declaration";
    auto alias = cast<DenseI64ArrayAttr>(value).asArrayRef();
    if (alias.size() != 2 || alias[0] < 0 || alias[1] < 0)
      return error() << "requires a nonnegative source ID and bit offset";
  }
  if (name == InternalState::getNameStr() && !isa<SimStorageDeclOp>(operation))
    return error() << "belongs on a storage declaration";
  if (name == StaticArguments::getNameStr() && !isa<SimFuncOp>(operation))
    return error() << "belongs on a function";
  if (name == PostponedChecked::getNameStr() && !isa<SimDesignOp>(operation))
    return error() << "belongs on a simulation design";
  if (name == DisplayPaths::getNameStr()) {
    if (!isa<SimDesignOp>(operation))
      return error() << "belongs on a simulation design";
    if (!llvm::all_of(cast<DictionaryAttr>(value), [](NamedAttribute entry) {
          return isa<StringAttr>(entry.getValue());
        }))
      return error() << "must map each compiler path to a string";
  }
  if (name == VpiExpressionIdentifier::getNameStr() &&
      !isa<SimVPIRelationDeclOp>(operation)) {
    auto expression = dyn_cast<SimVPIExpressionDeclOp>(operation);
    if (!expression || !expression.getMatchedSubjectAttr())
      return error() << "requires an exact expression leaf or matched subject";
  }
  auto allOf = [&](auto pred) {
    return llvm::all_of(cast<ArrayAttr>(value), pred);
  };
  if (name == VpiDelayCells::getNameStr()) {
    // IEEE 1800-2023 28.16, 31.2: a gate's rise, fall and turn-off delays, or
    // a timing check's one or two limits, one distinct storage each.
    auto cells = cast<DenseI64ArrayAttr>(value).asArrayRef();
    bool distinct = true;
    for (auto [index, id] : llvm::enumerate(cells))
      distinct &= id >= 0 && !llvm::is_contained(cells.take_front(index), id);
    if (!isa<SimVPIObjectAnchorOp, SimFuncOp>(operation) || cells.empty() ||
        cells.size() > 3 || !distinct)
      return error() << "requires one to three distinct storage IDs on a VPI "
                        "anchor or function";
  }
  if (name == InitialValue::getNameStr()) {
    auto storage = dyn_cast<SimStorageDeclOp>(operation);
    auto type = storage ? dyn_cast<IntegerType>(storage.getType()) : nullptr;
    if (!type || !type.isSignless() ||
        cast<IntegerAttr>(value).getType() != type)
      return error()
             << "requires a value of its 2-state integer storage's type";
  }
  if (name == VpiResolutionNet::getNameStr() &&
      (!isa<SimCallOp>(operation) ||
       !cast<IntegerAttr>(value).getType().isInteger(64) ||
       cast<IntegerAttr>(value).getValue().isNegative()))
    return error() << "requires a nonnegative i64 net ID on simulation.call";
  if (name == ResultRanges::getNameStr() &&
      !allOf(llvm::IsaPred<IntegerRangeAttr, UnitAttr>))
    return error() << "must contain #simulation.integer_range or unit entries";
  if (name == ResultExprs::getNameStr() &&
      !allOf(llvm::IsaPred<IntegerExpressionAttr, UnitAttr>))
    return error()
           << "must contain #simulation.integer_expression or unit entries";
  if (name == BooleanMinimizations::getNameStr() &&
      !allOf(llvm::IsaPred<BooleanMinimizationAttr>))
    return error() << "must contain #simulation.boolean_minimization entries";
  if (name == VirtualInterfaceReceiverMembers::getNameStr() &&
      !allOf(llvm::IsaPred<VirtualInterfaceMemberAttr>))
    return error()
           << "must contain #simulation.virtual_interface_member entries";
  if (name == VirtualInterfaceClockEvents::getNameStr() &&
      !allOf(llvm::IsaPred<VirtualInterfaceEventAttr>))
    return error()
           << "must contain #simulation.virtual_interface_event entries";
  if (name == UnknownBitReferences::getNameStr() &&
      !allOf(llvm::IsaPred<StringAttr>))
    return error() << "must contain strings";
  if (name == VirtualInterfacePorts::getNameStr() &&
      !allOf(llvm::IsaPred<VirtualInterfacePortAttr>))
    return error() << "must contain #simulation.virtual_interface_port entries";
  if (name == RandModeStaticDispatch::getNameStr() &&
      !allOf(llvm::IsaPred<RandModeDispatchAttr>))
    return error() << "must contain #simulation.rand_mode_dispatch entries";
  if (name == RandModeStructElementFields::getNameStr() &&
      !allOf(llvm::IsaPred<RandomElementModesAttr>))
    return error() << "must contain #simulation.random_element_modes entries";
  if (name == ObjectRandomDispatchClasses::getNameStr() &&
      !allOf(llvm::IsaPred<FlatSymbolRefAttr>))
    return error() << "must contain class symbols";
  if (name == InterconnectLeaves::getNameStr() &&
      !allOf(llvm::IsaPred<InterconnectLeafAttr>))
    return error() << "must contain #simulation.interconnect_leaf entries";
  if (name == CalleeFormals::getNameStr() &&
      !allOf(llvm::IsaPred<CalleeFormalAttr>))
    return error() << "must contain #simulation.callee_formal entries";
  if (name == VirtualInterfaceCallees::getNameStr() &&
      !allOf(llvm::IsaPred<VirtualInterfaceCalleeAttr>))
    return error()
           << "must contain #simulation.virtual_interface_callee entries";
  if (name == RandomProperties::getNameStr() &&
      !allOf(llvm::IsaPred<RandomPropertyAttr>))
    return error() << "must contain #simulation.random_property entries";
  if (name == RandomContainerProperties::getNameStr() &&
      !allOf(llvm::IsaPred<RandomContainerAttr>))
    return error() << "must contain #simulation.random_container entries";
  if (name == RandomElementPlanDimensions::getNameStr() &&
      !allOf(llvm::IsaPred<DictionaryAttr>))
    return error() << "must contain foreach dimension dictionaries";
  if (name == RandomStructMembers::getNameStr() &&
      !allOf(llvm::IsaPred<RandomStructMemberAttr>))
    return error() << "must contain #simulation.random_struct_member entries";
  if (name == RandomNestedHooks::getNameStr() &&
      !allOf(llvm::IsaPred<RandomNestedHooksAttr>))
    return error() << "must contain #simulation.random_nested_hooks entries";
  if (name == RandomNestedConstraintModes::getNameStr() &&
      !allOf(llvm::IsaPred<RandomNestedConstraintsAttr>))
    return error()
           << "must contain #simulation.random_nested_constraints entries";
  if (name == RandomRecursiveAliasGuards::getNameStr() &&
      !allOf(llvm::IsaPred<RandomAliasGuardAttr>))
    return error() << "must contain #simulation.random_alias_guard entries";
  if (name == RandomizeNestedPlans::getNameStr() &&
      !allOf(llvm::IsaPred<RandomNestedSelectionAttr>))
    return error()
           << "must contain #simulation.random_nested_selection entries";
  if ((name == RandomizeNestedDispatchPath::getNameStr() ||
       name == RandomNestedStatePath::getNameStr()) &&
      !allOf(llvm::IsaPred<RandomObjectStepAttr>))
    return error() << "must contain #simulation.random_object_step entries";
  if (name == RandomizeNestedDispatchSelectionPath::getNameStr() &&
      !allOf(llvm::IsaPred<FlatSymbolRefAttr, RandomArrayElementAttr>))
    return error() << "must contain field symbols and array elements";
  if (name == ContributionMirrorsNet::getNameStr() &&
      !isa<SimDriverDeclOp>(operation))
    return error() << "belongs on a driver declaration";
  if (name == SteadyUnknown::getNameStr()) {
    auto storage = dyn_cast<SimStorageDeclOp>(operation);
    if (!storage)
      return error() << "belongs on a storage declaration";
    auto ranges = cast<DenseI64ArrayAttr>(attribute.getValue()).asArrayRef();
    std::optional<uint64_t> span = getProvenanceSpan(storage.getType());
    int64_t end = 0;
    for (size_t index = 0; index + 1 < ranges.size(); index += 2)
      if (ranges[index] < end || ranges[index + 1] <= 0 || !span ||
          uint64_t(ranges[index] + ranges[index + 1]) > *span)
        return error() << "must hold sorted, disjoint ranges inside the root";
      else
        end = ranges[index] + ranges[index + 1];
    if (ranges.size() % 2)
      return error() << "must hold (offset, width) pairs";
  }
  if (name == TransitionObservable::getNameStr() &&
      !isa<SimStorageDeclOp, SimNetDeclOp>(operation))
    return error() << "belongs on a storage or net declaration";
  if ((name == GCPolled::getNameStr() ||
       name == SnapshotPublications::getNameStr() ||
       name == PulseRejectPercent::getNameStr() ||
       name == PulseErrorPercent::getNameStr() ||
       name == PulseOnDetect::getNameStr() ||
       name == PulseShowCancelled::getNameStr() ||
       name == NoNegativeTimingChecks::getNameStr()) &&
      !isa<ModuleOp>(operation))
    return error() << "belongs on a module";
  return success();
}

LogicalResult
TalosSimulationDialect::verifyOperationAttribute(Operation *operation,
                                                 NamedAttribute attribute) {
  if (attribute.getName().strref() == metadata::IntegerRange::getNameStr())
    return operation->emitOpError("attribute '")
           << attribute.getName().strref() << "' belongs on an argument";
  if (attribute.getName().strref() == metadata::VpiEnumTypespec::getNameStr() &&
      !isa<SimVPIExpressionDeclOp>(operation))
    return operation->emitOpError(
        "enum typespec metadata requires a VPI expression");
  if (attribute.getName().strref() ==
          metadata::VpiStringConstant::getNameStr() &&
      !isa<SimVPIExpressionDeclOp>(operation))
    return operation->emitOpError(
        "string constant metadata requires a VPI expression");
  return verifyDeclaredAttribute(operation, attribute);
}

LogicalResult TalosSimulationDialect::verifyRegionArgAttribute(
    Operation *operation, unsigned, unsigned, NamedAttribute attribute) {
  return verifyDeclaredAttribute(operation, attribute);
}

namespace {
/// Backs getOrCreateContextCache. A dialect owns its interfaces, and the
/// context destroys its dialects with itself.
struct ContextCacheStore : public DialectInterface::Base<ContextCacheStore> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(ContextCacheStore)
  explicit ContextCacheStore(Dialect *dialect) : Base(dialect) {}
  std::mutex mutex;
  llvm::DenseMap<const void *, std::shared_ptr<void>> caches;
};
} // namespace

std::shared_ptr<void>
getOrCreateContextCache(MLIRContext *context, const void *key,
                        llvm::function_ref<std::shared_ptr<void>()> make) {
  auto *dialect = context->getLoadedDialect<TalosSimulationDialect>();
  auto *store =
      dialect ? dialect->getRegisteredInterface<ContextCacheStore>() : nullptr;
  if (!store)
    return make();
  std::lock_guard<std::mutex> lock(store->mutex);
  std::shared_ptr<void> &cache = store->caches[key];
  if (!cache)
    cache = make();
  return cache;
}

void TalosSimulationDialect::initialize() {
  addInterfaces<TalosSimulationInlinerInterface, ContextCacheStore>();
  addAttributes<
#define GET_ATTRDEF_LIST
#include "talos/Dialect/Simulation/SimulationAttrs.cpp.inc"
      >();
  addTypes<
#define GET_TYPEDEF_LIST
#include "talos/Dialect/Simulation/SimulationTypes.cpp.inc"
      >();
  // Registration for the sharded op definitions. Each shard registers its
  // own slice, so no translation unit sees every op class.
  registerTalosSimulationDialectOperations(this);
}

Operation *TalosSimulationDialect::materializeConstant(OpBuilder &builder,
                                                       Attribute value,
                                                       Type type,
                                                       Location location) {
  // FrozenConstantAttr is transient preparation metadata. Packed aggregates
  // require a scalar constant followed by packed.unflatten, which is not a
  // zero-operand constant-like operation and therefore cannot be returned from
  // this dialect hook. Unit lowering materializes it explicitly instead.
  // Handle-like nulls have no payload beyond their result type.  UnitAttr is
  // their fold representation; the type selects the precise null operation
  // when the operation folder needs to rematerialize one.
  if (isa<UnitAttr>(value)) {
    if (isa<CovergroupHandleType>(type))
      return SimCovergroupNullOp::create(builder, location, type);
    if (isa<VirtualInterfaceType>(type))
      return SimVirtualInterfaceNullOp::create(builder, location, type);
    if (isa<ChandleType>(type))
      return SimChandleNullOp::create(builder, location);
    if (isa<ClassHandleType>(type))
      return SimClassNullOp::create(builder, location, type);
    if (isManagedHandleType(type))
      return SimManagedNullOp::create(builder, location, type);
    if (isa<EventType>(type))
      return SimEventNullOp::create(builder, location, type);
    if (isa<RefType>(type))
      return SimRefNullOp::create(builder, location, type);
    if (isa<NetType>(type))
      return SimNetNullOp::create(builder, location, type);
    if (isa<ManagedWatchType>(type))
      return SimManagedWatchNullOp::create(builder, location);
    if (isa<ProcessType>(type))
      return SimProcessNullOp::create(builder, location);
    return nullptr;
  }
  if (isa<BytesType>(type)) {
    auto bytes = dyn_cast<StringAttr>(value);
    return bytes ? SimBytesConstantOp::create(builder, location, type, bytes)
                 : nullptr;
  }
  // A four-state constant needs two planes, so it folds to and materializes
  // from a two-element array of same-width integers.
  if (auto logic = dyn_cast<LogicType>(type)) {
    auto planes = dyn_cast<ArrayAttr>(value);
    if (!planes || planes.size() != 2)
      return nullptr;
    auto valuePlane = dyn_cast<IntegerAttr>(planes[0]);
    auto unknownPlane = dyn_cast<IntegerAttr>(planes[1]);
    if (!valuePlane || unknownPlane == nullptr ||
        valuePlane.getValue().getBitWidth() != logic.getWidth() ||
        unknownPlane.getValue().getBitWidth() != logic.getWidth())
      return nullptr;
    return SimLogicConstantOp::create(builder, location, logic, valuePlane,
                                      unknownPlane);
  }
  if (isa<TimeType>(type)) {
    auto ticks = dyn_cast<IntegerAttr>(value);
    if (!ticks || ticks.getValue().isNegative())
      return nullptr;
    return SimTimeConstantOp::create(builder, location, type, ticks);
  }
  if (auto real = dyn_cast<FloatType>(type)) {
    auto attr = dyn_cast<FloatAttr>(value);
    if (!attr || attr.getType() != real)
      return nullptr;
    return arith::ConstantOp::create(builder, location, real, attr);
  }
  // Integer-valued folders in this dialect materialize ordinary builtin
  // constants rather than introducing another simulation-specific constant.
  if (auto integer = dyn_cast<IntegerType>(type)) {
    auto attr = dyn_cast<IntegerAttr>(value);
    if (!integer.isSignless() || !attr || attr.getType() != integer)
      return nullptr;
    return arith::ConstantOp::create(builder, location, integer, attr);
  }
  return nullptr;
}

OpFoldResult SimBytesConstantOp::fold(FoldAdaptor) { return getValueAttr(); }

#define TALOS_NULL_FOLD(OP)                                                    \
  OpFoldResult OP::fold(FoldAdaptor) { return UnitAttr::get(getContext()); }

TALOS_NULL_FOLD(SimCovergroupNullOp)
TALOS_NULL_FOLD(SimVirtualInterfaceNullOp)
TALOS_NULL_FOLD(SimChandleNullOp)
TALOS_NULL_FOLD(SimClassNullOp)
TALOS_NULL_FOLD(SimManagedNullOp)
TALOS_NULL_FOLD(SimEventNullOp)
TALOS_NULL_FOLD(SimRefNullOp)
TALOS_NULL_FOLD(SimNetNullOp)
TALOS_NULL_FOLD(SimManagedWatchNullOp)
TALOS_NULL_FOLD(SimProcessNullOp)

#undef TALOS_NULL_FOLD

DisplayPathResolver::DisplayPathResolver(Operation *design) {
  if (DictionaryAttr dictionary = get<metadata::DisplayPaths>(design))
    paths = dictionary.getValue();
}

StringRef DisplayPathResolver::resolve(StringRef path,
                                       SmallVectorImpl<char> &storage) const {
  if (paths.empty())
    return path;
  auto lookup = [&](StringRef key) -> StringAttr {
    auto it = llvm::lower_bound(paths, key);
    if (it != paths.end() && it->getName().getValue() == key)
      return dyn_cast<StringAttr>(it->getValue());
    return {};
  };
  if (StringAttr display = lookup(path))
    return display.getValue();
  for (size_t end = path.size(); end != 0;) {
    StringRef suffix = path.drop_front(--end);
    if (!suffix.starts_with('.') && !suffix.starts_with('[') &&
        !suffix.starts_with("::"))
      continue;
    if (StringAttr display = lookup(path.take_front(end))) {
      StringRef prefix = display.getValue();
      storage.assign(prefix.begin(), prefix.end());
      storage.append(suffix.begin(), suffix.end());
      return StringRef(storage.data(), storage.size());
    }
  }
  return path;
}

StringRef getDisplayPath(Operation *design, StringRef path,
                         SmallVectorImpl<char> &storage) {
  return DisplayPathResolver(design).resolve(path, storage);
}

void addDisplayPaths(Operation *design, ArrayRef<NamedAttribute> paths) {
  if (paths.empty())
    return;
  NamedAttrList merged;
  if (DictionaryAttr recorded = get<metadata::DisplayPaths>(design))
    merged.append(recorded.getValue());
  merged.append(paths);
  set<metadata::DisplayPaths>(design,
                              merged.getDictionary(design->getContext()));
}

} // namespace talos::sim
