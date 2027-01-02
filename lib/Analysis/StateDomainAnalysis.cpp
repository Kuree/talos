//===- StateDomainAnalysis.cpp - Whole-value X/Z analysis ----------------===//

#include "talos/Analysis/StateDomainAnalysis.h"
#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/GuardedCover.h"
#include "talos/Analysis/LogicBitAnalysis.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SymbolUses.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Interfaces/LogicTransferInterface.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Threading.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/EquivalenceClasses.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/TypeSwitch.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <set>
#include <tuple>

#include <deque>
#include <numeric>
using namespace mlir;

namespace talos {
namespace {

using RootKey = std::pair<unsigned, uint64_t>;
using RootSet = DenseSet<RootKey>;

RootKey getRootKey(schedule::ComputeResourceKind resource,
                   uint64_t descriptor) {
  return {static_cast<unsigned>(resource), descriptor};
}

/// The reads that a solve may take as known: all of some roots, or the listed
/// operations alone.
struct KnownReads {
  RootSet roots;
  DenseSet<Operation *> operations;
};

bool isGuardableRoot(Type type) {
  std::optional<uint64_t> width = sim::getProvenanceSpan(type);
  return hasUnknownPlane(type) && width && *width <= maximumGuardedRootBits;
}

/// Every four-state root a guarded proof may assume known.
RootSet collectGuardableRoots(sim::SimDesignOp design) {
  RootSet roots;
  for (Operation &operation : design.getBody().front()) {
    if (auto storage = dyn_cast<sim::SimStorageDeclOp>(operation)) {
      if (isGuardableRoot(storage.getType()))
        roots.insert(getRootKey(schedule::ComputeResourceKind::Storage,
                                storage.getId()));
    } else if (auto net = dyn_cast<sim::SimNetDeclOp>(operation)) {
      if (isGuardableRoot(net.getType()))
        roots.insert(
            getRootKey(schedule::ComputeResourceKind::Net, net.getId()));
    }
  }
  return roots;
}

constexpr StateDomainFact bottomFact() {
  return {StateDomain::Bottom, StateDomainReason::Unresolved};
}

constexpr StateDomainFact twoState(StateDomainReason reason) {
  return {StateDomain::TwoState, reason};
}

constexpr StateDomainFact mayFourState(StateDomainReason reason) {
  return {StateDomain::MayFourState, reason};
}

/// Count all references to a symbol on one operation.  A direct invocation is
/// only a closed-world use when its canonical callee attribute is the sole
/// reference; an additional reference can represent an address-taken or other
/// opaque use that the invocation index does not model.
unsigned countSymbolReferences(Operation *operation, SymbolRefAttr reference) {
  unsigned count = 0;
  for (NamedAttribute named : operation->getAttrs())
    named.getValue().walk([&](SymbolRefAttr candidate) {
      if (candidate == reference)
        ++count;
    });
  return count;
}

/// Join facts arriving along alternative control-flow or invocation edges.
/// Bottom means that an edge has not contributed information yet, so it is the
/// identity for this join.
StateDomainFact joinAlternatives(StateDomainFact lhs, StateDomainFact rhs,
                                 StateDomainReason reason) {
  if (static_cast<unsigned>(rhs.domain) > static_cast<unsigned>(lhs.domain))
    return {rhs.domain, reason};
  return lhs;
}

/// Combine dependencies of one transfer. Unlike a control-flow join, every
/// operand must be resolved before a normal operation result can be resolved.
StateDomainFact
combineValues(ValueRange operands,
              llvm::function_ref<StateDomainFact(Value)> operandFact,
              StateDomainReason reason) {
  bool sawLogic = false;
  bool sawBottom = false;
  for (Value operand : operands) {
    if (!hasUnknownPlane(operand.getType()))
      continue;
    sawLogic = true;
    StateDomainFact fact = operandFact(operand);
    if (fact.domain == StateDomain::MayFourState)
      return mayFourState(reason);
    if (fact.domain == StateDomain::Bottom)
      sawBottom = true;
  }
  if (!sawLogic)
    return twoState(reason);
  return sawBottom ? bottomFact() : twoState(reason);
}

StateDomainFact
combineOperands(Operation *op,
                llvm::function_ref<StateDomainFact(Value)> operandFact,
                StateDomainReason reason) {
  return combineValues(op->getOperands(), operandFact, reason);
}

bool updateFact(DenseMap<Value, StateDomainFact> &facts, Value value,
                StateDomainFact next) {
  StateDomainFact &current =
      facts.try_emplace(value, bottomFact()).first->second;
  if (static_cast<unsigned>(next.domain) <=
      static_cast<unsigned>(current.domain))
    return false;
  current = next;
  return true;
}

bool updateBoundary(StateDomainFact &current, StateDomainFact contribution,
                    StateDomainReason reason) {
  StateDomainFact next = joinAlternatives(current, contribution, reason);
  if (next.domain == current.domain)
    return false;
  current = next;
  return true;
}

bool isSuspensionTerminator(Operation *op) { return sim::isSuspensionOp(op); }

} // namespace

std::optional<APInt> getConstantInteger(Value value) {
  Attribute attribute;
  if (matchPattern(value, m_Constant(&attribute))) {
    if (auto integer = dyn_cast<IntegerAttr>(attribute))
      return integer.getValue();
    if (auto planes = dyn_cast<ArrayAttr>(attribute);
        planes && planes.size() == 2) {
      auto valuePlane = dyn_cast<IntegerAttr>(planes[0]);
      auto unknownPlane = dyn_cast<IntegerAttr>(planes[1]);
      if (valuePlane && unknownPlane && unknownPlane.getValue().isZero())
        return valuePlane.getValue();
    }
    return std::nullopt;
  }
  if (auto fromBits = value.getDefiningOp<sim::SimLogicFromBitsOp>())
    return getConstantInteger(fromBits.getInput());
  return std::nullopt;
}

bool isKnownZero(Value value) {
  std::optional<APInt> constant = getConstantInteger(value);
  return constant && constant->isZero();
}

bool isKnownAllOnes(Value value) {
  std::optional<APInt> constant = getConstantInteger(value);
  return constant && constant->isAllOnes();
}

bool isKnownNonzero(Value value) {
  std::optional<APInt> constant = getConstantInteger(value);
  return constant && !constant->isZero();
}

namespace {

StateDomainFact transferOperation(
    Operation *op, const DenseMap<Value, StateDomainFact> &facts,
    const analysis::HandleFacts &provenance,
    const DenseMap<Value, analysis::HandleCertificate> &certificates,
    const KnownReads &knownReads) {
  auto operandFact = [&](Value operand) {
    auto found = facts.find(operand);
    return found == facts.end()
               ? mayFourState(StateDomainReason::UnsupportedProducer)
               : found->second;
  };
  // A dynamic load reads its root only through a valid selection; otherwise
  // it yields the element default (IEEE 1800-2023 7.4.5, 11.5.1). Selections
  // that are valid for every known value of their selectors are valid
  // whenever this solve proves those selectors two-state.
  StateDomain selection = StateDomain::TwoState;
  if (auto load = dyn_cast<sim::SimRefLoadOp>(op)) {
    auto root = provenance.find(load.getReference());
    if (root != provenance.end() && root->second.dynamic) {
      auto certificate = certificates.find(load.getReference());
      selection =
          certificate == certificates.end() ||
                  !certificate->second.inBoundsIfKnown
              ? StateDomain::MayFourState
              : combineValues(certificate->second.knownSelectors, operandFact,
                              StateDomainReason::DynamicExtractIndex)
                    .domain;
    }
    if (selection == StateDomain::Bottom)
      return bottomFact();
  }
  auto isKnownRead = [&](Operation *read) {
    if (knownReads.operations.contains(read))
      return selection == StateDomain::TwoState;
    Value handle;
    if (auto load = dyn_cast<sim::SimRefLoadOp>(read))
      handle = load.getReference();
    else
      handle = cast<sim::SimNetReadOp>(read).getNet();
    auto root = provenance.find(handle);
    if (root == provenance.end() || !root->second.descriptor ||
        selection != StateDomain::TwoState)
      return false;
    return knownReads.roots.contains(
        getRootKey(root->second.resource, *root->second.descriptor));
  };
  return transferStateDomain(op, operandFact, isKnownRead,
                             isConstantInRangeSelection);
}
} // namespace

/// Approximate instructions of the unknown-plane expansion of `op` in
/// SimulationToStandard, which a two-state copy no longer executes.
unsigned getUnknownPlaneWork(Operation *op) {
  if (auto binary = dyn_cast<sim::SimLogicBinaryOp>(op)) {
    switch (binary.getKind()) {
    case sim::BinaryKind::And:
    case sim::BinaryKind::Or:
      return 9; // known-bit dominance on both operands (about 12 ops for AND, 8 for OR)
    case sim::BinaryKind::Xor:
    case sim::BinaryKind::Xnor:
      return 3;
    default:
      return 5; // any-unknown test and X selection
    }
  }
  if (auto compare = dyn_cast<sim::SimLogicCompareOp>(op))
    return compare.getKind() == sim::CompareKind::CaseEq ||
                   compare.getKind() == sim::CompareKind::CaseNe
               ? 2
               : 5;
  if (auto shift = dyn_cast<sim::SimLogicShiftOp>(op))
    return isa_and_nonnull<arith::ConstantOp>(shift.getAmount().getDefiningOp())
               ? 1
               : 5;
  return llvm::TypeSwitch<Operation *, unsigned>(op)
      .Case<sim::SimLogicMuxOp, sim::SimLogicBitwiseMuxOp>(
          [](auto) { return 8; })
      .Case<sim::SimLogicLogicalOp, sim::SimLogicPowerOp>(
          [](auto) { return 5; })
      .Case<sim::SimLogicReductionOp>([](auto) { return 4; })
      .Case<sim::SimLogicIsTrueOp, sim::SimLogicDynExtractOp,
            sim::SimLogicDynInsertOp, sim::SimArrayDynExtractOp,
            sim::SimArrayDynInsertOp>([](auto) { return 3; })
      .Case<sim::SimLogicUnaryOp>([](auto) { return 2; })
      .Case<sim::SimLogicConstantOp, sim::SimLogicFromBitsOp,
            sim::SimLogicToBitsOp, sim::SimPackedFlattenOp,
            sim::SimPackedUnflattenOp, sim::SimRefLoadOp, sim::SimNetReadOp,
            sim::SimRefStoreOp>([](auto) { return 0; })
      .Default([](Operation *) { return 1; });
}

bool hasUnknownPlane(Type type) { return sim::containsFourStateLeaf(type); }

bool isConstantInRangeSelection(Operation *op) {
  if (auto extract = dyn_cast<sim::SimLogicDynExtractOp>(op)) {
    std::optional<APInt> index = getConstantInteger(extract.getLowBit());
    if (!index || index->isNegative() || index->getActiveBits() > 64)
      return false;
    uint64_t low = index->getZExtValue();
    uint64_t inputWidth = extract.getInput().getType().getWidth();
    uint64_t resultWidth = extract.getResult().getType().getWidth();
    return low <= inputWidth && resultWidth <= inputWidth - low;
  }
  if (auto extract = dyn_cast<sim::SimArrayDynExtractOp>(op)) {
    std::optional<APInt> index = getConstantInteger(extract.getIndex());
    auto bounds = getArraySelectionBounds(extract.getInput().getType());
    return index && bounds && index->getSignificantBits() <= 64 &&
           index->getSExtValue() >= bounds->first &&
           index->getSExtValue() <= bounds->second;
  }
  return false;
}

bool isTwoStateSpecializationEnabled(Operation *operation) {
  auto module = dyn_cast<ModuleOp>(operation);
  if (!module)
    module = operation->getParentOfType<ModuleOp>();
  return !module || !native::has<native::DisableTwoStateSpecialization>(module);
}

FailureOr<uint64_t> getNativeStateDomainFunctionLimit(Operation *module) {
  if (!isTwoStateSpecializationEnabled(module))
    return uint64_t{0};
  if (auto limit = native::get<native::MaxStateDomainFunctions>(module)) {
    if (limit.getInt() < 0)
      return module->emitError(
          "native state-domain function limit cannot be negative");
    return limit.getUInt();
  }
  auto level = native::get<native::OptimizationLevel>(module);
  if (level && level.getInt() >= 3)
    return 4096;
  return std::numeric_limits<uint64_t>::max();
}

std::optional<std::pair<int64_t, int64_t>>
getArraySelectionBounds(Type arrayType) {
  auto bounds = [](int64_t left, int64_t right) {
    return std::make_pair(std::min(left, right), std::max(left, right));
  };
  if (auto packed = dyn_cast<sim::PackedArrayType>(arrayType))
    return bounds(packed.getLeft(), packed.getRight());
  if (auto unpacked = dyn_cast<sim::UnpackedArrayType>(arrayType))
    return bounds(unpacked.getLeft(), unpacked.getRight());
  return std::nullopt;
}

StateDomainFact
transferStateDomain(Operation *op,
                    llvm::function_ref<StateDomainFact(Value)> operandFact,
                    llvm::function_ref<bool(Operation *)> isKnownRead,
                    llvm::function_ref<bool(Operation *)> isInRangeSelection) {
  if (auto constant = dyn_cast<sim::SimLogicConstantOp>(op))
    return constant.getUnknown().isZero()
               ? twoState(StateDomainReason::LogicConstant)
               : mayFourState(StateDomainReason::UnknownConstant);
  if (isa<sim::SimLogicFromBitsOp>(op))
    return twoState(StateDomainReason::LogicFromBits);
  if (isa<sim::SimRefLoadOp>(op))
    return isKnownRead(op) ? twoState(StateDomainReason::InductiveRootRead)
                           : mayFourState(StateDomainReason::RefLoad);
  if (isa<sim::SimNetReadOp>(op))
    return isKnownRead(op) ? twoState(StateDomainReason::InductiveRootRead)
                           : mayFourState(StateDomainReason::NetRead);

  if (auto binary = dyn_cast<sim::SimLogicBinaryOp>(op)) {
    if ((binary.getKind() == sim::BinaryKind::And &&
         (isKnownZero(binary.getLhs()) || isKnownZero(binary.getRhs()))) ||
        (binary.getKind() == sim::BinaryKind::Or &&
         (isKnownAllOnes(binary.getLhs()) || isKnownAllOnes(binary.getRhs()))))
      return twoState(StateDomainReason::AbsorbingConstant);
    StateDomainFact operands =
        combineOperands(op, operandFact, StateDomainReason::LogicBinary);
    if (operands.domain != StateDomain::TwoState)
      return operands;
    if (!binary.isKnownPreserving())
      return isKnownNonzero(binary.getRhs())
                 ? operands
                 : mayFourState(StateDomainReason::DivisionDivisor);
    return operands;
  }

  if (auto logical = dyn_cast<sim::SimLogicLogicalOp>(op)) {
    if ((logical.getKind() == sim::LogicalKind::And &&
         (isKnownZero(logical.getLhs()) || isKnownZero(logical.getRhs()))) ||
        (logical.getKind() == sim::LogicalKind::Or &&
         (isKnownAllOnes(logical.getLhs()) ||
          isKnownAllOnes(logical.getRhs()))))
      return twoState(StateDomainReason::AbsorbingConstant);
    return combineOperands(op, operandFact, StateDomainReason::LogicLogical);
  }

  if (auto compare = dyn_cast<sim::SimLogicCompareOp>(op)) {
    if (compare.getKind() == sim::CompareKind::CaseEq ||
        compare.getKind() == sim::CompareKind::CaseNe ||
        compare.getKind() == sim::CompareKind::CaseZEq ||
        compare.getKind() == sim::CompareKind::CaseXZEq)
      return twoState(StateDomainReason::CaseComparison);
    return combineOperands(op, operandFact, StateDomainReason::LogicCompare);
  }

  if (auto compare = dyn_cast<sim::SimArrayCompareOp>(op)) {
    if (compare.getKind() == sim::CompareKind::CaseEq ||
        !hasUnknownPlane(compare.getType()))
      return twoState(StateDomainReason::CaseComparison);
    return combineOperands(op, operandFact, StateDomainReason::LogicCompare);
  }

  // An invalid selection yields X bits for a packed slice and the element
  // default for an array (IEEE 1800-2023 7.4.5, 11.5.1); a known selection
  // only moves bits. An invalid insertion performs no write, so the index
  // never affects an insertion's domain.
  if (isa<sim::SimLogicDynExtractOp, sim::SimArrayDynExtractOp>(op)) {
    if (!hasUnknownPlane(op->getResult(0).getType()))
      return twoState(StateDomainReason::NonLogic);
    if (!isInRangeSelection(op))
      return mayFourState(StateDomainReason::DynamicExtractIndex);
    return combineOperands(op, operandFact, StateDomainReason::DynamicExtract);
  }
  if (auto insert = dyn_cast<sim::SimLogicDynInsertOp>(op))
    return combineValues({insert.getInput(), insert.getReplacement()},
                         operandFact, StateDomainReason::DynamicExtract);
  if (auto insert = dyn_cast<sim::SimArrayDynInsertOp>(op))
    return combineValues({insert.getInput(), insert.getReplacement()},
                         operandFact, StateDomainReason::DynamicExtract);

  return llvm::TypeSwitch<Operation *, StateDomainFact>(op)
      .Case<sim::SimLogicResizeOp>([&](auto) {
        return combineOperands(op, operandFact, StateDomainReason::LogicResize);
      })
      .Case<sim::SimLogicUnaryOp>([&](auto) {
        return combineOperands(op, operandFact, StateDomainReason::LogicUnary);
      })
      .Case<sim::SimLogicReductionOp>([&](auto) {
        return combineOperands(op, operandFact,
                               StateDomainReason::LogicReduction);
      })
      .Case<sim::SimLogicMuxOp, sim::SimLogicBitwiseMuxOp>([&](auto) {
        return combineOperands(op, operandFact, StateDomainReason::LogicMux);
      })
      .Case<SelectLikeOpInterface>([&](auto select) {
        return combineValues({select.getTrueValue(), select.getFalseValue()},
                             operandFact, StateDomainReason::Select);
      })
      .Case<sim::SimLogicShiftOp>([&](auto) {
        return combineOperands(op, operandFact, StateDomainReason::LogicShift);
      })
      .Case<sim::SimLogicConcatOp>([&](auto) {
        return combineOperands(op, operandFact, StateDomainReason::LogicConcat);
      })
      .Case<sim::SimLogicReplicateOp>([&](auto) {
        return combineOperands(op, operandFact,
                               StateDomainReason::LogicReplicate);
      })
      .Case<sim::SimLogicExtractOp>([&](auto) {
        return combineOperands(op, operandFact,
                               StateDomainReason::LogicExtract);
      })
      .Case<sim::SimLogicInsertOp>([&](auto) {
        return combineOperands(op, operandFact, StateDomainReason::LogicInsert);
      })
      // Flatten and unflatten are representation-only views of the same
      // packed value.  They neither synthesize nor discard unknown bits, so
      // their state domain is exactly the domain of the input value.
      .Case<sim::SimPackedFlattenOp, sim::SimPackedUnflattenOp>([&](auto) {
        return combineOperands(op, operandFact, StateDomainReason::PackedView);
      })
      // Static subelement selection and whole-aggregate construction move
      // bits without creating X/Z; an aggregate default value is X for every
      // four-state member (IEEE 1800-2023 6.8, Table 6-7).
      .Case<sim::SimAggregateExtractOp, sim::SimAggregateInsertOp,
            sim::SimAggregateConstructOp, sim::SimAggregateSplatOp>([&](auto) {
        return combineOperands(op, operandFact, StateDomainReason::Aggregate);
      })
      .Case<sim::SimAggregateDefaultOp>([&](auto) {
        return hasUnknownPlane(op->getResult(0).getType())
                   ? mayFourState(StateDomainReason::UnknownConstant)
                   : twoState(StateDomainReason::Aggregate);
      })
      .Case<LogicTransferOpInterface>([&](LogicTransferOpInterface transfer) {
        if (!transfer.isKnownPreserving())
          return mayFourState(StateDomainReason::UnsupportedProducer);
        return combineOperands(op, operandFact, StateDomainReason::LogicBinary);
      })
      .Default([&](Operation *) {
        return mayFourState(StateDomainReason::UnsupportedProducer);
      });
}

namespace {

struct InvocationSummary {
  Operation *operation = nullptr;
  bool spawn = false;
  FlatSymbolRefAttr target;
  std::optional<unsigned> callee;
};

SmallVector<Value> getInvocationOperands(Operation *operation) {
  if (auto task = dyn_cast<sim::SimClassVirtualTaskCallOp>(operation)) {
    auto caller = task->getParentOfType<sim::SimFuncOp>();
    SmallVector<Value> operands;
    if (caller && !caller.getBody().empty() &&
        !caller.getBody().front().getArguments().empty())
      operands.push_back(caller.getBody().front().getArgument(0));
    operands.push_back(task.getReceiver());
    llvm::append_range(operands, task.getArguments());
    return operands;
  }
  if (auto task = dyn_cast<sim::SimTaskCallOp>(operation))
    return SmallVector<Value>(task.getArguments());
  return SmallVector<Value>(operation->getOperands());
}

struct IncomingSummary {
  Value value;
  StateDomainReason reason = StateDomainReason::CFGJoin;
  Operation *terminator = nullptr;
  unsigned successorIndex = 0;
};

struct BlockArgumentSummary {
  BlockArgument argument;
  SmallVector<IncomingSummary> incoming;
};

/// Read-only structural dependencies collected independently for one function.
struct FunctionSummary {
  sim::SimFuncOp function;
  analysis::HandleFacts provenance;
  DenseMap<Value, analysis::HandleCertificate> certificates;
  LogicBitAnalysis bitAnalysis;
  SmallVector<Block *> blocks;
  SmallVector<BlockArgumentSummary> blockArguments;
  SmallVector<Operation *> operations;
  DenseMap<Value, SmallVector<unsigned>> dependents;
  SmallVector<InvocationSummary> invocations;
  SmallVector<sim::SimReturnOp> returns;
  /// Every tracked value at bottom: the start of each local solve, built once
  /// and copied.
  DenseMap<Value, StateDomainFact> initialValues;
};

bool shouldTrackResult(Operation *operation, Value result) {
  return hasUnknownPlane(result.getType()) ||
         (isa<sim::SimLogicCompareOp>(operation) &&
          result.getType().isSignlessInteger(1));
}

FunctionSummary
buildSummary(sim::SimFuncOp function,
             const analysis::ClassDispatchAnalysis &classDispatch,
             const analysis::HandleDataflowAnalysis &descriptorProvenance) {
  FunctionSummary summary;
  summary.function = function;
  summary.bitAnalysis = LogicBitAnalysis(function);
  auto handles = descriptorProvenance.analyze(function);
  summary.provenance = std::move(handles.facts);
  summary.certificates = std::move(handles.certificates);
  if (function.getBody().empty())
    return summary;

  function.walk<WalkOrder::PreOrder>(
      [&](Block *block) { summary.blocks.push_back(block); });

  DenseMap<Value, unsigned> argumentIndex;
  Block *entry = &function.getBody().front();
  for (Block *block : summary.blocks) {
    for (BlockArgument argument : block->getArguments()) {
      if (block == entry || !hasUnknownPlane(argument.getType()))
        continue;
      argumentIndex[argument] = summary.blockArguments.size();
      summary.blockArguments.push_back({argument, {}});
    }
    for (Operation &operation : *block) {
      summary.operations.push_back(&operation);
      if (auto call = dyn_cast<sim::SimCallOp>(operation))
        summary.invocations.push_back(
            {&operation, false, call.getCalleeAttr(), std::nullopt});
      else if (auto task = dyn_cast<sim::SimTaskCallOp>(operation))
        summary.invocations.push_back(
            {&operation, false, task.getCalleeAttr(), std::nullopt});
      else if (auto task =
                   dyn_cast<sim::SimClassVirtualTaskCallOp>(operation)) {
        auto staticType =
            cast<sim::ClassHandleType>(task.getReceiver().getType());
        for (sim::SimClassMethodDeclOp method :
             classDispatch.compatibleImplementations(
                 classDispatch.lookup(staticType), task.getSlot(),
                 task.getSignatureId(), /*isTask=*/true)) {
          summary.invocations.push_back({&operation, false,
                                         method.getImplementationAttr(),
                                         std::nullopt});
        }
      } else if (auto spawn = dyn_cast<sim::SimSpawnOp>(operation))
        summary.invocations.push_back(
            {&operation, true, spawn.getCalleeAttr(), std::nullopt});
      else if (auto returnOp = dyn_cast<sim::SimReturnOp>(operation))
        summary.returns.push_back(returnOp);
    }
  }

  // Record CFG dependencies once, in structural predecessor/successor order.
  // Produced or otherwise unmodelled successor inputs are represented by a
  // null value and conservatively contribute MayFourState during propagation.
  for (Block *predecessor : summary.blocks) {
    if (predecessor->empty())
      continue;
    Operation *terminator = predecessor->getTerminator();
    auto branch = dyn_cast<BranchOpInterface>(terminator);
    for (unsigned successorIndex = 0;
         successorIndex != terminator->getNumSuccessors(); ++successorIndex) {
      Block *successor = terminator->getSuccessor(successorIndex);
      for (BlockArgument argument : successor->getArguments()) {
        auto found = argumentIndex.find(argument);
        if (found == argumentIndex.end())
          continue;

        Value incoming;
        if (branch) {
          SuccessorOperands operands =
              branch.getSuccessorOperands(successorIndex);
          unsigned argumentNumber = argument.getArgNumber();
          if (argumentNumber < operands.size() &&
              !operands.isOperandProduced(argumentNumber))
            incoming = operands[argumentNumber];
        }
        StateDomainReason reason =
            incoming && hasUnknownPlane(incoming.getType())
                ? (isSuspensionTerminator(terminator)
                       ? StateDomainReason::Continuation
                       : StateDomainReason::CFGJoin)
                : StateDomainReason::UnsupportedProducer;
        summary.blockArguments[found->second].incoming.push_back(
            {incoming && hasUnknownPlane(incoming.getType()) ? incoming
                                                             : Value(),
             reason, terminator, successorIndex});
      }
    }
  }
  for (BlockArgumentSummary &argument : summary.blockArguments) {
    bool continuationOnly =
        !argument.incoming.empty() &&
        llvm::all_of(argument.incoming, [](auto incoming) {
          return incoming.reason == StateDomainReason::Continuation;
        });
    if (!continuationOnly)
      for (IncomingSummary &incoming : argument.incoming)
        if (incoming.reason == StateDomainReason::Continuation)
          incoming.reason = StateDomainReason::CFGJoin;
  }
  // The finite SSA lattice only needs to revisit users of a changed value.
  // Preserve both successor lanes when one predecessor targets a join twice.
  for (auto [node, argument] : llvm::enumerate(summary.blockArguments))
    for (const IncomingSummary &incoming : argument.incoming)
      if (incoming.value)
        summary.dependents[incoming.value].push_back(node);
  for (auto [index, operation] : llvm::enumerate(summary.operations)) {
    unsigned node = summary.blockArguments.size() + index;
    for (Value operand : operation->getOperands())
      summary.dependents[operand].push_back(node);
    // A dynamic load also depends on the selectors its bounds proof needs.
    if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
      auto certificate = summary.certificates.find(load.getReference());
      if (certificate != summary.certificates.end())
        for (Value selector : certificate->second.knownSelectors)
          summary.dependents[selector].push_back(node);
    }
  }
  for (Block *block : summary.blocks) {
    for (BlockArgument argument : block->getArguments()) {
      if (!hasUnknownPlane(argument.getType()))
        continue;
      summary.initialValues[argument] = bottomFact();
    }
    for (Operation &operation : *block)
      for (Value result : operation.getResults())
        if (shouldTrackResult(&operation, result))
          summary.initialValues[result] = bottomFact();
  }
  return summary;
}

struct LocalFacts {
  DenseMap<Value, StateDomainFact> values;
  SmallVector<StateDomainFact> results;
  DenseSet<Block *> reachable;
};

StateDomainFact lookupLocalFact(const DenseMap<Value, StateDomainFact> &facts,
                                Value value) {
  auto found = facts.find(value);
  if (found != facts.end())
    return found->second;
  if (!hasUnknownPlane(value.getType()))
    return twoState(StateDomainReason::NonLogic);
  return mayFourState(StateDomainReason::UnsupportedProducer);
}

LocalFacts initializeLocalFacts(const FunctionSummary &summary) {
  LocalFacts local;
  sim::SimFuncOp function = summary.function;
  local.results.assign(function.getFunctionType().getNumResults(),
                       bottomFact());
  local.values = summary.initialValues;
  return local;
}

std::optional<bool>
getProvableCondition(Value value, const DenseMap<Value, StateDomainFact> &facts,
                     DenseSet<Value> &active,
                     DenseMap<Value, std::optional<bool>> &memo) {
  auto cached = memo.find(value);
  if (cached != memo.end())
    return cached->second;
  if (!active.insert(value).second)
    return std::nullopt;
  auto done = [&](std::optional<bool> result) {
    active.erase(value);
    memo.try_emplace(value, result);
    return result;
  };

  APInt constant;
  if (matchPattern(value, m_ConstantInt(&constant)) &&
      constant.getBitWidth() == 1)
    return done(!constant.isZero());

  if (auto argument = dyn_cast<BlockArgument>(value)) {
    std::optional<bool> result;
    bool sawIncoming = false;
    for (Block *predecessor : argument.getOwner()->getPredecessors()) {
      auto branch = dyn_cast<BranchOpInterface>(predecessor->getTerminator());
      if (!branch)
        return done(std::nullopt);
      for (unsigned successor = 0; successor != predecessor->getNumSuccessors();
           ++successor) {
        if (predecessor->getSuccessor(successor) != argument.getOwner())
          continue;
        SuccessorOperands operands = branch.getSuccessorOperands(successor);
        if (argument.getArgNumber() >= operands.size() ||
            operands.isOperandProduced(argument.getArgNumber()))
          return done(std::nullopt);
        std::optional<bool> incoming = getProvableCondition(
            operands[argument.getArgNumber()], facts, active, memo);
        if (!incoming || (result && *result != *incoming))
          return done(std::nullopt);
        result = incoming;
        sawIncoming = true;
      }
    }
    return done(sawIncoming ? result : std::nullopt);
  }

  if (auto xorOp = value.getDefiningOp<arith::XOrIOp>()) {
    APInt rhs;
    if (matchPattern(xorOp.getRhs(), m_ConstantInt(&rhs)) &&
        rhs.getBitWidth() == 1) {
      std::optional<bool> lhs =
          getProvableCondition(xorOp.getLhs(), facts, active, memo);
      return done(lhs ? std::optional<bool>(*lhs != !rhs.isZero())
                      : std::nullopt);
    }
  }
  if (auto andOp = value.getDefiningOp<arith::AndIOp>()) {
    std::optional<bool> lhs =
        getProvableCondition(andOp.getLhs(), facts, active, memo);
    std::optional<bool> rhs =
        getProvableCondition(andOp.getRhs(), facts, active, memo);
    if ((lhs && !*lhs) || (rhs && !*rhs))
      return done(false);
    if (lhs && rhs)
      return done(*lhs && *rhs);
  }
  if (auto orOp = value.getDefiningOp<arith::OrIOp>()) {
    std::optional<bool> lhs =
        getProvableCondition(orOp.getLhs(), facts, active, memo);
    std::optional<bool> rhs =
        getProvableCondition(orOp.getRhs(), facts, active, memo);
    if ((lhs && *lhs) || (rhs && *rhs))
      return done(true);
    if (lhs && rhs)
      return done(*lhs || *rhs);
  }
  if (auto compare = value.getDefiningOp<sim::SimLogicCompareOp>()) {
    bool equality = compare.getKind() == sim::CompareKind::CaseEq;
    bool inequality = compare.getKind() == sim::CompareKind::CaseNe;
    if (equality || inequality) {
      auto isKnownRoundTrip = [&](Value original, Value roundTrip) {
        auto fromBits = roundTrip.getDefiningOp<sim::SimLogicFromBitsOp>();
        auto toBits =
            fromBits
                ? fromBits.getInput().getDefiningOp<sim::SimLogicToBitsOp>()
                : sim::SimLogicToBitsOp{};
        auto fact = facts.find(original);
        return toBits && toBits.getInput() == original && fact != facts.end() &&
               fact->second.domain == StateDomain::TwoState;
      };
      if (isKnownRoundTrip(compare.getLhs(), compare.getRhs()) ||
          isKnownRoundTrip(compare.getRhs(), compare.getLhs()))
        return done(equality);
    }
  }
  return done(std::nullopt);
}

bool isProvablyDeadSuccessor(Operation *terminator, unsigned successorIndex,
                             const DenseMap<Value, StateDomainFact> &proofFacts,
                             DenseMap<Value, std::optional<bool>> &memo) {
  auto branch = dyn_cast_or_null<cf::CondBranchOp>(terminator);
  if (!branch)
    return false;
  DenseSet<Value> active;
  std::optional<bool> condition =
      getProvableCondition(branch.getCondition(), proofFacts, active, memo);
  if (!condition)
    return false;
  return successorIndex != (*condition ? 0u : 1u);
}

void propagateFunction(const FunctionSummary &summary,
                       ArrayRef<StateDomainFact> formalBoundaries,
                       ArrayRef<SmallVector<StateDomainFact>> resultBoundaries,
                       const DenseMap<Operation *, unsigned> &calleeIndex,
                       const KnownReads &knownReads, LocalFacts &local) {
  sim::SimFuncOp function = summary.function;
  if (function.getBody().empty())
    return;

  Block &entry = function.getBody().front();
  const auto &bitAnalysis = summary.bitAnalysis;
  for (BlockArgument argument : entry.getArguments())
    if (hasUnknownPlane(argument.getType()) &&
        argument.getArgNumber() < formalBoundaries.size())
      updateFact(local.values, argument,
                 formalBoundaries[argument.getArgNumber()]);

  auto solveValues = [&](const DenseMap<Value, StateDomainFact> *proofFacts) {
    DenseSet<Block *> reachable;
    DenseMap<Value, std::optional<bool>> conditionMemo;
    if (proofFacts) {
      SmallVector<Block *> worklist{&entry};
      reachable.insert(&entry);
      while (!worklist.empty()) {
        Block *block = worklist.pop_back_val();
        if (block->empty())
          continue;
        Operation *terminator = block->getTerminator();
        for (unsigned successor = 0;
             successor != terminator->getNumSuccessors(); ++successor) {
          if (isProvablyDeadSuccessor(terminator, successor, *proofFacts,
                                      conditionMemo))
            continue;
          Block *target = terminator->getSuccessor(successor);
          if (reachable.insert(target).second)
            worklist.push_back(target);
        }
      }
      local.reachable = reachable;
    }
    unsigned nodeCount =
        summary.blockArguments.size() + summary.operations.size();
    std::deque<unsigned> pending;
    BitVector queued(nodeCount);
    auto enqueue = [&](unsigned node) {
      if (queued.test(node))
        return;
      queued.set(node);
      pending.push_back(node);
    };
    for (unsigned node = 0; node != nodeCount; ++node)
      enqueue(node);
    auto update = [&](Value value, StateDomainFact fact) {
      if (!updateFact(local.values, value, fact))
        return;
      auto found = summary.dependents.find(value);
      if (found != summary.dependents.end())
        for (unsigned dependent : found->second)
          enqueue(dependent);
    };
    while (!pending.empty()) {
      unsigned node = pending.front();
      pending.pop_front();
      queued.reset(node);
      if (node < summary.blockArguments.size()) {
        const BlockArgumentSummary &argument = summary.blockArguments[node];
        StateDomainFact joined = bottomFact();
        if (argument.incoming.empty()) {
          joined = mayFourState(StateDomainReason::UnsupportedProducer);
        } else {
          for (const IncomingSummary &incoming : argument.incoming) {
            if (proofFacts &&
                (!reachable.contains(incoming.terminator->getBlock()) ||
                 isProvablyDeadSuccessor(incoming.terminator,
                                         incoming.successorIndex, *proofFacts,
                                         conditionMemo)))
              continue;
            StateDomainFact contribution =
                incoming.value
                    ? lookupLocalFact(local.values, incoming.value)
                    : mayFourState(StateDomainReason::UnsupportedProducer);
            joined = joinAlternatives(joined, contribution, incoming.reason);
          }
        }
        update(argument.argument, joined);
        continue;
      }
      Operation *operation =
          summary.operations[node - summary.blockArguments.size()];
      if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
        auto callee = calleeIndex.find(operation);
        for (auto [index, result] : llvm::enumerate(call.getResults())) {
          if (!hasUnknownPlane(result.getType()))
            continue;
          StateDomainFact next =
              callee == calleeIndex.end() ||
                      index >= resultBoundaries[callee->second].size()
                  ? mayFourState(StateDomainReason::UnknownCall)
                  : resultBoundaries[callee->second][index];
          if (callee == calleeIndex.end())
            next.reason = StateDomainReason::UnknownCall;
          else if (next.reason != StateDomainReason::ExternalDeclaration)
            next.reason = StateDomainReason::CallResult;
          update(result, next);
        }
        continue;
      }
      StateDomainFact transferred =
          transferOperation(operation, local.values, summary.provenance,
                            summary.certificates, knownReads);
      if (transferred.domain != StateDomain::TwoState &&
          operation->getNumResults() == 1)
        if (auto bits = bitAnalysis.get(operation->getResult(0));
            bits && bits->known.isAllOnes())
          transferred = twoState(StateDomainReason::PartialKnownBits);
      for (Value result : operation->getResults())
        if (shouldTrackResult(operation, result))
          update(result, transferred);
    }
  };

  solveValues(nullptr);

  // Four-state lowering frequently represents `cond ? known : X` with an
  // explicit branch that is unreachable once the condition's inductive roots
  // are known.  The first solve establishes those domain facts.  A fresh
  // second solve may then ignore only edges whose i1 condition is structurally
  // proven constant by the two-state round-trip identity.  Restarting from
  // bottom is necessary because the ordinary domain lattice intentionally
  // never refines MayFourState downward.
  DenseMap<Value, StateDomainFact> proofFacts = std::move(local.values);
  local.values = summary.initialValues;
  for (BlockArgument argument : entry.getArguments())
    if (hasUnknownPlane(argument.getType()) &&
        argument.getArgNumber() < formalBoundaries.size())
      updateFact(local.values, argument,
                 formalBoundaries[argument.getArgNumber()]);
  solveValues(&proofFacts);

  for (sim::SimReturnOp returnOp : summary.returns)
    for (auto [index, operand] : llvm::enumerate(returnOp.getOperands())) {
      if (!hasUnknownPlane(operand.getType()) || index >= local.results.size())
        continue;
      StateDomainFact fact = lookupLocalFact(local.values, operand);
      local.results[index] =
          joinAlternatives(local.results[index], fact, fact.reason);
    }
}

} // namespace

StringRef stringifyStateDomain(StateDomain domain) {
  switch (domain) {
  case StateDomain::Bottom:
    return "bottom";
  case StateDomain::TwoState:
    return "two-state";
  case StateDomain::MayFourState:
    return "may-four-state";
  }
  llvm_unreachable("unknown state domain");
}

StringRef stringifyStateDomainReason(StateDomainReason reason) {
  switch (reason) {
  case StateDomainReason::Unresolved:
    return "unresolved";
  case StateDomainReason::NonLogic:
    return "non-logic";
  case StateDomainReason::FunctionEntry:
    return "function-entry";
  case StateDomainReason::CallActual:
    return "call-actual";
  case StateDomainReason::SpawnActual:
    return "spawn-actual";
  case StateDomainReason::CFGJoin:
    return "cfg-join";
  case StateDomainReason::InfeasibleCFG:
    return "infeasible-cfg";
  case StateDomainReason::Continuation:
    return "continuation";
  case StateDomainReason::LogicConstant:
    return "logic-constant";
  case StateDomainReason::UnknownConstant:
    return "unknown-constant";
  case StateDomainReason::LogicFromBits:
    return "logic-from-bits";
  case StateDomainReason::LogicResize:
    return "logic-resize";
  case StateDomainReason::LogicUnary:
    return "logic-unary";
  case StateDomainReason::LogicReduction:
    return "logic-reduction";
  case StateDomainReason::LogicBinary:
    return "logic-binary";
  case StateDomainReason::LogicMux:
    return "logic-mux";
  case StateDomainReason::Select:
    return "select";
  case StateDomainReason::LogicLogical:
    return "logic-logical";
  case StateDomainReason::LogicShift:
    return "logic-shift";
  case StateDomainReason::LogicCompare:
    return "logic-compare";
  case StateDomainReason::LogicConcat:
    return "logic-concat";
  case StateDomainReason::LogicReplicate:
    return "logic-replicate";
  case StateDomainReason::LogicExtract:
    return "logic-extract";
  case StateDomainReason::LogicInsert:
    return "logic-insert";
  case StateDomainReason::PackedView:
    return "packed-view";
  case StateDomainReason::Aggregate:
    return "aggregate";
  case StateDomainReason::DynamicExtract:
    return "dynamic-extract";
  case StateDomainReason::DynamicExtractIndex:
    return "dynamic-extract-index";
  case StateDomainReason::DivisionDivisor:
    return "division-divisor";
  case StateDomainReason::CaseComparison:
    return "case-comparison";
  case StateDomainReason::AbsorbingConstant:
    return "absorbing-constant";
  case StateDomainReason::PartialKnownBits:
    return "partial-known-bits";
  case StateDomainReason::InductiveRootRead:
    return "inductive-root-read";
  case StateDomainReason::RefLoad:
    return "ref-load";
  case StateDomainReason::NetRead:
    return "net-read";
  case StateDomainReason::CallResult:
    return "call-result";
  case StateDomainReason::UnknownCall:
    return "unknown-call";
  case StateDomainReason::ExternalDeclaration:
    return "external-declaration";
  case StateDomainReason::UnsupportedProducer:
    return "unsupported-producer";
  }
  llvm_unreachable("unknown state-domain reason");
}

// Immutable structure for one analysis of an unchanged design. Inductive
// rejection changes assumed roots, never IR; share summaries and boundary
// seeds across those waves, but rebuild all propagated facts for every solve.
struct ValueFactProgram {
  explicit ValueFactProgram(sim::SimDesignOp design);

  sim::SimDesignOp design;
  SmallVector<sim::SimFuncOp> functions;
  SmallVector<FunctionSummary, 0> summaries;
  DenseMap<Operation *, unsigned> calleeIndex;
  SmallVector<SmallVector<unsigned>> callers;
  SmallVector<SmallVector<StateDomainFact>> formalBoundaries;
  SmallVector<SmallVector<StateDomainFact>> resultBoundaries;
};

ValueFactProgram::ValueFactProgram(sim::SimDesignOp design)
    : design(design),
      functions(design.getBody().front().getOps<sim::SimFuncOp>()) {
  llvm::sort(functions, [](sim::SimFuncOp lhs, sim::SimFuncOp rhs) {
    return lhs.getSymName() < rhs.getSymName();
  });

  analysis::ClassDispatchAnalysis classDispatch(design);
  analysis::HandleDataflowAnalysis descriptorProvenance(design);
  summaries.resize(functions.size());
  parallelFor(design.getContext(), 0, functions.size(), [&](size_t index) {
    summaries[index] =
        buildSummary(functions[index], classDispatch, descriptorProvenance);
  });

  DenseMap<Operation *, unsigned> functionIndex;
  for (auto [index, function] : llvm::enumerate(functions))
    functionIndex[function.getOperation()] = index;

  // Resolve symbol references serially using MLIR's symbol-table semantics,
  // then retain operation indices for read-only local propagation.
  SymbolTableCollection symbolTables;
  callers.resize(functions.size());
  for (auto [caller, summary] : llvm::enumerate(summaries)) {
    for (InvocationSummary &invocation : summary.invocations) {
      sim::SimFuncOp callee =
          symbolTables.lookupNearestSymbolFrom<sim::SimFuncOp>(
              invocation.operation, invocation.target);
      if (!callee)
        continue;
      auto found = functionIndex.find(callee.getOperation());
      if (found == functionIndex.end())
        continue;
      invocation.callee = found->second;
      if (!isa<sim::SimClassVirtualTaskCallOp>(invocation.operation))
        calleeIndex[invocation.operation] = found->second;
      if (!invocation.spawn &&
          std::find(callers[found->second].begin(),
                    callers[found->second].end(),
                    caller) == callers[found->second].end())
        callers[found->second].push_back(caller);
    }
  }

  formalBoundaries.resize(functions.size());
  resultBoundaries.resize(functions.size());
  SmallVector<SmallVector<bool>> hasIncoming(functions.size());
  for (auto [index, function] : llvm::enumerate(functions)) {
    unsigned numInputs = function.getFunctionType().getNumInputs();
    unsigned numResults = function.getFunctionType().getNumResults();
    formalBoundaries[index].assign(numInputs, bottomFact());
    resultBoundaries[index].assign(numResults, bottomFact());
    hasIncoming[index].assign(numInputs, false);
    if (function.getBody().empty())
      for (auto [resultIndex, type] :
           llvm::enumerate(function.getFunctionType().getResults()))
        if (hasUnknownPlane(type))
          resultBoundaries[index][resultIndex] =
              mayFourState(StateDomainReason::ExternalDeclaration);
  }

  // Construct the combined call/spawn index deterministically from summaries
  // already stored in function-symbol and IR walk order.
  for (const FunctionSummary &summary : summaries)
    for (const InvocationSummary &invocation : summary.invocations) {
      if (!invocation.callee)
        continue;
      for (auto [index, operand] :
           llvm::enumerate(getInvocationOperands(invocation.operation)))
        if (index < hasIncoming[*invocation.callee].size() &&
            hasUnknownPlane(operand.getType()))
          hasIncoming[*invocation.callee][index] = true;
    }

  // A formal is closed-world only if the function is private and every symbol
  // use is one of the direct calls or spawns indexed above.  Public / nested
  // symbols and opaque uses can introduce values from outside the analyzed
  // invocation graph.
  SmallVector<char> hasNonCallUse(functions.size(), false);
  // Scan each function body once. Asking for uses of every function symbol
  // from the enclosing design performs a complete design walk per symbol,
  // while asking from the design itself deliberately stops at nested symbol
  // boundaries and misses references attached to or nested in SimFuncOp.
  // The per-body scans remain linear in the total IR size, and only read it.
  // Functions in a simulation design are direct symbols of that design. Resolve
  // against the owning symbol table: lookup-nearest from an attribute attached
  // to the symbol operation itself can skip that operation's sibling symbols
  // and incorrectly classify opaque uses as absent.
  SymbolTable &designSymbols = symbolTables.getSymbolTable(design);
  SmallVector<SmallVector<unsigned, 0>> nonCallUses(summaries.size());
  std::atomic<bool> unknownUses = false;
  parallelFor(design.getContext(), 0, summaries.size(), [&](size_t position) {
    std::optional<SymbolTable::UseRange> uses =
        analysis::SymbolUseScanner().getSymbolUses(
            summaries[position].function);
    if (!uses) {
      unknownUses = true;
      return;
    }
    for (const SymbolTable::SymbolUse &use : *uses) {
      Operation *user = use.getUser();
      SymbolRefAttr reference = use.getSymbolRef();
      auto function =
          designSymbols.lookup<sim::SimFuncOp>(reference.getRootReference());
      if (!function)
        continue;
      auto found = functionIndex.find(function.getOperation());
      if (found == functionIndex.end())
        continue;
      unsigned index = found->second;
      bool direct = false;
      if (auto call = dyn_cast<sim::SimCallOp>(user))
        direct = call.getCalleeAttr() == reference;
      else if (auto task = dyn_cast<sim::SimTaskCallOp>(user))
        direct = task.getCalleeAttr() == reference;
      else if (auto spawn = dyn_cast<sim::SimSpawnOp>(user))
        direct = spawn.getCalleeAttr() == reference;
      auto indexed = calleeIndex.find(user);
      if (direct && indexed != calleeIndex.end() && indexed->second == index &&
          countSymbolReferences(user, reference) == 1)
        continue;
      // A four-state helper names its two-state copy only to pair the two. The
      // copy has no entry but the calls counted above.
      if (!schedule::has<schedule::Field::EvalRawCaptures>(function) &&
          schedule::has<schedule::Field::EvalFourStateSource>(function) &&
          schedule::get<schedule::metadata::evalTwoStateVariant>(user) ==
              reference)
        continue;
      nonCallUses[position].push_back(index);
    }
  });
  if (unknownUses)
    llvm::fill(hasNonCallUse, true);
  else
    for (const auto &indices : nonCallUses)
      for (unsigned index : indices)
        hasNonCallUse[index] = true;

  for (auto [function, boundaries] : llvm::enumerate(formalBoundaries))
    for (auto [index, type] :
         llvm::enumerate(functions[function].getFunctionType().getInputs()))
      if (hasUnknownPlane(type) &&
          (functions[function].isExternal() || hasNonCallUse[function] ||
           SymbolTable::getSymbolVisibility(functions[function]) !=
               SymbolTable::Visibility::Private ||
           !hasIncoming[function][index]))
        boundaries[index] = mayFourState(StateDomainReason::FunctionEntry);
}

/// The boundary and per-function fixed point of the value facts under a set
/// of reads assumed known. Dropping assumed roots only raises facts, so
/// resuming from the previous fixed point reaches the one a solve from bottom
/// would; only the functions the dropped roots reach are solved again.
class ValueFactSolver {
public:
  ValueFactSolver(const ValueFactProgram &program, KnownReads knownReads)
      : program(program), knownReads(std::move(knownReads)),
        formalBoundaries(program.formalBoundaries),
        resultBoundaries(program.resultBoundaries) {}

  /// Solves every function from bottom.
  void solve() {
    const auto &summaries = program.summaries;
    locals.clear();
    locals.resize(summaries.size());
    parallelFor(sim::SimDesignOp(program.design).getContext(), 0,
                summaries.size(), [&](size_t index) {
                  locals[index] = initializeLocalFacts(summaries[index]);
                });
    finalLocals.clear();
    finalLocals.resize(summaries.size());
    queued.assign(summaries.size(), false);

    // Solve boundary facts serially with a deterministic function worklist.
    // Local facts are retained between visits, so each fact only moves upward
    // through the finite lattice even across recursive call/spawn cycles.
    // Callees come first: a caller visited after its callees' result
    // boundaries have settled is usually propagated once, where index order
    // would propagate a large kernel again for every callee it has.
    enum : uint8_t { New, Active, Done };
    SmallVector<uint8_t> state(summaries.size(), New);
    SmallVector<std::pair<unsigned, unsigned>> stack;
    for (unsigned root = 0; root != summaries.size(); ++root) {
      if (state[root] != New)
        continue;
      state[root] = Active;
      stack.push_back({root, 0});
      while (!stack.empty()) {
        unsigned function = stack.back().first;
        unsigned &next = stack.back().second;
        const auto &invocations = summaries[function].invocations;
        std::optional<unsigned> descend;
        while (next < invocations.size() && !descend) {
          std::optional<unsigned> callee = invocations[next++].callee;
          if (callee && state[*callee] == New)
            descend = callee;
        }
        if (descend) {
          state[*descend] = Active;
          stack.push_back({*descend, 0});
          continue;
        }
        state[function] = Done;
        enqueue(function);
        stack.pop_back();
      }
    }
    runWorklist(nullptr);
    SmallVector<unsigned> all(summaries.size());
    std::iota(all.begin(), all.end(), 0u);
    finalize(all);
  }

  /// Drops `rejected` from the assumed-known roots and solves again the
  /// functions that read them and every function their changes reach.
  /// `changed` receives those functions in index order.
  void reject(const RootSet &rejected, SmallVectorImpl<unsigned> &changed) {
    if (readers.empty())
      indexReaders();
    SmallVector<unsigned> start;
    for (RootKey root : rejected) {
      knownReads.roots.erase(root);
      auto found = readers.find(root);
      if (found != readers.end())
        llvm::append_range(start, found->second);
    }
    llvm::sort(start);
    start.erase(std::unique(start.begin(), start.end()), start.end());
    for (unsigned function : start)
      enqueue(function);
    DenseSet<unsigned> visited;
    runWorklist(&visited);
    changed.assign(visited.begin(), visited.end());
    llvm::sort(changed);
    finalize(changed);
  }

  const DenseMap<Value, StateDomainFact> &getFacts() const { return facts; }
  DenseMap<Value, StateDomainFact> takeFacts() { return std::move(facts); }

private:
  void enqueue(unsigned function) {
    if (queued[function])
      return;
    queued[function] = true;
    worklist.push_back(function);
  }

  /// Boundary facts only rise through a finite lattice, so rounds reach the
  /// same fixed point in any order: each round propagates its functions
  /// concurrently from the boundaries as they stood, then publishes what
  /// changed in worklist order.
  void runWorklist(DenseSet<unsigned> *visited) {
    const auto &summaries = program.summaries;
    SmallVector<unsigned> round;
    while (!worklist.empty()) {
      round.assign(worklist.begin(), worklist.end());
      worklist.clear();
      for (unsigned function : round) {
        queued[function] = false;
        if (visited)
          visited->insert(function);
      }
      parallelFor(sim::SimDesignOp(program.design).getContext(), 0,
                  round.size(), [&](size_t position) {
                    unsigned function = round[position];
                    propagateFunction(summaries[function],
                                      formalBoundaries[function],
                                      resultBoundaries, program.calleeIndex,
                                      knownReads, locals[function]);
                  });
      for (unsigned function : round)
        publishBoundaries(function);
    }
  }

  void publishBoundaries(unsigned function) {
    const auto &summaries = program.summaries;
    for (auto [result, fact] : llvm::enumerate(locals[function].results)) {
      sim::SimFuncOp current = program.functions[function];
      if (!hasUnknownPlane(current.getFunctionType().getResult(result)) ||
          !updateBoundary(resultBoundaries[function][result], fact,
                          fact.reason))
        continue;
      for (unsigned caller : program.callers[function])
        enqueue(caller);
    }

    for (const InvocationSummary &invocation :
         summaries[function].invocations) {
      if (!invocation.callee)
        continue;
      StateDomainReason reason = invocation.spawn
                                     ? StateDomainReason::SpawnActual
                                     : StateDomainReason::CallActual;
      for (auto [index, operand] :
           llvm::enumerate(getInvocationOperands(invocation.operation))) {
        if (index >= formalBoundaries[*invocation.callee].size() ||
            !hasUnknownPlane(operand.getType()))
          continue;
        StateDomainFact actual =
            lookupLocalFact(locals[function].values, operand);
        if (updateBoundary(formalBoundaries[*invocation.callee][index], actual,
                           reason))
          enqueue(*invocation.callee);
      }
    }
  }

  /// Recomputes the published facts of `functions` from settled boundaries,
  /// where an unresolved boundary is conservatively four-state.
  void finalize(ArrayRef<unsigned> functions) {
    auto resolveBottom = [](StateDomainFact &fact) {
      if (fact.domain == StateDomain::Bottom)
        fact = mayFourState(StateDomainReason::Unresolved);
    };
    auto resolvedFormals = formalBoundaries;
    auto resolvedResults = resultBoundaries;
    for (auto &boundaries : resolvedFormals)
      for (StateDomainFact &fact : boundaries)
        resolveBottom(fact);
    for (auto &boundaries : resolvedResults)
      for (StateDomainFact &fact : boundaries)
        resolveBottom(fact);
    for (unsigned function : functions)
      for (const auto &entry : finalLocals[function].values)
        facts.erase(entry.first);
    sim::SimDesignOp design = program.design;
    parallelFor(design.getContext(), 0, functions.size(), [&](size_t position) {
      unsigned index = functions[position];
      LocalFacts &local = finalLocals[index];
      local = initializeLocalFacts(program.summaries[index]);
      propagateFunction(program.summaries[index], resolvedFormals[index],
                        resolvedResults, program.calleeIndex, knownReads,
                        local);
      for (auto &[value, fact] : local.values) {
        if (!local.reachable.empty() &&
            !local.reachable.contains(Value(value).getParentBlock()))
          fact = twoState(StateDomainReason::InfeasibleCFG);
        resolveBottom(fact);
      }
    });
    for (unsigned function : functions)
      for (const auto &[value, fact] : finalLocals[function].values)
        facts.try_emplace(value, fact);
  }

  /// Functions whose loads and net reads consult each root.
  void indexReaders() {
    for (auto [index, summary] : llvm::enumerate(program.summaries))
      for (Operation *operation : summary.operations) {
        Value handle;
        if (auto load = dyn_cast<sim::SimRefLoadOp>(operation))
          handle = load.getReference();
        else if (auto read = dyn_cast<sim::SimNetReadOp>(operation))
          handle = read.getNet();
        else
          continue;
        auto root = summary.provenance.find(handle);
        if (root == summary.provenance.end() || !root->second.descriptor)
          continue;
        auto &functions = readers[getRootKey(root->second.resource,
                                             *root->second.descriptor)];
        if (functions.empty() || functions.back() != index)
          functions.push_back(index);
      }
  }

  const ValueFactProgram &program;
  KnownReads knownReads;
  SmallVector<SmallVector<StateDomainFact>> formalBoundaries;
  SmallVector<SmallVector<StateDomainFact>> resultBoundaries;
  SmallVector<LocalFacts> locals, finalLocals;
  std::deque<unsigned> worklist;
  SmallVector<bool> queued;
  DenseMap<Value, StateDomainFact> facts;
  DenseMap<RootKey, SmallVector<unsigned>> readers;
};

FailureOr<DenseMap<Value, StateDomainFact>>
computeValueFacts(const ValueFactProgram &program,
                  const RootSet &assumedKnownRoots) {
  ValueFactSolver solver(program, KnownReads{assumedKnownRoots, {}});
  solver.solve();
  return solver.takeFacts();
}

FailureOr<DenseMap<Value, StateDomainFact>>
computeValueFacts(sim::SimDesignOp design, const RootSet &assumedKnownRoots) {
  if (design.getBody().empty()) {
    design.emitOpError("cannot analyze a design with no body");
    return failure();
  }
  return computeValueFacts(ValueFactProgram(design), assumedKnownRoots);
}

std::optional<RootKey>
getConcreteRoot(Value handle, const analysis::HandleFacts &provenance) {
  auto found = provenance.find(handle);
  if (found == provenance.end() || !found->second.descriptor ||
      (found->second.resource != schedule::ComputeResourceKind::Storage &&
       found->second.resource != schedule::ComputeResourceKind::Net))
    return std::nullopt;
  return getRootKey(found->second.resource, *found->second.descriptor);
}

StateDomainFact getValueFact(const DenseMap<Value, StateDomainFact> &facts,
                             Value value) {
  auto found = facts.find(value);
  if (found != facts.end())
    return found->second;
  return hasUnknownPlane(value.getType())
             ? mayFourState(StateDomainReason::UnsupportedProducer)
             : twoState(StateDomainReason::NonLogic);
}

namespace {

/// One effect on canonical state. A null value may be X/Z.
struct RootWrite {
  Value destination;
  Value value;
  std::optional<RootKey> copiedRoot{};
  bool copyKnown = false;
  std::optional<RootKey> root{};
  schedule::ComputeResourceKind resource =
      schedule::ComputeResourceKind::Unknown;
  unsigned function = 0;
  /// Takes effect after the activation that stages it (IEEE 1800-2023 10.4.2).
  bool staged = false;
  /// The copy between two references that makes this write.
  Operation *copy = nullptr;
};

/// Every write of function `index`, with the kinds of state that writes
/// without a destination value may reach.
void inventoryWrites(const ValueFactProgram &program, unsigned index,
                     SmallVectorImpl<RootWrite> &writes,
                     llvm::SmallDenseSet<unsigned, 8> &opaqueWriteResources) {
  const FunctionSummary &summary = program.summaries[index];
  DenseSet<Operation *> closedInvocations, opaqueInvocations;
  for (const InvocationSummary &invocation : summary.invocations) {
    sim::SimFuncOp callee = invocation.callee
                                ? program.functions[*invocation.callee]
                                : sim::SimFuncOp{};
    if (callee && !callee.isExternal())
      closedInvocations.insert(invocation.operation);
    else
      opaqueInvocations.insert(invocation.operation);
  }
  sim::SimFuncOp function = summary.function;
  function.walk([&](Operation *operation) {
    if (auto registration =
            dyn_cast<sim::SimEventSnapshotRegisterOp>(operation)) {
      // A once-installed sampler remains a repeating writer (1801 6.50).
      for (Value target : registration.getTargets())
        writes.push_back({target, {}});
      return;
    }
    if (isa<sim::SimEventSnapshotFlushOp>(operation))
      return; // Its complete write inventory is retained by registrations.
    if (auto copy = dyn_cast<sim::SimRefCopyOp>(operation)) {
      writes.push_back(
          {copy.getDestination(),
           {},
           getConcreteRoot(copy.getSource(), summary.provenance),
           !hasUnknownPlane(copy.getSource().getType().getElementType())});
      writes.back().copy = operation;
      return;
    }
    if (auto pair =
            dyn_cast<sim::SimDriverDriveInertialStrengthPairOp>(operation)) {
      writes.push_back({pair.getLowDriver(), pair.getLowValue()});
      writes.push_back({pair.getHighDriver(), pair.getHighValue()});
      return;
    }
    if (auto update = dyn_cast<sim::SimContinuousUpdateOp>(operation)) {
      for (auto [target, value] :
           llvm::zip_equal(update.getTargets(), update.getValues()))
        writes.push_back({target, value});
      return;
    }
    if (auto pair = dyn_cast<sim::SimPowerNBAOp>(operation)) {
      writes.push_back({pair.getBacking(), pair.getValue()});
      writes.push_back({pair.getVisible(), pair.getValue()});
      return;
    }
    if (auto view = dyn_cast<sim::SimPowerNBAViewOp>(operation)) {
      // The clipped update may introduce X/Z anywhere in this root. A
      // known payload preserves an already-known root, but does not prove
      // that a previously unknown root is fully initialized.
      writes.push_back({view.getRoot(), view.getValue()});
      return;
    }
    Value destination, value;
    if (auto store = dyn_cast<sim::SimRefStoreOp>(operation)) {
      destination = store.getReference();
      value = store.getValue();
    } else if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(operation)) {
      destination = nba.getDestination();
      value = nba.getValue();
    } else if (auto store =
                   dyn_cast<sim::SimRefStoreProceduralPathOp>(operation)) {
      destination = store.getReference();
      value = store.getValue();
    } else if (auto write = dyn_cast<sim::SimNetWriteOp>(operation)) {
      destination = write.getNet();
      value = write.getValue();
    } else if (auto force = dyn_cast<sim::SimOverrideOp>(operation)) {
      destination = force.getTarget();
      value = force.getValue();
    } else if (auto force = dyn_cast<sim::SimDynamicOverrideOp>(operation)) {
      destination = force.getTarget();
      value = force.getValue();
    } else if (auto drive = dyn_cast<sim::SimDriverDriveOp>(operation)) {
      destination = drive.getDriver();
      value = drive.getValue();
    } else if (auto drive =
                   dyn_cast<sim::SimDriverDriveInertialOp>(operation)) {
      destination = drive.getDriver();
      value = drive.getValue();
    } else if (auto drive =
                   dyn_cast<sim::SimDriverDriveDelayedNetOp>(operation)) {
      destination = drive.getDriver();
      value = drive.getValue();
    } else if (auto drive = dyn_cast<sim::SimDriverDriveChangedOp>(operation)) {
      destination = drive.getDriver();
      value = drive.getValue();
    }
    if (destination) {
      writes.push_back({destination, value});
      writes.back().staged = isa<sim::SimNBAEnqueueOp>(operation);
      return;
    }
    // Closed-world callees are inventoried separately. Unknown invocations
    // and unrecognized writers must not silently certify persistent state.
    if (closedInvocations.contains(operation) &&
        !opaqueInvocations.contains(operation))
      return;
    auto effects = dyn_cast<MemoryEffectOpInterface>(operation);
    if (!effects)
      return;
    SmallVector<MemoryEffects::EffectInstance> instances;
    effects.getEffects(instances);
    for (const auto &effect : instances) {
      if (!isa<MemoryEffects::Write>(effect.getEffect()))
        continue;
      auto resource = schedule::ComputeResourceKind::Unknown;
      if (isa<sim::StorageResource>(effect.getResource()))
        resource = schedule::ComputeResourceKind::Storage;
      else if (isa<sim::NetResource>(effect.getResource()))
        resource = schedule::ComputeResourceKind::Net;
      else
        continue;
      if (Value target = effect.getValue())
        writes.push_back({target, {}});
      else
        opaqueWriteResources.insert(static_cast<unsigned>(resource));
    }
  });
  for (RootWrite &write : writes) {
    write.function = static_cast<unsigned>(index);
    write.root = getConcreteRoot(write.destination, summary.provenance);
    auto found = summary.provenance.find(write.destination);
    if (found != summary.provenance.end())
      write.resource = found->second.resource;
  }
}

/// An access of a two-state copy to state its guard covers.
struct CoveredAccess {
  Operation *operation;
  RootKey root;
};

/// Reads and immediate stores whose whole reach a cover of their function
/// holds. That is the first half of the invariant of GuardedCover alone.
void collectCoveredAccesses(const FunctionSummary &summary,
                            SmallVectorImpl<CoveredAccess> &accesses) {
  sim::SimFuncOp function = summary.function;
  if (!schedule::has<schedule::Field::EvalInductiveTwoState>(function))
    return;
  auto known = analysis::GuardedCover::getState(function);
  auto taken = analysis::GuardedCover::getPathState(function);
  if (known.empty() && taken.empty())
    return;
  analysis::HandleDataflowResult handles;
  handles.facts = summary.provenance;
  handles.certificates = summary.certificates;
  // Only a hull that is not covered needs the finer footprint.
  std::optional<analysis::AccessFootprintAnalysis> footprints;
  auto covers = [&](const analysis::GuardedCover &cover, Operation *access,
                    Value reference) {
    if (cover.empty())
      return false;
    if (cover.contains(access, reference, handles, nullptr))
      return true;
    if (!footprints)
      footprints.emplace(function, handles);
    return cover.contains(access, reference, handles, &*footprints);
  };
  function.walk([&](Operation *operation) {
    Value reference;
    if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
      reference = load.getReference();
    } else if (auto load = dyn_cast<sim::SimNetReadOp>(operation)) {
      reference = load.getNet();
    } else if (auto copy = dyn_cast<sim::SimRefCopyOp>(operation)) {
      reference = copy.getSource();
    } else if (auto store = dyn_cast<sim::SimRefStoreOp>(operation)) {
      reference = store.getReference();
    } else if (auto drive = dyn_cast<sim::SimDriverDriveOp>(operation)) {
      reference = drive.getDriver();
    } else if (auto drive = dyn_cast<sim::SimDriverDriveChangedOp>(operation)) {
      reference = drive.getDriver();
    } else {
      return;
    }
    if (covers(known, operation, reference) ||
        covers(taken, operation, reference))
      if (auto root = getConcreteRoot(reference, summary.provenance))
        accesses.push_back({operation, *root});
  });
}

} // namespace

FailureOr<StateDomainAnalysis>
StateDomainAnalysis::computeGuarded(sim::SimDesignOp design,
                                    bool proveInductiveRoots) {
  if (!isTwoStateSpecializationEnabled(design))
    return StateDomainAnalysis();
  if (design.getBody().empty()) {
    design.emitOpError("cannot analyze a design with no body");
    return failure();
  }
  ValueFactProgram program(design);
  size_t count = program.functions.size();
  SmallVector<SmallVector<CoveredAccess, 0>> accesses(count);
  SmallVector<SmallVector<RootWrite, 0>> writes(count);
  SmallVector<llvm::SmallDenseSet<unsigned, 8>> opaque(count);
  // The copies and everything they call.
  SmallVector<unsigned> reached;
  SmallVector<bool> isReached(count, false);
  SmallVector<SmallVector<unsigned, 2>> callees(count);
  for (size_t index = 0; index != count; ++index)
    if (schedule::has<schedule::Field::EvalInductiveTwoState>(
            program.functions[index])) {
      isReached[index] = true;
      reached.push_back(index);
    }
  for (size_t next = 0; next != reached.size(); ++next)
    for (const InvocationSummary &invocation :
         program.summaries[reached[next]].invocations) {
      if (!invocation.callee)
        continue;
      callees[reached[next]].push_back(*invocation.callee);
      if (!isReached[*invocation.callee]) {
        isReached[*invocation.callee] = true;
        reached.push_back(*invocation.callee);
      }
    }
  parallelFor(design.getContext(), 0, reached.size(), [&](size_t position) {
    unsigned index = reached[position];
    collectCoveredAccesses(program.summaries[index], accesses[index]);
    inventoryWrites(program, index, writes[index], opaque[index]);
  });
  // Connected nets share the values written to one of them.
  llvm::EquivalenceClasses<uint64_t> connected;
  for (auto connection :
       design.getBody().front().getOps<sim::SimNetConnectDeclOp>())
    connected.unionSets(connection.getLhsNetId(), connection.getRhsNetId());
  constexpr uint64_t everyRoot = UINT64_MAX;
  constexpr auto storage =
      static_cast<unsigned>(schedule::ComputeResourceKind::Storage);
  constexpr auto net =
      static_cast<unsigned>(schedule::ComputeResourceKind::Net);
  auto representative = [&](RootKey root) {
    if (root.first == net)
      if (auto found = connected.findLeader(root.second);
          found != connected.member_end())
        root.second = *found;
    return root;
  };
  DenseSet<Operation *> covered;
  for (unsigned index : reached)
    for (const CoveredAccess &access : accesses[index])
      covered.insert(access.operation);
  // The second half of the invariant of GuardedCover, for every access alike.
  // One guard admits a copy and everything it calls, so an X/Z that one of
  // them may write ends the cover of that state for all of them. Another copy
  // tests it again, or shares no guard with this one (NativeUnknownWrites).
  // NBAs take effect after the activation. The predicate of a path follows the
  // writes of that path, but it tests neither the values they write nor the
  // reads of them.
  auto findUnknownWrites = [&](const DenseMap<Value, StateDomainFact> &facts) {
    SmallVector<std::set<RootKey>> unknown(count);
    for (unsigned index : reached) {
      for (unsigned kind : opaque[index])
        unknown[index].insert({kind, everyRoot});
      for (const RootWrite &write : writes[index]) {
        if (write.staged || write.copyKnown || covered.contains(write.copy) ||
            (write.value &&
             getValueFact(facts, write.value).domain == StateDomain::TwoState))
          continue;
        if (write.root)
          unknown[index].insert(representative(*write.root));
        else if (write.resource != schedule::ComputeResourceKind::Unknown)
          unknown[index].insert(
              {static_cast<unsigned>(write.resource), everyRoot});
        else
          unknown[index].insert({{storage, everyRoot}, {net, everyRoot}});
      }
    }
    SmallVector<SmallVector<unsigned>> callers(count);
    for (unsigned caller : reached)
      for (unsigned callee : callees[caller])
        callers[callee].push_back(caller);
    auto propagate = [&](bool toCallers) {
      std::deque<unsigned> worklist;
      SmallVector<bool> queued(count, false);
      for (unsigned index : reached) {
        if (!unknown[index].empty()) {
          worklist.push_back(index);
          queued[index] = true;
        }
      }
      while (!worklist.empty()) {
        unsigned src = worklist.front();
        worklist.pop_front();
        queued[src] = false;
        ArrayRef<unsigned> neighbors = toCallers
                                           ? ArrayRef<unsigned>(callers[src])
                                           : ArrayRef<unsigned>(callees[src]);
        for (unsigned dst : neighbors) {
          if (dst == src)
            continue;
          size_t before = unknown[dst].size();
          unknown[dst].insert(unknown[src].begin(), unknown[src].end());
          if (unknown[dst].size() != before && !queued[dst]) {
            queued[dst] = true;
            worklist.push_back(dst);
          }
        }
      }
    };
    propagate(/*toCallers=*/true);
    propagate(/*toCallers=*/false);
    return unknown;
  };
  DenseMap<Value, StateDomainFact> facts;
  // Facts only rise and covers only shrink, so this ends.
  while (true) {
    KnownReads reads;
    reads.operations = covered;
    ValueFactSolver solver(program, std::move(reads));
    solver.solve();
    facts = solver.takeFacts();
    if (covered.empty())
      break;
    auto unknown = findUnknownWrites(facts);
    bool ended = false;
    for (unsigned index : reached)
      for (const CoveredAccess &access : accesses[index])
        if (unknown[index].count({access.root.first, everyRoot}) ||
            unknown[index].count(representative(access.root)))
          ended |= covered.erase(access.operation);
    if (!ended)
      break;
  }
  StateDomainAnalysis result;
  if (proveInductiveRoots) {
    FailureOr<StateDomainAnalysis> inductive = computeInductiveOnly(program);
    if (failed(inductive))
      return failure();
    result = std::move(*inductive);
  }
  result.facts = std::move(facts);
  result.coveredAccesses = std::move(covered);
  return result;
}

FailureOr<StateDomainAnalysis>
StateDomainAnalysis::compute(sim::SimDesignOp design,
                             bool proveInductiveRoots) {
  if (!isTwoStateSpecializationEnabled(design))
    return StateDomainAnalysis();
  if (design.getBody().empty()) {
    design.emitOpError("cannot analyze a design with no body");
    return failure();
  }
  ValueFactProgram program(design);
  if (!proveInductiveRoots) {
    FailureOr<DenseMap<Value, StateDomainFact>> facts =
        computeValueFacts(program, RootSet{});
    if (failed(facts))
      return failure();
    DenseMap<Value, StateDomainFact> guarded = *facts;
    return StateDomainAnalysis(std::move(*facts), std::move(guarded), {});
  }
  FailureOr<StateDomainAnalysis> analysis = computeInductiveOnly(program);
  if (failed(analysis))
    return failure();
  // Keep the longstanding value facts unconditional. The inductive root set
  // is a separate guarded capability: consumers may assume it only after
  // checking the corresponding unknown planes at a kernel boundary.
  FailureOr<DenseMap<Value, StateDomainFact>> unconditional =
      computeValueFacts(program, RootSet{});
  if (failed(unconditional))
    return failure();
  analysis->facts = std::move(*unconditional);
  return analysis;
}

FailureOr<StateDomainAnalysis>
StateDomainAnalysis::computeInductiveOnly(sim::SimDesignOp design) {
  if (!isTwoStateSpecializationEnabled(design))
    return StateDomainAnalysis();
  if (design.getBody().empty()) {
    design.emitOpError("cannot analyze a design with no body");
    return failure();
  }
  return computeInductiveOnly(ValueFactProgram(design));
}

FailureOr<StateDomainAnalysis>
StateDomainAnalysis::computeInductiveOnly(const ValueFactProgram &program) {
  sim::SimDesignOp design = program.design;
  RootSet candidates;
  DenseMap<uint64_t, unsigned> netDriverCounts;
  DenseMap<uint64_t, uint64_t> netWidths;
  DenseMap<uint64_t, bool> netHasFullDriver;
  DenseMap<uint64_t, SmallVector<uint64_t>> connectedNets;
  DenseSet<uint64_t> partialConnections;
  for (Operation &operation : design.getBody().front()) {
    if (auto storage = dyn_cast<sim::SimStorageDeclOp>(operation)) {
      if (isGuardableRoot(storage.getType()))
        candidates.insert(getRootKey(schedule::ComputeResourceKind::Storage,
                                     storage.getId()));
      continue;
    }
    if (auto net = dyn_cast<sim::SimNetDeclOp>(operation)) {
      if (hasUnknownPlane(net.getType())) {
        if (isGuardableRoot(net.getType()))
          candidates.insert(
              getRootKey(schedule::ComputeResourceKind::Net, net.getId()));
        if (std::optional<uint64_t> width =
                sim::getProvenanceSpan(net.getType()))
          netWidths[net.getId()] = *width;
        connectedNets[net.getId()];
        // LRM 6.6.7 and 28.16.2: custom resolution and charge decay are
        // additional value producers, absent from this driver-only proof.
        if (net.getNettypeAttr() ||
            net.getResolutionKind() == sim::NetResolutionKind::TriReg)
          partialConnections.insert(net.getId());
      }
      continue;
    }
    if (auto driver = dyn_cast<sim::SimDriverDeclOp>(operation)) {
      ++netDriverCounts[driver.getNetId()];
      std::optional<uint64_t> width = sim::getProvenanceSpan(driver.getType());
      uint64_t low = driver.getDrivenLowAttr()
                         ? driver.getDrivenLowAttr().getValue().getZExtValue()
                         : 0;
      uint64_t drivenWidth =
          driver.getDrivenWidthAttr()
              ? driver.getDrivenWidthAttr().getValue().getZExtValue()
              : width.value_or(0);
      netHasFullDriver[driver.getNetId()] =
          width && low == 0 && drivenWidth == *width &&
          driver.getStrength0() != sim::Strength::HighZ &&
          driver.getStrength1() != sim::Strength::HighZ;
    }
  }
  // Full-width net connections form one resolved value.  A component with
  // exactly one full-width driver cannot create X from resolution and is a
  // valid guarded two-state root.  Multiple drivers can conflict, and partial
  // connections can leave Z bits, so the whole-root proof rejects those
  // components conservatively. High-Z drive strength can create Z from a
  // known payload (LRM 6.3.2), so neither polarity may have high-Z strength.
  // This retains ordinary one-driver port aliases
  // instead of poisoning the entire transitive state closure.
  for (sim::SimNetConnectDeclOp connection :
       design.getBody().front().getOps<sim::SimNetConnectDeclOp>()) {
    uint64_t lhs = connection.getLhsNetId();
    uint64_t rhs = connection.getRhsNetId();
    connectedNets[lhs].push_back(rhs);
    connectedNets[rhs].push_back(lhs);
    auto lhsWidth = netWidths.find(lhs);
    auto rhsWidth = netWidths.find(rhs);
    if (lhsWidth == netWidths.end() || rhsWidth == netWidths.end() ||
        connection.getLhsOffset() != 0 || connection.getRhsOffset() != 0 ||
        connection.getWidth() != lhsWidth->second ||
        connection.getWidth() != rhsWidth->second) {
      partialConnections.insert(lhs);
      partialConnections.insert(rhs);
    }
  }
  DenseSet<uint64_t> visitedNets;
  for (auto [net, unused] : connectedNets) {
    if (!visitedNets.insert(net).second)
      continue;
    SmallVector<uint64_t> component{net};
    bool partial = false;
    uint64_t driverCount = 0;
    bool fullDriver = false;
    for (size_t index = 0; index != component.size(); ++index) {
      uint64_t member = component[index];
      partial |= partialConnections.contains(member);
      driverCount += netDriverCounts.lookup(member);
      fullDriver |= netHasFullDriver.lookup(member);
      for (uint64_t neighbor : connectedNets.lookup(member))
        if (visitedNets.insert(neighbor).second)
          component.push_back(neighbor);
    }
    if (!partial && driverCount == 1 && fullDriver)
      continue;
    for (uint64_t member : component)
      candidates.erase(getRootKey(schedule::ComputeResourceKind::Net, member));
  }

  // Writes and provenance do not change during root rejection. Inventory
  // them once, including effects without an SSA payload, instead of walking
  // every function again for each wave of the guarded fixed point. Each
  // function's inventory reads only its own body and summary.
  SmallVector<SmallVector<RootWrite, 0>> writesByFunction(
      program.summaries.size());
  SmallVector<llvm::SmallDenseSet<unsigned, 8>> opaqueByFunction(
      program.summaries.size());
  parallelFor(design.getContext(), 0, program.summaries.size(),
              [&](size_t index) {
                inventoryWrites(program, index, writesByFunction[index],
                                opaqueByFunction[index]);
              });
  SmallVector<RootWrite> writes;
  llvm::SmallDenseSet<unsigned, 8> opaqueWriteResources;
  for (auto [functionWrites, opaque] :
       llvm::zip_equal(writesByFunction, opaqueByFunction)) {
    llvm::append_range(writes, functionWrites);
    opaqueWriteResources.insert(opaque.begin(), opaque.end());
  }
  // Each wave rejects the candidates some write may leave four-state. Writes
  // whose function and copied root kept their facts keep their verdict, and
  // a root they would reject is gone already, so a wave checks only the
  // writes its rejections reach.
  SmallVector<SmallVector<unsigned>> writesOf(program.summaries.size());
  DenseMap<RootKey, SmallVector<unsigned>> copiesOf;
  for (auto [index, write] : llvm::enumerate(writes)) {
    writesOf[write.function].push_back(index);
    if (write.copiedRoot)
      copiesOf[*write.copiedRoot].push_back(index);
  }
  SmallVector<unsigned> pendingWrites(writes.size());
  std::iota(pendingWrites.begin(), pendingWrites.end(), 0u);
  ValueFactSolver solver(program, KnownReads{candidates, {}});
  solver.solve();
  while (true) {
    const DenseMap<Value, StateDomainFact> &facts = solver.getFacts();
    RootSet rejected;
    bool rejectAllResources = false;
    llvm::SmallDenseSet<unsigned, 8> rejectedResources;
    rejectedResources.insert(opaqueWriteResources.begin(),
                             opaqueWriteResources.end());
    for (unsigned index : pendingWrites) {
      const RootWrite &write = writes[index];
      if ((write.value &&
           getValueFact(facts, write.value).domain == StateDomain::TwoState) ||
          write.copyKnown ||
          (write.copiedRoot && candidates.contains(*write.copiedRoot)))
        continue;
      if (write.root) {
        if (candidates.contains(*write.root))
          rejected.insert(*write.root);
      } else if (write.resource == schedule::ComputeResourceKind::Unknown) {
        rejectAllResources = true;
      } else {
        rejectedResources.insert(static_cast<unsigned>(write.resource));
      }
    }
    if (rejectAllResources || !rejectedResources.empty())
      for (RootKey root : candidates)
        if (rejectAllResources || rejectedResources.contains(root.first))
          rejected.insert(root);
    if (rejected.empty())
      break;
    for (RootKey root : rejected)
      candidates.erase(root);
    SmallVector<unsigned> changed;
    solver.reject(rejected, changed);
    pendingWrites.clear();
    for (unsigned function : changed)
      llvm::append_range(pendingWrites, writesOf[function]);
    for (RootKey root : rejected)
      if (auto found = copiesOf.find(root); found != copiesOf.end())
        llvm::append_range(pendingWrites, found->second);
    llvm::sort(pendingWrites);
    pendingWrites.erase(std::unique(pendingWrites.begin(), pendingWrites.end()),
                        pendingWrites.end());
  }

  DenseMap<Value, StateDomainFact> guardedFacts = solver.takeFacts();

  SmallVector<InductiveStateRoot> inductiveRoots;
  inductiveRoots.reserve(candidates.size());
  for (RootKey root : candidates)
    inductiveRoots.push_back(
        {static_cast<schedule::ComputeResourceKind>(root.first), root.second});
  llvm::sort(inductiveRoots, [](const auto &lhs, const auto &rhs) {
    return std::tie(lhs.resource, lhs.descriptor) <
           std::tie(rhs.resource, rhs.descriptor);
  });
  return StateDomainAnalysis(DenseMap<Value, StateDomainFact>{},
                             std::move(guardedFacts),
                             std::move(inductiveRoots));
}

FailureOr<StateDomainAnalysis>
StateDomainAnalysis::computeAssumingKnownState(sim::SimDesignOp design) {
  if (!isTwoStateSpecializationEnabled(design))
    return StateDomainAnalysis();
  if (design.getBody().empty()) {
    design.emitOpError("cannot analyze a design with no body");
    return failure();
  }
  RootSet assumedKnown = collectGuardableRoots(design);
  ValueFactProgram program(design);
  FailureOr<DenseMap<Value, StateDomainFact>> guarded =
      computeValueFacts(program, assumedKnown);
  if (failed(guarded))
    return failure();
  FailureOr<DenseMap<Value, StateDomainFact>> unconditional =
      computeValueFacts(program, RootSet{});
  if (failed(unconditional))
    return failure();
  SmallVector<InductiveStateRoot> roots;
  roots.reserve(assumedKnown.size());
  for (RootKey root : assumedKnown)
    roots.push_back(
        {static_cast<schedule::ComputeResourceKind>(root.first), root.second});
  llvm::sort(roots, [](const auto &lhs, const auto &rhs) {
    return std::tie(lhs.resource, lhs.descriptor) <
           std::tie(rhs.resource, rhs.descriptor);
  });
  return StateDomainAnalysis(std::move(*unconditional), std::move(*guarded),
                             std::move(roots));
}

FailureOr<std::pair<StateDomainAnalysis, StateDomainAnalysis>>
StateDomainAnalysis::computeForSpecialization(sim::SimDesignOp design,
                                              bool proveInductiveRoots) {
  if (!isTwoStateSpecializationEnabled(design))
    return std::make_pair(StateDomainAnalysis(), StateDomainAnalysis());
  if (design.getBody().empty()) {
    design.emitOpError("cannot analyze a design with no body");
    return failure();
  }
  ValueFactProgram program(design);
  auto unconditional = computeValueFacts(program, RootSet{});
  if (failed(unconditional))
    return failure();
  FailureOr<StateDomainAnalysis> inductive =
      proveInductiveRoots
          ? computeInductiveOnly(program)
          : FailureOr<StateDomainAnalysis>(StateDomainAnalysis(
                DenseMap<Value, StateDomainFact>{}, *unconditional, {}));
  if (failed(inductive))
    return failure();
  inductive->facts = std::move(*unconditional);
  RootSet assumedKnown = collectGuardableRoots(design);
  auto guarded = computeValueFacts(program, assumedKnown);
  if (failed(guarded))
    return failure();
  SmallVector<InductiveStateRoot> roots;
  roots.reserve(assumedKnown.size());
  for (RootKey root : assumedKnown)
    roots.push_back(
        {static_cast<schedule::ComputeResourceKind>(root.first), root.second});
  llvm::sort(roots, [](const auto &lhs, const auto &rhs) {
    return std::tie(lhs.resource, lhs.descriptor) <
           std::tie(rhs.resource, rhs.descriptor);
  });
  return std::make_pair(std::move(*inductive),
                        StateDomainAnalysis(DenseMap<Value, StateDomainFact>{},
                                            std::move(*guarded),
                                            std::move(roots)));
}

StateDomainFact StateDomainAnalysis::get(Value value) const {
  auto found = facts.find(value);
  if (found != facts.end() && found->second.domain != StateDomain::Bottom)
    return found->second;
  if (!hasUnknownPlane(value.getType()))
    return twoState(StateDomainReason::NonLogic);
  return mayFourState(StateDomainReason::Unresolved);
}

bool StateDomainAnalysis::isTwoState(Value value) const {
  return get(value).domain == StateDomain::TwoState;
}

StateDomainFact StateDomainAnalysis::getWithInductiveRoots(Value value) const {
  auto found = guardedFacts.find(value);
  if (found != guardedFacts.end() &&
      found->second.domain != StateDomain::Bottom)
    return found->second;
  if (!hasUnknownPlane(value.getType()))
    return twoState(StateDomainReason::NonLogic);
  return mayFourState(StateDomainReason::Unresolved);
}

bool StateDomainAnalysis::isTwoStateWithInductiveRoots(Value value) const {
  return getWithInductiveRoots(value).domain == StateDomain::TwoState;
}

bool StateDomainAnalysis::isCoveredAccess(Operation *access) const {
  return coveredAccesses.contains(access);
}

bool StateDomainAnalysis::isInductivelyTwoState(
    schedule::ComputeResourceKind resource, uint64_t descriptor) const {
  return llvm::is_contained(inductiveRoots,
                            InductiveStateRoot{resource, descriptor});
}

} // namespace talos
