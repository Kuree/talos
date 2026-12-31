//===- SimulationTimingOps.cpp - Time, suspension, and output op verifiers ===//
//
// Verifiers for time and event operations, the suspension ops and their
// branch/continuation interfaces, and the display and file operations.
//
//===----------------------------------------------------------------------===//

#include "SimulationVerifiers.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/OutputFormat.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/OutputItemFlags.h"
#include "talos/Runtime/StableHash.h"
#include "talos/Runtime/TimingPathDelays.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/DataLayoutInterfaces.h"
#include "mlir/Interfaces/FunctionImplementation.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/InliningUtils.h"

#include "llvm/ADT/APSInt.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallSet.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/ADT/bit.h"

#include <algorithm>
#include <limits>
#include <optional>

using namespace mlir;

namespace talos::sim {

Operation::operand_range SimCovergroupClockEventRegisterOp::getPrimaries() {
  return getValues().take_front(
      std::min<size_t>(getEdges().size(), getValues().size()));
}

Operation::operand_range SimCovergroupClockEventRegisterOp::getConditions() {
  size_t primaryCount = std::min<size_t>(getEdges().size(), getValues().size());
  size_t begin = std::min<size_t>(getValues().size(), primaryCount * 2);
  size_t available = getValues().size() - begin;
  size_t conditionCount =
      getConditionCountAttr().getValue().isNegative()
          ? 0
          : std::min<uint64_t>(getConditionCount(), available);
  return getValues().slice(begin, conditionCount);
}

Operation::operand_range SimCovergroupClockEventRegisterOp::getInitialValues() {
  size_t primaryCount = std::min<size_t>(getEdges().size(), getValues().size());
  size_t available = getValues().size() - primaryCount;
  return getValues().slice(primaryCount, std::min(primaryCount, available));
}

Value SimCovergroupClockEventRegisterOp::getSampler() {
  size_t index = getPrimaries().size() + getInitialValues().size() +
                 getConditions().size();
  return index < getValues().size() ? getValues()[index] : Value{};
}

Operation::operand_range SimEventSnapshotRegisterOp::getValues() {
  return getArguments().drop_back(getTargets().size());
}

Operation::operand_range SimEventSnapshotRegisterOp::getTargets() {
  size_t count =
      getTargetCountAttr().getValue().isNegative()
          ? 0
          : std::min<uint64_t>(getTargetCount(), getArguments().size());
  return getArguments().take_back(count);
}

void SimEventSnapshotRegisterOp::getEffects(
    SmallVectorImpl<MemoryEffects::EffectInstance> &effects) {
  effects.emplace_back(MemoryEffects::Read::get(), StorageResource::get());
  effects.emplace_back(MemoryEffects::Read::get(), NetResource::get());
  effects.emplace_back(MemoryEffects::Write::get(), SchedulerResource::get());
  effects.emplace_back(MemoryEffects::Write::get(), ProcessResource::get());
  unsigned begin = getNumOperands() - getTargets().size();
  for (unsigned index = begin; index < getNumOperands(); ++index)
    effects.emplace_back(MemoryEffects::Write::get(),
                         &getOperation()->getOpOperand(index),
                         StorageResource::get());
}

Operation::operand_range SimEventSnapshotRegisterOp::getPrimaries() {
  return getValues().take_front(
      std::min<size_t>(getEdges().size(), getValues().size()));
}

Operation::operand_range SimEventSnapshotRegisterOp::getConditions() {
  size_t primaryCount = std::min<size_t>(getEdges().size(), getValues().size());
  size_t begin = std::min<size_t>(getValues().size(), primaryCount * 2);
  size_t available = getValues().size() - begin;
  size_t conditionCount =
      getConditionCountAttr().getValue().isNegative()
          ? 0
          : std::min<uint64_t>(getConditionCount(), available);
  return getValues().slice(begin, conditionCount);
}

Operation::operand_range SimEventSnapshotRegisterOp::getInitialValues() {
  size_t primaryCount = std::min<size_t>(getEdges().size(), getValues().size());
  size_t available = getValues().size() - primaryCount;
  return getValues().slice(primaryCount, std::min(primaryCount, available));
}

Value SimEventSnapshotRegisterOp::getSampler() {
  size_t index = getPrimaries().size() + getInitialValues().size() +
                 getConditions().size();
  return index < getValues().size() ? getValues()[index] : Value{};
}

template <typename Op> static LogicalResult verifyExactEventInventory(Op op) {
  if (op.getConditionCountAttr().getValue().isNegative())
    return op.emitOpError("condition count must be nonnegative");
  if (op.getPrimaries().empty() || op.getPrimaries().size() > 64)
    return op.emitOpError("requires between one and 64 event primaries");
  if (op.getInitialValues().size() != op.getPrimaries().size() ||
      op.getConditions().size() !=
          static_cast<uint64_t>(op.getConditionCount()) ||
      op.getValues().size() != op.getPrimaries().size() +
                                   op.getInitialValues().size() +
                                   op.getConditions().size() + 1)
    return op.emitOpError(
        "operand inventory must end with exactly one sampler observer");
  if (op.getEdges().size() != op.getPrimaries().size() ||
      op.getConditionIndices().size() != op.getPrimaries().size())
    return op.emitOpError("requires one edge and condition index per primary");

  SmallVector<bool> usedConditions(op.getConditions().size(), false);
  int32_t nextCondition = 0;
  for (auto [index, primary, initial, edge, conditionIndex] :
       llvm::enumerate(op.getPrimaries(), op.getInitialValues(), op.getEdges(),
                       op.getConditionIndices())) {
    auto observer = dyn_cast<ObserverType>(primary.getType());
    if (!observer)
      return op.emitOpError("event primaries must be observer handles");
    if (initial.getType() != observer.getResultType())
      return op.emitOpError() << "initial value #" << index
                              << " does not match its primary observer result";
    if (edge < static_cast<int32_t>(EdgeKind::Change) ||
        edge > static_cast<int32_t>(EdgeKind::Both))
      return op.emitOpError("contains an invalid event edge");
    if (conditionIndex < -1 ||
        (conditionIndex >= 0 &&
         static_cast<uint64_t>(conditionIndex) >= op.getConditions().size()))
      return op.emitOpError("contains an invalid condition index");
    if (conditionIndex >= 0) {
      if (conditionIndex != nextCondition++)
        return op.emitOpError(
            "condition indices must be in canonical ascending order");
      if (usedConditions[conditionIndex])
        return op.emitOpError("a condition may belong to only one event");
      usedConditions[conditionIndex] = true;
    }
  }
  if (llvm::any_of(op.getConditions(), [&](Value condition) {
        auto observer = dyn_cast<ObserverType>(condition.getType());
        return !observer || !observer.getResultType().isSignlessInteger(1);
      }))
    return op.emitOpError("event conditions must be i1 observer handles");
  if (llvm::is_contained(usedConditions, false))
    return op.emitOpError("contains an unreferenced condition handle");

  return success();
}

LogicalResult SimCovergroupClockEventRegisterOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  Value sampler = getSampler();
  auto binding = sampler ? sampler.getDefiningOp<SimObserverBindOp>()
                         : SimObserverBindOp{};
  if (!binding)
    return success(); // The local verifier diagnoses malformed bindings.
  auto evaluator = symbols.lookupNearestSymbolFrom<SimFuncOp>(
      binding, binding.getEvaluatorAttr());
  if (!evaluator || evaluator.getEntryKind() != EntryKind::Observer ||
      SymbolTable::getSymbolVisibility(evaluator) !=
          SymbolTable::Visibility::Private ||
      !sim::has<sim::metadata::CovergroupEventSampleEvaluator>(evaluator))
    return emitOpError(
        "sampler must name a private covergroup event sample evaluator");
  if (getStrobe() !=
      sim::has<sim::metadata::CovergroupStrobeSampleEvaluator>(evaluator))
    return emitOpError(
        "strobe policy must match the covergroup sample evaluator");
  return success();
}

LogicalResult SimCovergroupClockEventRegisterOp::verify() {
  if (failed(verifyExactEventInventory(*this)))
    return failure();
  Value sampler = getSampler();
  auto observer =
      sampler ? dyn_cast<ObserverType>(sampler.getType()) : ObserverType{};
  auto binding = sampler ? sampler.getDefiningOp<SimObserverBindOp>()
                         : SimObserverBindOp{};
  if (!observer || !observer.getResultType().isSignlessInteger(1) || !binding ||
      !binding.getDependencies().empty())
    return emitOpError(
        "sampler must be a dependency-free i1 observer.bind token");
  if (binding.getCaptures().empty() ||
      binding.getCaptures().front() != getHandle())
    return emitOpError(
        "sampler observer must capture the registered covergroup handle first");
  SimFuncOp function = (*this)->getParentOfType<SimFuncOp>();
  if (!function || function.getEntryKind() != EntryKind::Fork ||
      SymbolTable::getSymbolVisibility(function) !=
          SymbolTable::Visibility::Private ||
      !function->hasAttr("internal") ||
      !::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
          function) ||
      !::talos::schedule::has<::talos::schedule::Field::PrimeOnSpawn>(
          function) ||
      !::talos::schedule::has<
          ::talos::schedule::Field::CovergroupClockingSampler>(function) ||
      sim::has<sim::metadata::MulticlockSequenceCoordinator>(function) ||
      sim::has<sim::metadata::TimingCheckCoordinator>(function))
    return emitOpError(
        "requires a private detached primed covergroup clocking owner");
  unsigned registrations = 0;
  function.walk([&](SimCovergroupClockEventRegisterOp) { ++registrations; });
  if (registrations != 1)
    return emitOpError(
        "owner must contain exactly one clock-event registration");
  return success();
}

bool collectSnapshotRoots(Value reference,
                          SmallVectorImpl<Operation *> &roots) {
  SmallVector<Value> pending{reference};
  DenseSet<Value> seen;
  size_t start = roots.size();
  while (!pending.empty()) {
    Value value = pending.pop_back_val();
    if (!seen.insert(value).second)
      continue;
    if (isa_and_nonnull<SimContextStorageOp, SimContextNetOp>(
            value.getDefiningOp())) {
      roots.push_back(value.getDefiningOp());
      continue;
    }
    auto argument = dyn_cast<BlockArgument>(value);
    if (!argument || argument.getOwner()->hasNoPredecessors())
      return false;
    for (Block *predecessor : argument.getOwner()->getPredecessors()) {
      auto branch = dyn_cast<BranchOpInterface>(predecessor->getTerminator());
      if (!branch)
        return false;
      for (unsigned index = 0; index != branch->getNumSuccessors(); ++index) {
        if (branch->getSuccessor(index) != argument.getOwner())
          continue;
        SuccessorOperands operands = branch.getSuccessorOperands(index);
        unsigned lane = argument.getArgNumber();
        if (lane >= operands.size() || operands.isOperandProduced(lane))
          return false;
        pending.push_back(operands[lane]);
      }
    }
  }
  return roots.size() != start;
}

bool hasSnapshotMask(SimFuncOp function) {
  bool found = false;
  function.walk([&](SimEventSnapshotMaskOp) { found = true; });
  return found;
}

LogicalResult SimEventSnapshotMaskOp::verify() {
  auto function = (*this)->getParentOfType<SimFuncOp>();
  if (!function || function.getEntryKind() != EntryKind::Observer ||
      SymbolTable::getSymbolVisibility(function) !=
          SymbolTable::Visibility::Private)
    return emitOpError("requires a private snapshot sampler observer");
  return success();
}

static LogicalResult verifyTrackedClockDescriptors(Operation *op,
                                                   ArrayRef<int64_t> clocks) {
  if (clocks.empty())
    return op->emitOpError("requires at least one tracked clock descriptor");
  if (llvm::any_of(clocks, [](int64_t descriptor) { return descriptor < 0; }))
    return op->emitOpError("clock descriptors must be non-negative");
  return success();
}

LogicalResult SimTimeStepNotifyOp::verify() {
  if (!cast<RefType>(getStep().getType()).getElementType().isInteger(1))
    return emitOpError("requires a reference to one two-state bit");
  if (getOnce())
    return success();
  auto function = (*this)->getParentOfType<SimFuncOp>();
  if (!function || function.getEntryKind() != EntryKind::RootInitializer)
    return emitOpError("belongs in the root initializer");
  return success();
}

LogicalResult SimClockingOutputCurrentOp::verify() {
  return verifyTrackedClockDescriptors(*this, getDescriptors());
}

LogicalResult SimClockingBlockEventPendingOp::verify() {
  return verifyTrackedClockDescriptors(*this, getDescriptors());
}

LogicalResult SimClockingBlockEventOccurredOp::verify() {
  return verifyTrackedClockDescriptors(*this, getDescriptors());
}

LogicalResult SimEventSnapshotFlushOp::verify() {
  auto function = (*this)->getParentOfType<SimFuncOp>();
  if (!function || function.getEntryKind() == EntryKind::Observer)
    return emitOpError(
        "requires a process or ordinary function outside observers");
  return success();
}

LogicalResult SimEventSnapshotRegisterOp::verify() {
  if (getTargetCountAttr().getValue().isNegative() ||
      static_cast<uint64_t>(getTargetCount()) > getArguments().size())
    return emitOpError("target count must name a valid trailing operand span");
  if (failed(verifyExactEventInventory(*this)))
    return failure();
  if (getTargets().empty() || getTargets().size() > UINT32_MAX)
    return emitOpError("requires between one and UINT32_MAX targets");
  if (auto indices = getCancelIndicesAttr()) {
    DenseSet<int32_t> unique;
    for (int32_t index : indices.asArrayRef())
      if (index < 0 || static_cast<uint64_t>(index) >= getTargets().size() ||
          !unique.insert(index).second)
        return emitOpError(
            "cancel indices must name distinct existing snapshot targets");
  }
  uint64_t width = 0;
  DenseSet<uint64_t> occupied;
  for (Value target : getTargets()) {
    auto reference = dyn_cast<RefType>(target.getType());
    if (!reference)
      return emitOpError("targets must be storage references");
    Type type = reference.getElementType();
    auto bits = getPackedWidth(type);
    if (!bits || !*bits || !integralStorageDomain(type) ||
        *bits > UINT32_MAX - width)
      return emitOpError("targets require nonzero packed integral widths "
                         "totaling at most UINT32_MAX");
    width += *bits;
    SmallVector<SimContextStorageOp> roots;
    if (!collectWholeStorageRoots(target, roots))
      return emitOpError("targets must be whole persistent storage roots");
    DenseSet<uint64_t> targetRoots;
    for (auto root : roots)
      targetRoots.insert(root.getId());
    for (uint64_t id : targetRoots)
      if (!occupied.insert(id).second)
        return emitOpError("targets may overlap through a storage alias");
  }
  Value sampler = getSampler();
  auto binding = sampler.getDefiningOp<SimObserverBindOp>();
  auto samplerType = dyn_cast<ObserverType>(sampler.getType());
  if (!samplerType)
    return emitOpError("sampler must be an observer handle");
  Type payload = samplerType.getResultType();
  if (!binding || !binding.getDependencies().empty() ||
      !isa<IntegerType, LogicType>(payload) || getPackedWidth(payload) != width)
    return emitOpError("sampler must be a dependency-free packed observer "
                       "matching the target payload width");
  SmallVector<Value> callbacks(getPrimaries());
  llvm::append_range(callbacks, getConditions());
  callbacks.push_back(sampler);
  for (Value callback : callbacks) {
    auto binding = callback.getDefiningOp<SimObserverBindOp>();
    Type result = cast<ObserverType>(callback.getType()).getResultType();
    if (!binding || !isa<IntegerType, LogicType>(result))
      return emitOpError("callbacks must be directly bound packed observers");
    for (Value reference : binding.getValues()) {
      Type type;
      if (auto ref = dyn_cast<RefType>(reference.getType()))
        type = ref.getElementType();
      else if (auto net = dyn_cast<NetType>(reference.getType()))
        type = net.getElementType();
      SmallVector<Operation *> roots;
      if (!type || !getPackedWidth(type) || !integralStorageDomain(type) ||
          !collectSnapshotRoots(reference, roots))
        return emitOpError("callback captures and dependencies must be whole "
                           "persistent packed storage or nets");
    }
  }
  auto owner = (*this)->getParentOfType<SimFuncOp>();
  if (!owner || owner.getEntryKind() != EntryKind::Fork ||
      SymbolTable::getSymbolVisibility(owner) !=
          SymbolTable::Visibility::Private ||
      !owner->hasAttr("internal") ||
      !::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
          owner) ||
      !::talos::schedule::has<::talos::schedule::Field::PrimeOnSpawn>(owner) ||
      owner.getBody().getBlocks().size() != 2 ||
      (*this)->getBlock() != &owner.getBody().front() ||
      !owner.getBody().front().hasNoPredecessors())
    return emitOpError("requires one entry registration in a private detached "
                       "primed persistent fork");
  auto parked =
      dyn_cast<SimSuspendForeverOp>(owner.getBody().front().getTerminator());
  Block &tail = owner.getBody().back();
  if (!parked || (*this)->getNextNode() != parked.getOperation() ||
      parked.getContinuation() != &tail || tail.getNumArguments() ||
      tail.getOperations().size() != 1 ||
      !isa<SimReturnOp>(tail.getTerminator()))
    return emitOpError(
        "owner must park forever immediately after registration");
  unsigned registrations = 0;
  owner.walk([&](Operation *op) {
    registrations +=
        isa<SimEventSnapshotRegisterOp, SimCovergroupClockEventRegisterOp>(op);
  });
  if (registrations != 1)
    return emitOpError("owner must install exactly one event registration");
  return success();
}

LogicalResult
SimEventSnapshotRegisterOp::verifySymbolUses(SymbolTableCollection &symbols) {
  SmallVector<Value> bindings(getPrimaries());
  llvm::append_range(bindings, getConditions());
  bindings.push_back(getSampler());
  for (auto [index, value] : llvm::enumerate(bindings)) {
    if (!value)
      return success();
    auto binding = value.getDefiningOp<SimObserverBindOp>();
    if (!binding)
      return success(); // The local verifier diagnoses malformed bindings.
    auto evaluator = symbols.lookupNearestSymbolFrom<SimFuncOp>(
        binding, binding.getEvaluatorAttr());
    if (!evaluator || evaluator.isExternal() ||
        evaluator.getEntryKind() != EntryKind::Observer ||
        SymbolTable::getSymbolVisibility(evaluator) !=
            SymbolTable::Visibility::Private)
      return emitOpError("callbacks must name defined private observers");
    bool sampler = index + 1 == bindings.size();
    SmallVector<SimFuncOp> pending{evaluator};
    DenseSet<Operation *> seen;
    while (!pending.empty()) {
      auto function = pending.pop_back_val();
      if (!seen.insert(function).second)
        continue;
      auto result = function.walk([&](Operation *op) {
        if (op == function.getOperation())
          return WalkResult::advance();
        if (auto call = dyn_cast<SimCallOp>(op)) {
          auto callee = symbols.lookupNearestSymbolFrom<SimFuncOp>(
              call, call.getCalleeAttr());
          if (!callee || callee.isExternal() ||
              callee.getEntryKind() != EntryKind::Function)
            return WalkResult::interrupt();
          pending.push_back(callee);
          return WalkResult::advance();
        }
        // State is explicit in the registration inventory. Unbound context
        // lookups could name automatic or otherwise unretained declarations.
        if (isa<SimContextStorageOp, SimContextNetOp, SimContextDriverOp>(op))
          return WalkResult::interrupt();
        if (isa<SimEventSnapshotMaskOp>(op))
          return sampler ? WalkResult::advance() : WalkResult::interrupt();
        if (isMemoryEffectFree(op))
          return WalkResult::advance();
        auto effects = dyn_cast<MemoryEffectOpInterface>(op);
        SmallVector<MemoryEffects::EffectInstance> list;
        if (effects)
          effects.getEffects(list);
        if (effects && llvm::all_of(list, [](const auto &effect) {
              return isa<MemoryEffects::Read>(effect.getEffect()) &&
                     (effect.getResource() == StorageResource::get() ||
                      effect.getResource() == NetResource::get());
            }))
          return WalkResult::advance();
        return WalkResult::interrupt();
      });
      if (result.wasInterrupted())
        return emitOpError("callback closure must only read bound state; mask "
                           "queries are sampler-only");
    }
  }
  return success();
}

LogicalResult SimCovergroupBlockEventRegisterOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  Value sampler = getSampler();
  auto binding = sampler ? sampler.getDefiningOp<SimObserverBindOp>()
                         : SimObserverBindOp{};
  if (!binding)
    return success(); // The local verifier diagnoses malformed bindings.
  auto evaluator = symbols.lookupNearestSymbolFrom<SimFuncOp>(
      binding, binding.getEvaluatorAttr());
  if (!evaluator || evaluator.getEntryKind() != EntryKind::Observer ||
      SymbolTable::getSymbolVisibility(evaluator) !=
          SymbolTable::Visibility::Private ||
      !sim::has<sim::metadata::CovergroupBlockEventSampleEvaluator>(evaluator))
    return emitOpError(
        "sampler must name a private covergroup block-event sample evaluator");
  return success();
}

LogicalResult SimCovergroupBlockEventRegisterOp::verify() {
  if (getTargetIds().empty() || getTargetIds().size() > UINT32_MAX)
    return emitOpError("requires between one and UINT32_MAX block events");
  if (getTargetIds().size() != getEventKinds().size())
    return emitOpError("requires one boundary kind per target ID");
  for (auto [target, kind] : llvm::zip_equal(getTargetIds(), getEventKinds())) {
    if (target <= 0)
      return emitOpError("block-event target IDs must be positive");
    if (kind < 0 || kind > 1)
      return emitOpError("block-event kind must be begin (0) or end (1)");
  }
  auto observer = dyn_cast<ObserverType>(getSampler().getType());
  auto binding = getSampler().getDefiningOp<SimObserverBindOp>();
  if (!observer || !observer.getResultType().isSignlessInteger(1) || !binding ||
      !binding.getDependencies().empty())
    return emitOpError(
        "sampler must be a dependency-free i1 observer.bind token");
  if (binding.getCaptures().empty() ||
      binding.getCaptures().front() != getHandle())
    return emitOpError(
        "sampler observer must capture the registered covergroup handle first");
  return success();
}

LogicalResult SimCovergroupBlockEventFireOp::verify() {
  if (getTargetIdAttr().getValue().isNegative() ||
      getTargetIdAttr().getValue().isZero())
    return emitOpError("block-event target ID must be positive");
  return success();
}

LogicalResult SimProceduralPathRegisterOp::verifySymbolUses(
    SymbolTableCollection &symbols) {
  Value condition = getCondition();
  if (!condition)
    return success();
  auto binding = condition.getDefiningOp<SimObserverBindOp>();
  if (!binding)
    return success();
  auto evaluator = symbols.lookupNearestSymbolFrom<SimFuncOp>(
      binding, binding.getEvaluatorAttr());
  if (!evaluator || evaluator.getEntryKind() != EntryKind::Observer ||
      SymbolTable::getSymbolVisibility(evaluator) !=
          SymbolTable::Visibility::Private)
    return emitOpError(
        "condition must name a private observer evaluator function");
  return success();
}

LogicalResult SimProceduralPathRegisterOp::verify() {
  Type dest = getDestination().getType();
  auto net = dyn_cast<NetType>(dest);
  if (!net && !getSources().empty())
    return emitOpError("only a net destination can have sources");
  ArrayRef<int64_t> runs = getSourceRuns();
  if (runs.size() != getSources().size() * 4)
    return emitOpError("requires four numbers for each source");
  const int64_t rootWidth = getOutputRootWidth();
  for (auto [index, source] : llvm::enumerate(getSources())) {
    ArrayRef<int64_t> run = runs.slice(index * 4, 4);
    bool isSwitch = isa<NetType>(source.getType());
    if (isSwitch != (run[0] != 0) || run[0] < 0 || run[1] < 0 || run[2] < 0 ||
        run[3] <= 0 || run[2] >= rootWidth || run[3] > rootWidth - run[2])
      return emitOpError("source bits are out of bounds");
  }
  auto destWidth = getPackedWidth(net ? net.getElementType()
                                      : cast<RefType>(dest).getElementType());
  if (!destWidth || *destWidth == 0 ||
      static_cast<uint64_t>(getOutputRootWidth()) != *destWidth)
    return emitOpError("destination must have packed width matching root width");
  if (getOutputLow() < 0 || getOutputWidth() <= 0 ||
      getOutputLow() >= getOutputRootWidth() ||
      getOutputWidth() > getOutputRootWidth() - getOutputLow())
    return emitOpError("output selection is out of bounds");
  size_t inputCount = getInputs().size();
  if (getInputLows().size() != inputCount ||
      getInputWidths().size() != inputCount ||
      getInputLsbs().size() != inputCount)
    return emitOpError("requires matching input selections");
  if (inputCount == 0 && (getEdgeSensitive() || getConditionKind() != 0))
    return emitOpError("an edge or a condition requires an input");
  for (size_t i = 0; i != inputCount; ++i) {
    if (getInputLows()[i] < 0 || getInputWidths()[i] <= 0 ||
        getInputLsbs()[i] < 0)
      return emitOpError("input selection bounds are invalid");
  }
  if (getEdgeIdentifier() < 0 || getEdgeIdentifier() > 3)
    return emitOpError("edge identifier is out of range");
  if (getConditionKind() < 0 || getConditionKind() > 2)
    return emitOpError("condition kind is out of range");
  if (getConditionKind() == 1) {
    Value condition = getCondition();
    auto observer =
        condition ? dyn_cast<ObserverType>(condition.getType()) : ObserverType{};
    auto binding = condition ? condition.getDefiningOp<SimObserverBindOp>()
                             : SimObserverBindOp{};
    if (!observer || !observer.getResultType().isSignlessInteger(1) ||
        !binding || !binding.getDependencies().empty())
      return emitOpError(
          "if condition requires a dependency-free i1 observer.bind token");
  } else if (getCondition()) {
    return emitOpError("only if conditions may bind a condition observer");
  }
  if (getDelays().size() != 12 || getPulseReject().size() != 12 ||
      getPulseError().size() != 12)
    return emitOpError("requires twelve expanded transition delays and limits");
  for (size_t i = 0; i != 12; ++i) {
    if (getDelays()[i] < 0 || getPulseReject()[i] < 0 ||
        getPulseError()[i] < getPulseReject()[i])
      return emitOpError("delays and pulse limits must be nonnegative and ordered");
  }
  return success();
}

LogicalResult SimPowerCancelNBAOp::verify() {
  // The typed ABI cancels one packed state element; widths/handles remain
  // explicit i64 values on wasm32, independent of the target pointer width.
  Type element = getTarget().getType().getElementType();
  auto packed = getPackedWidth(element);
  if (!isa_and_nonnull<LogicType, IntegerType>(getPackedScalarType(element)) ||
      !packed || getWidth() <= 0 ||
      static_cast<uint64_t>(getWidth()) != *packed)
    return emitOpError(
        "requires a positive width matching the packed integral target");
  return success();
}

LogicalResult SimTimeConstantOp::verify() {
  if (getValueAttr().getValue().isNegative())
    return emitOpError("simulation time must be nonnegative");
  return success();
}

LogicalResult SimTimeScaleOp::verify() {
  if (!getInput().getType().isSignlessInteger(64))
    return emitOpError("input must be a normalized signless i64");
  if (getScaleAttr().getValue().isNegative() ||
      getScaleAttr().getValue().isZero())
    return emitOpError("tick scale must be positive");
  return success();
}

LogicalResult SimTimeToRealOp::verify() {
  if (!getScaleAttr().getValue().isStrictlyPositive())
    return emitOpError("tick scale must be positive");
  return success();
}

LogicalResult SimTimeFromRealOp::verify() {
  if (!getScaleAttr().getValue().isStrictlyPositive())
    return emitOpError("tick scale must be positive");
  if (!getQuantumAttr().getValue().isStrictlyPositive())
    return emitOpError("tick quantum must be positive");
  if (!getScaleAttr().getValue().urem(getQuantumAttr().getValue()).isZero())
    return emitOpError("tick quantum must divide the tick scale");
  return success();
}

// A constant integral delay (IEEE 1800-2023 9.4.1) scales to constant ticks.
// The input is already normalized; a product beyond the time range is left
// to the dynamic path, which the frontend proves unreachable.
OpFoldResult SimTimeScaleOp::fold(FoldAdaptor adaptor) {
  auto input = dyn_cast_or_null<IntegerAttr>(adaptor.getInput());
  if (!input)
    return {};
  bool overflow = false;
  APInt ticks = input.getValue().umul_ov(
      APInt(input.getValue().getBitWidth(), getScale()), overflow);
  if (overflow || ticks.isNegative())
    return {};
  return IntegerAttr::get(IntegerType::get(getContext(), 64), ticks);
}

// A constant delay such as `#(cycle_time_p / 2.0)` (IEEE 1800-2023 9.4.1) is
// rounded to the time precision (3.14.1) once. Fold it exactly as the native
// lowering and the bytecode intrinsic evaluate it, so every tier schedules the
// same tick.
OpFoldResult SimTimeFromRealOp::fold(FoldAdaptor adaptor) {
  auto input = dyn_cast_or_null<FloatAttr>(adaptor.getInput());
  if (!input)
    return {};
  uint64_t ticks = timing::realDelayTicks(input.getValueAsDouble(), getScale(),
                                          getQuantum());
  // Time constants are nonnegative i64 values.
  if (ticks > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
    return {};
  return IntegerAttr::get(IntegerType::get(getContext(), 64), ticks);
}

LogicalResult SimEventTriggerOp::verify() {
  if (getDelay() && !getNonblocking())
    return emitOpError("a delayed named-event trigger must be nonblocking");
  if (getReplaceable() && !getNonblocking())
    return emitOpError("a replaceable named-event timer must be nonblocking");
  return success();
}

OpFoldResult SimTimeConstantOp::fold(FoldAdaptor adaptor) {
  return adaptor.getValueAttr();
}

OpFoldResult SimTimeIsZeroOp::fold(FoldAdaptor adaptor) {
  if (auto input = dyn_cast_or_null<IntegerAttr>(adaptor.getInput()))
    return BoolAttr::get(getContext(), input.getValue().isZero());
  return {};
}

OpFoldResult SimTimeAddOp::fold(FoldAdaptor adaptor) {
  auto lhs = dyn_cast_or_null<IntegerAttr>(adaptor.getLhs());
  auto rhs = dyn_cast_or_null<IntegerAttr>(adaptor.getRhs());
  if (lhs && lhs.getValue().isZero())
    return getRhs();
  if (rhs && rhs.getValue().isZero())
    return getLhs();
  if (!lhs || !rhs)
    return {};
  bool overflow = false;
  APInt sum = lhs.getValue().sadd_ov(rhs.getValue(), overflow);
  if (overflow || sum.isNegative())
    return {};
  return IntegerAttr::get(lhs.getType(), sum);
}

OpFoldResult SimTimeMinOp::fold(FoldAdaptor adaptor) {
  if (getLhs() == getRhs())
    return getLhs();
  auto lhs = dyn_cast_or_null<IntegerAttr>(adaptor.getLhs());
  auto rhs = dyn_cast_or_null<IntegerAttr>(adaptor.getRhs());
  if (lhs && rhs)
    return lhs.getValue().ult(rhs.getValue()) ? lhs : rhs;
  return {};
}

LogicalResult verifyContinuation(Operation *op, ValueRange continuationOperands,
                                 Block *continuation) {
  if (!continuation)
    return op->emitOpError("requires a continuation successor");
  if (continuationOperands.getTypes() != continuation->getArgumentTypes())
    return op->emitOpError(
        "continuation operand types must match successor block arguments");
  auto function = op->getParentOfType<SimFuncOp>();
  if (!function || continuation->getParent() != &function.getBody())
    return op->emitOpError("continuation must be a block in the same function");
  if (continuation == &function.getBody().front())
    return op->emitOpError("continuation must not target the entry block");
  if (auto resume =
          op->template getAttrOfType<EventRegionAttr>("resume_region")) {
    EventRegion region = resume.getValue();
    // IEEE 1800-2023 4.4.2.3: the Inactive (Re-Inactive) region of the home
    // iteration is where `#0` would resume the process.
    EventRegion home = function.getHomeRegion();
    bool inactive =
        (region == EventRegion::Inactive && home == EventRegion::Active) ||
        (region == EventRegion::ReInactive && home == EventRegion::Reactive);
    // IEEE 1800-2023 9.4.2.4, 14.10: Post-Observed names the first iteration
    // of the running process's home region set after the Observed region.
    bool postObserved =
        region == EventRegion::PostObserved &&
        (home == EventRegion::Active || home == EventRegion::Reactive);
    if (!inactive && !postObserved && region != EventRegion::Active &&
        region != EventRegion::Observed && region != EventRegion::ObservedEnd &&
        region != EventRegion::Reactive &&
        region != EventRegion::Postponed)
      return op->emitOpError(
          "resume region must be an executable process home region, the "
          "Inactive region of the process home, Observed end, or Post-Observed");
  }
  return success();
}

template <typename SuspendOp>
static SuccessorOperands makeContinuationSuccessorOperands(SuspendOp op,
                                                           unsigned index) {
  assert(index == 0 && "suspension operations have one successor");
  return SuccessorOperands(op.getContinuationOperandsMutable());
}

SuccessorOperands SimSuspendDelayOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendChangeOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendEdgeOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendEdgeIffOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendAnyOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendClockSetOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendEventOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendEventOrderOp::getSuccessorOperands(unsigned index) {
  assert(index == 0 && "ordered event suspension has one successor");
  return SuccessorOperands(getContinuationOperandsMutable());
}
SuccessorOperands SimSuspendMailboxOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendSemaphoreOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendObserveOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendForeverOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendAwaitOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendJoinOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimSuspendChildrenOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimTaskCallOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands
SimClassVirtualTaskCallOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}
SuccessorOperands SimProcessControlOp::getSuccessorOperands(unsigned index) {
  return makeContinuationSuccessorOperands(*this, index);
}

LogicalResult SimProcessControlOp::verify() {
  auto function = getOperation()->getParentOfType<SimFuncOp>();
  if (!function)
    return emitOpError("must be nested in simulation.func");
  if (function.getEntryKind() == EntryKind::Observer)
    return emitOpError("is not permitted in an observer entry");
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}

LogicalResult SimSuspendDelayOp::verify() {
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}
LogicalResult SimSuspendChangeOp::verify() {
  if (!isa<RefType, NetType, DriverType, ManagedWatchType>(
          getWatched().getType()))
    return emitOpError(
        "watched value must be a ref, net, driver, or managed-watch handle");
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}
LogicalResult SimSuspendEdgeOp::verify() {
  if (!isa<RefType, NetType>(getWatched().getType()))
    return emitOpError("watched value must be a ref or net handle");
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}
LogicalResult SimSuspendEdgeIffOp::verify() {
  if (!isa<RefType, NetType>(getWatched().getType()))
    return emitOpError("watched value must be a ref or net handle");
  if (!isa<RefType, NetType>(getCondition().getType()))
    return emitOpError("condition must be a ref or net handle");
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}
LogicalResult SimSuspendAnyOp::verify() {
  if (getEdges().size() > getNumOperands())
    return emitOpError("edge inventory exceeds the operand inventory");
  if (getWatched().empty())
    return emitOpError("requires at least one watched handle");
  if (getEdges().size() != getWatched().size())
    return emitOpError("requires one edge kind per watched handle");
  for (auto [watched, edge] : llvm::zip(getWatched(), getEdges())) {
    if (!isa<RefType, NetType, DriverType, ManagedWatchType>(watched.getType()))
      return emitOpError(
          "watched values must be ref, net, driver, or managed-watch handles");
    if (isa<ManagedWatchType>(watched.getType()) &&
        edge != static_cast<int32_t>(EdgeKind::Change))
      return emitOpError("managed watches only support change events");
    if (edge < static_cast<int32_t>(EdgeKind::Change) || edge > changeToBits)
      return emitOpError("contains an invalid edge kind");
  }
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}

Operation::operand_range SimSuspendAnyOp::getWatched() {
  return getValues().take_front(
      std::min<size_t>(getEdges().size(), getNumOperands()));
}

Operation::operand_range SimSuspendAnyOp::getContinuationOperands() {
  return getValues().drop_front(
      std::min<size_t>(getEdges().size(), getNumOperands()));
}

MutableOperandRange SimSuspendAnyOp::getContinuationOperandsMutable() {
  unsigned watchedCount = std::min<size_t>(getEdges().size(), getNumOperands());
  return MutableOperandRange(getOperation(), watchedCount,
                             getNumOperands() - watchedCount);
}

Operation::operand_range SimSuspendClockSetOp::getPrimaries() {
  size_t count = std::min<size_t>(getEdges().size(), getNumOperands());
  return getValues().take_front(count);
}

Operation::operand_range SimSuspendClockSetOp::getConditions() {
  size_t primaryCount = std::min<size_t>(getEdges().size(), getNumOperands());
  size_t count = getConditionCountAttr().getValue().isNegative()
                     ? 0
                     : std::min<uint64_t>(getConditionCount(),
                                          getNumOperands() - primaryCount);
  return getValues().slice(primaryCount, count);
}

Operation::operand_range SimSuspendClockSetOp::getContinuationOperands() {
  size_t primaryCount = std::min<size_t>(getEdges().size(), getNumOperands());
  size_t conditionCount =
      getConditionCountAttr().getValue().isNegative()
          ? 0
          : std::min<uint64_t>(getConditionCount(),
                               getNumOperands() - primaryCount);
  return getValues().drop_front(primaryCount + conditionCount);
}

MutableOperandRange SimSuspendClockSetOp::getContinuationOperandsMutable() {
  size_t primaryCount = std::min<size_t>(getEdges().size(), getNumOperands());
  size_t conditionCount =
      getConditionCountAttr().getValue().isNegative()
          ? 0
          : std::min<uint64_t>(getConditionCount(),
                               getNumOperands() - primaryCount);
  size_t begin = primaryCount + conditionCount;
  return MutableOperandRange(getOperation(), begin, getNumOperands() - begin);
}

LogicalResult SimSuspendClockSetOp::verify() {
  if (getConditionCountAttr().getValue().isNegative())
    return emitOpError("condition count must be nonnegative");
  if (getPrimaries().empty() || getPrimaries().size() > 64)
    return emitOpError("requires between one and 64 clock primaries");
  if (getConditions().size() != static_cast<uint64_t>(getConditionCount()))
    return emitOpError("condition count exceeds the operand inventory");
  auto conditionPredicates =
      (*this)->getAttrOfType<DenseI32ArrayAttr>("condition_predicates");
  if (conditionPredicates &&
      static_cast<size_t>(conditionPredicates.size()) != getConditions().size())
    return emitOpError("requires one predicate per clock condition");
  if (getEdges().size() != getPrimaries().size() ||
      getConditionIndices().size() != getPrimaries().size())
    return emitOpError("requires one edge and condition index per primary");
  if (!getOccurrenceSiteAttr().getValue().isStrictlyPositive() ||
      getOccurrenceSite() > UINT32_MAX)
    return emitOpError("requires a positive 32-bit occurrence site");
  SmallVector<bool> usedConditions(getConditions().size(), false);
  int32_t nextCondition = 0;
  for (auto [primary, edge, conditionIndex] :
       llvm::zip_equal(getPrimaries(), getEdges(), getConditionIndices())) {
    if (!isa<RefType, NetType, DriverType>(primary.getType()))
      return emitOpError("clock primaries must be direct signal handles");
    bool standardEdge = edge >= static_cast<int32_t>(EdgeKind::Change) &&
                        edge <= static_cast<int32_t>(EdgeKind::Both);
    bool customEdge = (edge & ~0x3f) == 0x100 && (edge & 0x3f) != 0;
    if (!standardEdge && !customEdge)
      return emitOpError("contains an invalid edge kind");
    if (conditionIndex < -1 ||
        (conditionIndex >= 0 &&
         static_cast<uint64_t>(conditionIndex) >= getConditions().size()))
      return emitOpError("contains an invalid condition index");
    if (conditionIndex >= 0) {
      if (conditionIndex != nextCondition++)
        return emitOpError(
            "condition indices must be in canonical ascending order");
      if (usedConditions[conditionIndex])
        return emitOpError("a condition may belong to only one clock");
      usedConditions[conditionIndex] = true;
    }
  }
  for (Value condition : getConditions()) {
    if (isa<RefType, NetType, DriverType>(condition.getType()))
      continue;
    auto observer = dyn_cast<ObserverType>(condition.getType());
    if (!observer || getPackedWidth(observer.getResultType()) != 1)
      return emitOpError(
          "clock conditions must be direct signal handles or one-bit "
          "observer tokens");
    if (!condition.getDefiningOp<SimObserverBindOp>())
      return emitOpError("clock condition observer must be produced by "
                         "observer.bind");
  }
  if (conditionPredicates)
    for (int32_t predicate : conditionPredicates.asArrayRef())
      if (predicate < 0 || predicate > 9)
        return emitOpError("contains an invalid clock condition predicate");
  if (llvm::is_contained(usedConditions, false))
    return emitOpError("contains an unreferenced condition handle");
  auto function = (*this)->getParentOfType<SimFuncOp>();
  if (getRepeatEventAttr()) {
    if (getSlotFinalAttr() || getResumeRegionAttr() || !getConditions().empty())
      return emitOpError("a repeat event count resumes in its process's home "
                         "region and has no conditions");
    return verifyContinuation(*this, getContinuationOperands(),
                              getContinuation());
  }
  bool assertionCoordinator =
      function &&
      sim::has<sim::metadata::MulticlockSequenceCoordinator>(function) &&
      function.getHomeRegion() == EventRegion::Observed;
  bool timingCheckCoordinator =
      function && sim::has<sim::metadata::TimingCheckCoordinator>(function) &&
      function.getHomeRegion() == EventRegion::Observed;
  if (getSlotFinalAttr() && !timingCheckCoordinator)
    return emitOpError("slot_final is reserved for a timing-check coordinator");
  if (!function || (!assertionCoordinator && !timingCheckCoordinator) ||
      SymbolTable::getSymbolVisibility(function) !=
          SymbolTable::Visibility::Private ||
      (function.getEntryKind() != EntryKind::Always &&
       !(assertionCoordinator &&
         function.getEntryKind() == EntryKind::Initial)) ||
      function.getDomain() != ExecutionDomain::Design)
    return emitOpError(
        "requires a private design-domain assertion or timing-check "
        "coordinator");
  unsigned clockWaits = 0;
  function.walk([&](SimSuspendClockSetOp) { ++clockWaits; });
  if (clockWaits != 1)
    return emitOpError("coordinator must contain exactly one clock-set wait");
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}

LogicalResult SimClockOccurrenceConsumeOp::verify() {
  if (!getOccurrenceSiteAttr().getValue().isStrictlyPositive() ||
      getOccurrenceSite() > UINT32_MAX)
    return emitOpError("requires a positive 32-bit occurrence site");
  auto function = getOperation()->getParentOfType<SimFuncOp>();
  if (!function)
    return emitOpError("must be nested in simulation.func");
  return success();
}
LogicalResult SimNoChangeUpdateOp::verify() {
  if (!getOccurrenceSiteAttr().getValue().isStrictlyPositive() ||
      getOccurrenceSite() > UINT32_MAX)
    return emitOpError("requires a positive 32-bit occurrence site");
  if (!getOperation()->getParentOfType<SimFuncOp>())
    return emitOpError("must be nested in simulation.func");
  return success();
}
LogicalResult SimSuspendEventOp::verify() {
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}
Operation::operand_range SimSuspendEventOrderOp::getEvents() {
  return getValues().take_front(
      std::min<size_t>(getEventCount(), getNumOperands()));
}

Operation::operand_range SimSuspendEventOrderOp::getContinuationOperands() {
  return getValues().drop_front(
      std::min<size_t>(getEventCount(), getNumOperands()));
}

MutableOperandRange SimSuspendEventOrderOp::getContinuationOperandsMutable() {
  unsigned eventCount = std::min<size_t>(getEventCount(), getNumOperands());
  return MutableOperandRange(getOperation(), eventCount,
                             getNumOperands() - eventCount);
}

LogicalResult SimSuspendEventOrderOp::verify() {
  if (getEventCount() <= 0)
    return emitOpError("requires at least one event handle");
  if (static_cast<uint64_t>(getEventCount()) > getNumOperands())
    return emitOpError("event inventory exceeds the operand inventory");
  if (llvm::any_of(getEvents(), [](Value event) {
        return !isa<EventType>(event.getType());
      }))
    return emitOpError("ordered values must be event handles");
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}
LogicalResult SimSuspendMailboxOp::verify() {
  if (llvm::none_of(getContinuationOperands(),
                    [&](Value value) { return value == getMailbox(); }))
    return emitOpError("requires the mailbox as a continuation operand to "
                       "preserve its GC root");
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}
LogicalResult SimSuspendSemaphoreOp::verify() {
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}
LogicalResult SimSuspendObserveOp::verify() {
  if (getConditionCountAttr().getValue().isNegative())
    return emitOpError("condition count must be nonnegative");
  if (getPrimaries().empty())
    return emitOpError("requires at least one primary observer");
  if (getConditions().size() != static_cast<uint64_t>(getConditionCount()))
    return emitOpError("condition count exceeds the operand inventory");
  if (getPrimaries().size() != getInitialValues().size() ||
      getPrimaries().size() != getEdges().size() ||
      getPrimaries().size() != getConditionIndices().size())
    return emitOpError(
        "requires one initial value, edge, and condition index per primary");
  for (Value primary : getPrimaries())
    if (!isa<ObserverType>(primary.getType()))
      return emitOpError("primary operands must be observer handles");
  for (Value condition : getConditions())
    if (!isa<ObserverType>(condition.getType()))
      return emitOpError("condition operands must be observer handles");
  SmallVector<bool> usedConditions(getConditions().size(), false);
  for (auto [index, primary, initial, edge, conditionIndex] :
       llvm::enumerate(getPrimaries(), getInitialValues(), getEdges(),
                       getConditionIndices())) {
    auto observer = cast<ObserverType>(primary.getType());
    if (initial.getType() != observer.getResultType())
      return emitOpError() << "initial value #" << index
                           << " does not match its primary observer result";
    if (edge < static_cast<int32_t>(EdgeKind::Change) ||
        edge > static_cast<int32_t>(EdgeKind::Both))
      return emitOpError("contains an invalid edge kind");
    if (conditionIndex < -1 ||
        (conditionIndex >= 0 &&
         static_cast<uint64_t>(conditionIndex) >= getConditions().size()))
      return emitOpError("contains an invalid condition observer index");
    if (conditionIndex >= 0) {
      if (usedConditions[conditionIndex])
        return emitOpError(
            "a condition observer may belong to only one primary clause");
      usedConditions[conditionIndex] = true;
      Type result =
          cast<ObserverType>(getConditions()[conditionIndex].getType())
              .getResultType();
      auto integer = dyn_cast<IntegerType>(result);
      if (!integer || integer.getWidth() != 1)
        return emitOpError("condition observers must return i1");
    }
  }
  if (llvm::is_contained(usedConditions, false))
    return emitOpError("contains an unreferenced condition observer");
  bool concurrentCancel = ::talos::schedule::has<
      ::talos::schedule::Field::ConcurrentCancelLevelTrue>((*this));
  bool concurrentAbort = ::talos::schedule::has<
      ::talos::schedule::Field::ConcurrentAbortLevelTrue>((*this));
  if (concurrentCancel && concurrentAbort)
    return emitOpError(
        "cannot be both a concurrent-cancel and concurrent-abort suspension");
  if (concurrentCancel || concurrentAbort) {
    auto function = (*this)->getParentOfType<SimFuncOp>();
    if (!function || !function->hasAttr("internal") ||
        !(concurrentCancel
              ? ::talos::schedule::has<
                    ::talos::schedule::Field::ConcurrentCancel>(function)
              : ::talos::schedule::has<
                    ::talos::schedule::Field::ConcurrentAbort>(function)) ||
        !::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
            function) ||
        !::talos::schedule::has<::talos::schedule::Field::PrioritySignalResume>(
            function) ||
        function.getEntryKind() != EntryKind::Fork ||
        (function.getHomeRegion() != EventRegion::Reactive &&
         !(concurrentCancel &&
           function.getHomeRegion() == EventRegion::Active)))
      return emitOpError() << "concurrent "
                           << (concurrentCancel ? "cancel" : "abort")
                           << " level-true suspension requires an internal "
                              "detached priority concurrent-"
                           << (concurrentCancel ? "cancel" : "abort")
                           << (concurrentCancel
                                   ? " fork in the active or reactive region"
                                   : " fork in the reactive region");
    if (getPrimaries().size() != 1 || !getConditions().empty() ||
        getConditionIndices().front() != -1 ||
        getEdges().front() != static_cast<int32_t>(EdgeKind::Posedge))
      return emitOpError() << "concurrent "
                           << (concurrentCancel ? "cancel" : "abort")
                           << " level-true suspension requires one i1 truth "
                              "primary with posedge and no condition";
    auto result = dyn_cast<IntegerType>(
        cast<ObserverType>(getPrimaries().front().getType()).getResultType());
    if (!result || result.getWidth() != 1)
      return emitOpError() << "concurrent "
                           << (concurrentCancel ? "cancel" : "abort")
                           << " level-true suspension requires one i1 truth "
                              "primary with posedge and no condition";
  }
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}

Operation::operand_range SimSuspendObserveOp::getPrimaries() {
  size_t count = std::min<size_t>(getEdges().size(), getNumOperands());
  return getValues().take_front(count);
}

Operation::operand_range SimSuspendObserveOp::getInitialValues() {
  size_t primaryCount = std::min<size_t>(getEdges().size(), getNumOperands());
  size_t remaining = getNumOperands() - primaryCount;
  return getValues().slice(primaryCount, std::min(primaryCount, remaining));
}

Operation::operand_range SimSuspendObserveOp::getConditions() {
  size_t primaryCount = std::min<size_t>(getEdges().size(), getNumOperands());
  size_t begin = std::min<size_t>(getNumOperands(), primaryCount * 2);
  size_t count =
      getConditionCountAttr().getValue().isNegative()
          ? 0
          : std::min<uint64_t>(getConditionCount(), getNumOperands() - begin);
  return getValues().slice(begin, count);
}

Operation::operand_range SimSuspendObserveOp::getContinuationOperands() {
  size_t primaryCount = std::min<size_t>(getEdges().size(), getNumOperands());
  size_t begin = std::min<size_t>(getNumOperands(), primaryCount * 2);
  if (!getConditionCountAttr().getValue().isNegative())
    begin += std::min<uint64_t>(getConditionCount(), getNumOperands() - begin);
  return getValues().drop_front(begin);
}

MutableOperandRange SimSuspendObserveOp::getContinuationOperandsMutable() {
  size_t primaryCount = std::min<size_t>(getEdges().size(), getNumOperands());
  size_t begin = std::min<size_t>(getNumOperands(), primaryCount * 2);
  if (!getConditionCountAttr().getValue().isNegative())
    begin += std::min<uint64_t>(getConditionCount(), getNumOperands() - begin);
  return MutableOperandRange(getOperation(), begin, getNumOperands() - begin);
}
LogicalResult SimSuspendForeverOp::verify() {
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}
LogicalResult SimSuspendAwaitOp::verify() {
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}
LogicalResult SimSuspendJoinOp::verify() {
  if (getProcessCountAttr().getValue().isNegative() || getProcessCount() == 0)
    return emitOpError("requires at least one child process");
  if (static_cast<uint64_t>(getProcessCount()) > getNumOperands())
    return emitOpError("process count exceeds the operand inventory");
  for (Value process : getProcesses())
    if (!isa<ProcessType>(process.getType()))
      return emitOpError("process prefix must contain only process handles");
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}

LogicalResult SimSuspendChildrenOp::verify() {
  auto function = getOperation()->getParentOfType<SimFuncOp>();
  if (!function)
    return emitOpError("must be nested in simulation.func");
  if (function.getEntryKind() == EntryKind::Function)
    return emitOpError("is not permitted in a zero-time function entry");
  return verifyContinuation(*this, getContinuationOperands(),
                            getContinuation());
}

Operation::operand_range SimSuspendJoinOp::getProcesses() {
  size_t count = getProcessCountAttr().getValue().isNegative()
                     ? 0
                     : std::min<uint64_t>(getProcessCount(), getNumOperands());
  return getValues().take_front(count);
}

Operation::operand_range SimSuspendJoinOp::getContinuationOperands() {
  size_t count = getProcessCountAttr().getValue().isNegative()
                     ? 0
                     : std::min<uint64_t>(getProcessCount(), getNumOperands());
  return getValues().drop_front(count);
}

MutableOperandRange SimSuspendJoinOp::getContinuationOperandsMutable() {
  unsigned count =
      getProcessCountAttr().getValue().isNegative()
          ? 0
          : std::min<uint64_t>(getProcessCount(), getNumOperands());
  return MutableOperandRange(getOperation(), count, getNumOperands() - count);
}

static LogicalResult verifyOutputItems(Operation *operation, ValueRange items,
                                       ArrayRef<int32_t> itemFlags, Radix radix,
                                       IntegerAttr timeMultiplier,
                                       bool allowDesignatedFormat) {
  if (!symbolizeRadix(static_cast<uint32_t>(radix)))
    return operation->emitOpError("default radix must be 2, 8, 10, or 16");
  if (timeMultiplier && !timeMultiplier.getValue().isStrictlyPositive())
    return operation->emitOpError("time multiplier must be positive");
  unsigned itemIndex = 0;
  for (auto [logicalIndex, flags] : llvm::enumerate(itemFlags)) {
    if ((flags & TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT) != 0 &&
        (!allowDesignatedFormat || logicalIndex != 0))
      return operation->emitOpError(
          "designated format must be the first string output-format item");
    if ((flags & TALOS_RT_OUTPUT_ITEM_OMITTED) != 0) {
      if (flags != TALOS_RT_OUTPUT_ITEM_OMITTED)
        return operation->emitOpError(
            "omitted display items cannot carry other flags");
      continue;
    }
    if (itemIndex == items.size())
      return operation->emitOpError("item flags require more display operands");
    Value item = items[itemIndex++];
    if ((flags & TALOS_RT_OUTPUT_ITEM_ENUM) != 0 &&
        (flags & TALOS_RT_OUTPUT_ITEM_CONTAINER) != 0) {
      if ((flags & ~TALOS_RT_OUTPUT_ITEM_SIGNED) !=
          (TALOS_RT_OUTPUT_ITEM_ENUM | TALOS_RT_OUTPUT_ITEM_CONTAINER))
        return operation->emitOpError("container display items with the enum "
                                      "flag may only also carry the "
                                      "signed flag");
      if (!isa<DynamicArrayType, QueueType, AssocArrayType>(item.getType()) ||
          itemIndex == items.size() ||
          !isa<StringType>(items[itemIndex++].getType()))
        return operation->emitOpError("container display items with the enum "
                                      "flag require a container and "
                                      "a pattern string");
      continue;
    }
    if ((flags & TALOS_RT_OUTPUT_ITEM_ENUM) != 0) {
      bool net = (flags & TALOS_RT_OUTPUT_ITEM_NET) != 0;
      if ((flags & ~(TALOS_RT_OUTPUT_ITEM_SIGNED | TALOS_RT_OUTPUT_ITEM_NET)) !=
          TALOS_RT_OUTPUT_ITEM_ENUM)
        return operation->emitOpError(
            "enum display items may only also carry the signed and net flags");
      if (!isa<IntegerType, LogicType>(item.getType()) ||
          itemIndex == items.size() ||
          !isa<StringType>(items[itemIndex].getType()))
        return operation->emitOpError(
            "enum display items require a packed value and mnemonic string");
      ++itemIndex;
      if (net && (itemIndex == items.size() ||
                  !isa<NetType>(items[itemIndex++].getType())))
        return operation->emitOpError(
            "enum display items with the net flag require a net handle");
      continue;
    }
    if ((flags & TALOS_RT_OUTPUT_ITEM_NET) != 0) {
      if (flags != TALOS_RT_OUTPUT_ITEM_NET &&
          flags != (TALOS_RT_OUTPUT_ITEM_NET | TALOS_RT_OUTPUT_ITEM_SIGNED))
        return operation->emitOpError(
            "net display items may only also carry the signed flag");
      if (!isa<IntegerType, LogicType>(item.getType()) ||
          itemIndex == items.size() ||
          !isa<NetType>(items[itemIndex].getType()))
        return operation->emitOpError(
            "net display items require a packed value and net handle");
      ++itemIndex;
      continue;
    }
    if ((flags & TALOS_RT_OUTPUT_ITEM_RAW_AGGREGATE) != 0) {
      if (flags != TALOS_RT_OUTPUT_ITEM_RAW_AGGREGATE)
        return operation->emitOpError(
            "raw aggregate display items cannot carry other flags");
      if (!isa<StringType>(item.getType()) || itemIndex + 1 >= items.size() ||
          !isa<StringType>(items[itemIndex].getType()) ||
          !isa<StringType>(items[itemIndex + 1].getType()))
        return operation->emitOpError(
            "raw aggregate display items require pattern, two-state, and "
            "four-state strings");
      itemIndex += 2;
      continue;
    }
    if (!isa<BytesType, StringType, DynamicArrayType, QueueType, AssocArrayType,
             ClassHandleType, VirtualInterfaceType, ProcessType, IntegerType,
             LogicType>(item.getType()) &&
        !item.getType().isF64() &&
        !(isa<BoxType>(item.getType()) &&
          (flags & TALOS_RT_OUTPUT_ITEM_CONTAINER) != 0))
      return operation->emitOpError(
          "items must be literal bytes, packed integers, or f64 reals; "
          "managed strings, containers, class handles, and virtual-interface "
          "and process handles are also accepted");
    if ((flags & ~TALOS_RT_OUTPUT_ITEM_ALL) != 0)
      return operation->emitOpError(
          "display item flags contain an unknown bit");
    if ((flags & TALOS_RT_OUTPUT_ITEM_CONTAINER) != 0 &&
        !isa<DynamicArrayType, QueueType, AssocArrayType, BoxType>(
            item.getType()))
      return operation->emitOpError(
          "container display flags require a container operand");
    if ((flags & TALOS_RT_OUTPUT_ITEM_CLASS) != 0 &&
        !isa<ClassHandleType>(item.getType()))
      return operation->emitOpError(
          "class-handle display flags require a class-handle operand");
    if ((flags & TALOS_RT_OUTPUT_ITEM_VIRTUAL_INTERFACE) != 0 &&
        !isa<VirtualInterfaceType>(item.getType()))
      return operation->emitOpError(
          "virtual-interface display flags require a virtual-interface "
          "operand");
    if ((flags & TALOS_RT_OUTPUT_ITEM_PROCESS) != 0 &&
        !isa<ProcessType>(item.getType()))
      return operation->emitOpError(
          "process display flags require a process-handle operand");
    if ((flags & TALOS_RT_OUTPUT_ITEM_REAL) != 0 && !item.getType().isF64())
      return operation->emitOpError(
          "real display items must have f64 operands");
    if ((flags & TALOS_RT_OUTPUT_ITEM_REAL) == 0 && item.getType().isF64())
      return operation->emitOpError("f64 display operands must be marked real");
    if ((flags & TALOS_RT_OUTPUT_ITEM_REAL_TIME) != 0 &&
        (flags & TALOS_RT_OUTPUT_ITEM_REAL) == 0)
      return operation->emitOpError(
          "realtime display items must also be marked real");
    if ((flags & (TALOS_RT_OUTPUT_ITEM_REAL | TALOS_RT_OUTPUT_ITEM_SIGNED)) ==
        (TALOS_RT_OUTPUT_ITEM_REAL | TALOS_RT_OUTPUT_ITEM_SIGNED))
      return operation->emitOpError(
          "real display items cannot be marked signed");
    if (isa<BytesType>(item.getType()) && flags == TALOS_RT_OUTPUT_ITEM_SIGNED)
      return operation->emitOpError("literal byte items cannot be signed");
    if (isa<BytesType>(item.getType()) && flags != 0 &&
        (!allowDesignatedFormat ||
         flags != TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT))
      return operation->emitOpError(
          "only a string output-format literal may carry the designated "
          "format flag");
    if (isa<StringType>(item.getType())) {
      if (flags != TALOS_RT_OUTPUT_ITEM_STRING &&
          flags != (TALOS_RT_OUTPUT_ITEM_STRING |
                    TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT) &&
          flags != (TALOS_RT_OUTPUT_ITEM_STRING |
                    TALOS_RT_OUTPUT_ITEM_STRING_LITERAL) &&
          flags != (TALOS_RT_OUTPUT_ITEM_STRING | TALOS_RT_OUTPUT_ITEM_PATTERN))
        return operation->emitOpError(
            "managed string items require the string flag and may also carry "
            "the format, literal or pattern flag");
    } else if (isa<DynamicArrayType, QueueType, AssocArrayType, BoxType>(
                   item.getType())) {
      if ((flags &
           ~(TALOS_RT_OUTPUT_ITEM_SIGNED | TALOS_RT_OUTPUT_ITEM_PATTERN)) !=
          TALOS_RT_OUTPUT_ITEM_CONTAINER)
        return operation->emitOpError(
            "managed container items require the container flag and may also "
            "carry the signed flag");
    } else if (isa<ClassHandleType>(item.getType())) {
      if (flags != TALOS_RT_OUTPUT_ITEM_CLASS)
        return operation->emitOpError(
            "class-handle items require only the class-handle flag");
    } else if (isa<VirtualInterfaceType>(item.getType())) {
      if (flags != TALOS_RT_OUTPUT_ITEM_VIRTUAL_INTERFACE)
        return operation->emitOpError(
            "virtual-interface items require only the virtual-interface "
            "flag");
    } else if (isa<ProcessType>(item.getType())) {
      if (flags != TALOS_RT_OUTPUT_ITEM_PROCESS)
        return operation->emitOpError(
            "process-handle items require only the process flag");
    } else if (item.getType().isF64()) {
      if (flags != TALOS_RT_OUTPUT_ITEM_REAL &&
          flags != (TALOS_RT_OUTPUT_ITEM_REAL | TALOS_RT_OUTPUT_ITEM_REAL_TIME))
        return operation->emitOpError(
            "f64 items require the real flag and may carry the realtime flag");
    } else if (!isa<BytesType>(item.getType()) && flags != 0 &&
               flags != TALOS_RT_OUTPUT_ITEM_SIGNED) {
      return operation->emitOpError(
          "packed integer items may only carry the signed flag");
    }
  }
  if (itemIndex != items.size())
    return operation->emitOpError("requires one flag entry per display item");
  return success();
}

void SimMonitorControlOp::getEffects(
    SmallVectorImpl<MemoryEffects::EffectInstance> &effects) {
  // $monitoroff just disables reporting. $monitoron also evaluates the
  // current argument list, which can call arbitrary code (21.2.3).
  effects.emplace_back(MemoryEffects::Write::get(), SchedulerResource::get());
  if (!getEnabled())
    return;
  effects.emplace_back(MemoryEffects::Read::get(), SchedulerResource::get());
  SideEffects::Resource *resources[] = {
      StorageResource::get(),  NetResource::get(),     ProcessResource::get(),
      HeapResource::get(),     IOResource::get(),      RNGResource::get(),
      CoverageResource::get(), ExternalResource::get()};
  for (auto *resource : resources) {
    effects.emplace_back(MemoryEffects::Read::get(), resource);
    effects.emplace_back(MemoryEffects::Write::get(), resource);
  }
}

LogicalResult SimDisplayOp::verify() {
  return verifyOutputItems(*this, getItems(), getItemFlags(), getDefaultRadix(),
                           getTimeMultiplierAttr(), false);
}

LogicalResult SimStringOutputFormatOp::verify() {
  return verifyOutputItems(*this, getItems(), getItemFlags(), getDefaultRadix(),
                           getTimeMultiplierAttr(), true);
}

namespace {

/// Appends the argument-consuming conversion letters of literal `format` to
/// `pending`, matching runtime `formatSequence` (IEEE 1800-2023 21.2.1).
/// Returns false if an invalid conversion stops formatting early.
bool parseLiteralFormatConversions(StringRef format,
                                   SmallVectorImpl<char> &pending) {
  auto skipUnsigned = [&](size_t &pos) -> bool {
    uint64_t value = 0;
    size_t start = pos;
    while (pos < format.size() && format[pos] >= '0' && format[pos] <= '9') {
      value = value * 10 + static_cast<unsigned>(format[pos] - '0');
      if (value > std::numeric_limits<uint32_t>::max())
        return false;
      ++pos;
    }
    return pos != start;
  };
  for (size_t pos = 0; pos < format.size();) {
    pos = format.find('%', pos);
    if (pos == StringRef::npos)
      return true;
    ++pos;
    if (pos < format.size() && format[pos] == '%') {
      ++pos;
      continue;
    }
    bool left = false;
    bool zero = false;
    while (pos < format.size()) {
      if (format[pos] == '-' && !left) {
        left = true;
        ++pos;
      } else if (format[pos] == '0' && !zero) {
        zero = true;
        ++pos;
      } else {
        break;
      }
    }
    bool width = false;
    if (pos < format.size() && format[pos] >= '0' && format[pos] <= '9') {
      if (!skipUnsigned(pos))
        return false;
      width = true;
    }
    bool precision = false;
    if (pos < format.size() && format[pos] == '.') {
      ++pos;
      precision = true;
      if (pos < format.size() && format[pos] >= '0' && format[pos] <= '9' &&
          !skipUnsigned(pos))
        return false;
    }
    if (pos == format.size())
      return false;
    char spec = llvm::toLower(format[pos++]);
    bool integer =
        spec == 'b' || spec == 'o' || spec == 'd' || spec == 'h' || spec == 'x';
    bool floating = spec == 'e' || spec == 'f' || spec == 'g';
    bool widthAllowed = integer || floating || spec == 's' || spec == 't';
    bool nonConsuming = spec == 'm' || spec == 'l';
    bool recognized = widthAllowed || nonConsuming || spec == 'c' ||
                      spec == 'v' || spec == 'u' || spec == 'z' || spec == 'p';
    if (!recognized || ((width || left) && !widthAllowed && spec != 'p') ||
        (precision && !floating))
      return false;
    if (!nonConsuming)
      pending.push_back(spec);
  }
  return true;
}

} // namespace

OutputStrengthReads collectOutputStrengthReads(ValueRange items,
                                               ArrayRef<int32_t> itemFlags) {
  OutputStrengthReads result;
  SmallVector<char, 8> pending;
  size_t nextPending = 0;
  bool stopAfterPending = false;
  unsigned itemIndex = 0;
  for (unsigned flagIndex = 0, flagCount = itemFlags.size();
       flagIndex != flagCount; ++flagIndex) {
    int32_t flags = itemFlags[flagIndex];
    const unsigned operands = talos_rt_output_item_operands(flags);
    if (operands > items.size() - itemIndex) {
      result.dynamicStrength = true;
      return result;
    }
    if (nextPending < pending.size()) {
      // Consumed as data by an active conversion, never a new format string
      // (IEEE 1800-2023 21.2.1, 21.3.3).
      char spec = pending[nextPending++];
      if (spec == 'v' && (flags & TALOS_RT_OUTPUT_ITEM_NET) != 0 &&
          operands != 0) {
        Value net = items[itemIndex + operands - 1];
        if (isa<NetType>(net.getType()))
          result.staticNets.emplace_back(flagIndex, net);
      }
      itemIndex += operands;
      if (stopAfterPending && nextPending == pending.size())
        break;
      continue;
    }
    if (stopAfterPending)
      break;
    if (operands == 0)
      continue;
    Value first = items[itemIndex];
    if (operands == 1 && isa<StringType>(first.getType()) &&
        (flags & TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT) != 0) {
      // Dynamic format: runtime reports strength only when `%v` executes.
      for (unsigned rem = flagIndex + 1; rem != flagCount; ++rem)
        if ((itemFlags[rem] & TALOS_RT_OUTPUT_ITEM_NET) != 0) {
          result.dynamicStrength = true;
          break;
        }
      return result;
    }
    if (operands == 1 && isa<BytesType>(first.getType())) {
      pending.clear();
      nextPending = 0;
      if (auto constant = first.getDefiningOp<SimBytesConstantOp>()) {
        stopAfterPending =
            !parseLiteralFormatConversions(constant.getValue(), pending);
        itemIndex += operands;
        continue;
      }
      // Unknown literal format: any remaining net item may be read with `%v`.
      itemIndex += operands;
      for (unsigned rem = flagIndex + 1; rem != flagCount; ++rem) {
        const unsigned remOperands =
            talos_rt_output_item_operands(itemFlags[rem]);
        if (remOperands > items.size() - itemIndex) {
          result.dynamicStrength = true;
          return result;
        }
        if ((itemFlags[rem] & TALOS_RT_OUTPUT_ITEM_NET) != 0 &&
            remOperands != 0) {
          Value net = items[itemIndex + remOperands - 1];
          if (isa<NetType>(net.getType()))
            result.staticNets.emplace_back(rem, net);
        }
        itemIndex += remOperands;
      }
      return result;
    }
    itemIndex += operands;
  }
  return result;
}

static LogicalResult verifyPackedFileResult(Operation *operation, Type type) {
  auto integer = dyn_cast<IntegerType>(type);
  if (!integer || integer.getWidth() == 0)
    return operation->emitOpError(
        "packed data result must be a nonzero-width integer");
  return success();
}

LogicalResult SimFileGetlineOp::verify() {
  return verifyPackedFileResult(*this, getData().getType());
}

LogicalResult SimFileReadPackedOp::verify() {
  return verifyPackedFileResult(*this, getData().getType());
}

LogicalResult SimFileReadMemTokenOp::verify() {
  if (getData().getType().getWidth() == 0)
    return emitOpError("data must have nonzero width");
  if (getRadix() != Radix::Binary && getRadix() != Radix::Hex)
    return emitOpError("radix must be 2 or 16");
  return success();
}

} // namespace talos::sim
