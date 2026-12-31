//===- HandleDataflowAnalysis.cpp - SSA reference dataflow
//------------------===//
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Analysis/DataFlow/IntegerRangeAnalysis.h"
#include "mlir/Analysis/DataFlow/SparseAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "talos/Analysis/LogicBitAnalysis.h"
#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/ScopedIntegerRangeAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationContextCache.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/Support/xxhash.h"

#include <climits>
#include <memory>
#include <mutex>
#include <vector>

using namespace mlir;
namespace talos::analysis {
namespace {
schedule::ComputeResourceKind resourceKind(Type type) {
  // An argument for a formal passed by reference is a variable, a class
  // property or an element of an array, never a net (IEEE 1800-2023 13.5.2).
  if (isa<sim::RefType, sim::ArgumentRefType, sim::ReferencePathType>(type))
    return schedule::ComputeResourceKind::Storage;
  if (isa<sim::NetType, sim::DriverType>(type))
    return schedule::ComputeResourceKind::Net;
  if (isa<sim::EventType>(type))
    return schedule::ComputeResourceKind::Event;
  return schedule::ComputeResourceKind::Unknown;
}
/// Known-conditional bounds proofs name at most this many selectors; more
/// forget the proof rather than grow every reference fact.
constexpr size_t maximumKnownSelectors = 4;
/// Finite candidate sets across virtual-interface or conditional handle joins
/// are capped so dataflow stays bounded; larger joins fall back to unknown.
constexpr size_t maximumCandidateHandles = 256;

bool isCandidateEligible(const HandleFact &fact) {
  if (fact.formal.has_value())
    return false;
  return (fact.resource == schedule::ComputeResourceKind::Storage ||
          fact.resource == schedule::ComputeResourceKind::Net) &&
         fact.descriptor.has_value() && fact.rootWidth != 0;
}

HandleFact asDynamicCandidate(HandleFact fact) {
  fact.dynamic = true;
  if (fact.low > fact.rootWidth || fact.width > fact.rootWidth - fact.low) {
    fact.low = 0;
    fact.width = fact.rootWidth;
  }
  return fact;
}

bool candidateKeyLess(const HandleFact &lhs, const HandleFact &rhs) {
  return std::tuple{unsigned(lhs.resource), lhs.descriptor.has_value(),
                    lhs.descriptor.value_or(0), lhs.rootWidth} <
         std::tuple{unsigned(rhs.resource), rhs.descriptor.has_value(),
                    rhs.descriptor.value_or(0), rhs.rootWidth};
}

bool sameCandidateKey(const HandleFact &lhs, const HandleFact &rhs) {
  return lhs.resource == rhs.resource && lhs.descriptor == rhs.descriptor &&
         lhs.rootWidth == rhs.rootWidth;
}

bool mergeCandidateLists(ArrayRef<HandleFact> lhs, ArrayRef<HandleFact> rhs,
                         SmallVectorImpl<HandleFact> &out) {
  out.clear();
  out.reserve(std::min(lhs.size() + rhs.size(), maximumCandidateHandles));
  auto push = [&](HandleFact cand) -> bool {
    cand = asDynamicCandidate(cand);
    if (!out.empty() && sameCandidateKey(out.back(), cand)) {
      HandleFact &prev = out.back();
      bool inBounds = prev.low <= prev.rootWidth &&
                      prev.width <= prev.rootWidth - prev.low &&
                      cand.low <= cand.rootWidth &&
                      cand.width <= cand.rootWidth - cand.low;
      uint64_t low = inBounds ? std::min(prev.low, cand.low) : 0;
      uint64_t end =
          inBounds ? std::max(prev.low + prev.width, cand.low + cand.width)
                   : prev.rootWidth;
      prev.low = low;
      prev.width = end - low;
      prev.dynamic = true;
      return true;
    }
    if (out.size() == maximumCandidateHandles)
      return false;
    out.push_back(cand);
    return true;
  };
  size_t i = 0, j = 0;
  while (i < lhs.size() && j < rhs.size()) {
    if (candidateKeyLess(lhs[i], rhs[j])) {
      if (!push(lhs[i++]))
        return false;
    } else {
      if (!push(rhs[j++]))
        return false;
    }
  }
  while (i < lhs.size())
    if (!push(lhs[i++]))
      return false;
  while (j < rhs.size())
    if (!push(rhs[j++]))
      return false;
  return !out.empty();
}

struct ReferenceValue {
  bool initialized = false;
  bool isNull = false;
  HandleFact target;
  SmallVector<HandleFact, 0> candidates;
  HandleCertificate proof;
  bool operator==(const ReferenceValue &rhs) const {
    return initialized == rhs.initialized && isNull == rhs.isNull &&
           target == rhs.target && candidates == rhs.candidates &&
           proof == rhs.proof;
  }
  static ReferenceValue unknown() { return {true, false, {}, {}, {}}; }
  static ReferenceValue null() { return {true, true, {}, {}, {}}; }
  static ReferenceValue fromCandidates(SmallVector<HandleFact, 0> list) {
    ReferenceValue value{true, false, {}, std::move(list), {}};
    return value;
  }
  static ReferenceValue join(ReferenceValue lhs, ReferenceValue rhs) {
    if (!lhs.initialized)
      return rhs;
    if (!rhs.initialized || lhs == rhs)
      return lhs;
    if (lhs.isNull && rhs.isNull)
      return lhs;
    if (lhs.isNull) {
      if (!rhs.candidates.empty())
        return rhs;
      if (isCandidateEligible(rhs.target))
        return fromCandidates({asDynamicCandidate(rhs.target)});
      return unknown();
    }
    if (rhs.isNull) {
      if (!lhs.candidates.empty())
        return lhs;
      if (isCandidateEligible(lhs.target))
        return fromCandidates({asDynamicCandidate(lhs.target)});
      return unknown();
    }
    auto &a = lhs.target;
    const auto &b = rhs.target;
    if (a.resource == schedule::ComputeResourceKind::Unknown ||
        a.resource != b.resource || a.descriptor != b.descriptor ||
        a.formal != b.formal || a.rootWidth != b.rootWidth) {
      SmallVector<HandleFact, 2> leftList, rightList;
      if (!lhs.candidates.empty())
        leftList.assign(lhs.candidates.begin(), lhs.candidates.end());
      else if (isCandidateEligible(lhs.target))
        leftList.push_back(asDynamicCandidate(lhs.target));
      else
        return unknown();
      if (!rhs.candidates.empty())
        rightList.assign(rhs.candidates.begin(), rhs.candidates.end());
      else if (isCandidateEligible(rhs.target))
        rightList.push_back(asDynamicCandidate(rhs.target));
      else
        return unknown();
      SmallVector<HandleFact, 0> merged;
      if (!mergeCandidateLists(leftList, rightList, merged))
        return unknown();
      return fromCandidates(std::move(merged));
    }
    bool exact =
        a.low == b.low && a.width == b.width && !a.dynamic && !b.dynamic;
    bool inBounds = a.low <= a.rootWidth && a.width <= a.rootWidth - a.low &&
                    b.low <= b.rootWidth && b.width <= b.rootWidth - b.low;
    uint64_t low = inBounds ? std::min(a.low, b.low) : 0;
    uint64_t end =
        inBounds ? std::max(a.low + a.width, b.low + b.width) : a.rootWidth;
    a.low = low;
    a.width = end - low;
    // Effect consumers need the bounded union of static views. A varying
    // address at a CFG join is not an unbounded dynamic selector; the separate
    // lowering certificate loses its constant-address proof below.
    a.dynamic |= b.dynamic || !inBounds;
    lhs.proof.constantAddress &= rhs.proof.constantAddress && exact;
    lhs.proof.projected &= rhs.proof.projected && exact;
    lhs.proof.projectedRoot &= rhs.proof.projectedRoot;
    lhs.proof.inBounds &= rhs.proof.inBounds;
    lhs.proof.inBoundsIfKnown &= rhs.proof.inBoundsIfKnown;
    for (Value selector : rhs.proof.knownSelectors)
      if (lhs.proof.inBoundsIfKnown &&
          !llvm::is_contained(lhs.proof.knownSelectors, selector))
        lhs.proof.knownSelectors.push_back(selector);
    if (!lhs.proof.inBoundsIfKnown ||
        lhs.proof.knownSelectors.size() > maximumKnownSelectors) {
      lhs.proof.inBoundsIfKnown = false;
      lhs.proof.knownSelectors.clear();
    }
    if (!lhs.proof.laneKnown || !rhs.proof.laneKnown ||
        lhs.proof.low != rhs.proof.low || lhs.proof.width != rhs.proof.width ||
        lhs.proof.stride != rhs.proof.stride ||
        lhs.proof.clipped != rhs.proof.clipped) {
      lhs.proof.laneKnown = false;
      lhs.proof.low = lhs.proof.width = lhs.proof.stride = 0;
      lhs.proof.clipped = false;
    }
    if (lhs.proof.directDynamicSelection != rhs.proof.directDynamicSelection)
      lhs.proof.directDynamicSelection = {};
    return lhs;
  }
  void print(raw_ostream &os) const {
    if (!initialized)
      os << "bottom";
    else if (isNull)
      os << "null";
    else if (!candidates.empty())
      os << "candidates=" << candidates.size();
    else
      os << "resource=" << unsigned(target.resource) << " low=" << target.low
         << " width=" << target.width << " dynamic=" << target.dynamic;
  }
};
using ReferenceLattice = dataflow::Lattice<ReferenceValue>;
class ReferenceAnalysis
    : public dataflow::SparseForwardDataFlowAnalysis<ReferenceLattice> {
public:
  ReferenceAnalysis(DataFlowSolver &solver,
                    const DenseMap<uint64_t, uint64_t> &driverNets,
                    ScopedIntegerRangeAnalysis *scopedRanges, bool logicBits)
      : SparseForwardDataFlowAnalysis(solver), driverNets(driverNets),
        scopedRanges(scopedRanges), logicBits(logicBits) {}
  LogicalResult visitOperation(Operation *op,
                               ArrayRef<const ReferenceLattice *> operands,
                               ArrayRef<ReferenceLattice *> results) override {
    auto put = [&](ReferenceValue value) {
      for (auto *result : results)
        propagateIfChanged(result, result->join(value));
    };
    auto declare = [&](Value result, schedule::ComputeResourceKind resource,
                       std::optional<uint64_t> descriptor,
                       bool projected = false) {
      auto width = sim::getElementStorageSpan(result.getType());
      if (!width || resource == schedule::ComputeResourceKind::Unknown)
        return put(ReferenceValue::unknown());
      ReferenceValue value{
          true, false, {resource, descriptor, {}, 0, *width, *width}, {}, {}};
      value.proof = {resource == schedule::ComputeResourceKind::Storage &&
                         bool(descriptor),
                     true,
                     0,
                     *width,
                     0,
                     false,
                     {}};
      value.proof.inBounds = value.proof.inBoundsIfKnown = true;
      value.proof.projected = projected;
      value.proof.projectedRoot = projected;
      put(value);
    };
    auto forgetSelection = [&]() {
      ReferenceValue value = operands.front()->getValue();
      if (!value.initialized)
        return;
      if (value.isNull)
        return put(value);
      if (!value.candidates.empty()) {
        for (HandleFact &cand : value.candidates) {
          cand.low = 0;
          cand.width = cand.rootWidth;
          cand.dynamic = true;
        }
        value.proof = {};
        return put(value);
      }
      bool rooted = value.proof.projectedRoot;
      value.target.low = 0;
      value.target.width = value.target.rootWidth;
      value.target.dynamic = true;
      value.proof = {};
      value.proof.projectedRoot = rooted;
      put(value);
    };
    auto select = [&](Value result, std::optional<uint64_t> offset,
                      bool array) {
      ReferenceValue value = operands.front()->getValue();
      auto width = sim::getElementStorageSpan(result.getType());
      if (!value.initialized)
        return;
      if (value.isNull)
        return put(ReferenceValue::null());
      if (!value.candidates.empty()) {
        if (!width)
          return put(ReferenceValue::unknown());
        auto parentWidth =
            sim::getElementStorageSpan(op->getOperand(0).getType());
        for (HandleFact &cand : value.candidates) {
          if (offset && parentWidth && *offset <= *parentWidth &&
              *width <= *parentWidth - *offset && cand.low <= cand.rootWidth &&
              *offset <= cand.rootWidth - cand.low &&
              *width <= cand.rootWidth - cand.low - *offset &&
              cand.width == *parentWidth) {
            cand.low += *offset;
            cand.width = *width;
          } else {
            cand.low = 0;
            cand.width = cand.rootWidth;
          }
          cand.dynamic = true;
        }
        value.proof = {};
        return put(value);
      }
      if (value.target.resource == schedule::ComputeResourceKind::Unknown ||
          !width)
        return put(ReferenceValue::unknown());
      auto &p = value.target;
      auto &c = value.proof;
      if (offset && (p.low > p.rootWidth || *offset > p.rootWidth - p.low ||
                     *width > p.rootWidth - p.low - *offset))
        return forgetSelection();
      if (offset) {
        auto parentWidth =
            sim::getElementStorageSpan(op->getOperand(0).getType());
        if (!parentWidth || *offset > *parentWidth ||
            *width > *parentWidth - *offset || p.width < *parentWidth)
          return forgetSelection();
        // A CFG join can describe several addresses with one bounded hull.
        // Apply the selection to every possible view, preserving that hull.
        // Dynamic clipped views retain their full conservative effect range.
        if (!p.dynamic) {
          p.low += *offset;
          p.width -= *parentWidth - *width;
        }
        if (c.laneKnown && !c.clipped && *offset <= c.width &&
            *width <= c.width - *offset) {
          c.low += *offset;
          c.width = *width;
        } else {
          c.laneKnown = false;
          c.low = c.width = c.stride = 0;
          c.clipped = false;
        }
        // LRM 7.4.5, 11.5.1: a fixed field of an indexed element retains the
        // bounded dynamic selection certificate. Lowering combines its constant
        // field offset with the selected element before accessing the canonical
        // planes.
        if (c.directDynamicSelection)
          c.directDynamicSelection = result;
      } else {
        bool selectorValid = false;
        Value selector = op->getOperand(1);
        auto selectorWidth = sim::getPackedWidth(selector.getType());
        Type parentType =
            llvm::TypeSwitch<Type, Type>(op->getOperand(0).getType())
                .Case<sim::RefType, sim::DriverType>(
                    [](auto type) { return type.getElementType(); });
        // The inclusive signed selector values that address storage. Dynamic
        // extracts and word views use physical bit offsets, including when
        // their parent is an array. Declaration indices apply only to
        // ref.array_element.
        std::optional<std::pair<int64_t, int64_t>> validSelectors;
        if (!array) {
          auto parentWidth = sim::getElementStorageSpan(parentType);
          if (parentWidth && *width <= *parentWidth &&
              *parentWidth - *width <= uint64_t(INT64_MAX))
            validSelectors = {0, int64_t(*parentWidth - *width)};
        } else if (auto arrayType =
                       dyn_cast<sim::UnpackedArrayType>(parentType)) {
          validSelectors = {
              std::min(arrayType.getLeft(), arrayType.getRight()),
              std::max(arrayType.getLeft(), arrayType.getRight())};
        } else if (auto arrayType =
                       dyn_cast<sim::PackedArrayType>(parentType)) {
          validSelectors = {
              std::min(arrayType.getLeft(), arrayType.getRight()),
              std::max(arrayType.getLeft(), arrayType.getRight())};
        }
        unsigned comparisonWidth =
            std::max<unsigned>(selectorWidth.value_or(0), 65);
        auto covers = [&](const APInt &low, const APInt &high) {
          return validSelectors &&
                 low.sext(comparisonWidth)
                     .sge(
                         APInt(comparisonWidth, validSelectors->first, true)) &&
                 high.sext(comparisonWidth)
                     .sle(APInt(comparisonWidth, validSelectors->second, true));
        };
        if (selectorWidth && *selectorWidth <= 128 &&
            isa<IntegerType, sim::LogicType>(selector.getType())) {
          std::optional<ConstantIntRanges> bounds;
          if (isa<IntegerType>(selector.getType())) {
            auto *range = getOrCreateFor<dataflow::IntegerValueRangeLattice>(
                getProgramPointAfter(op), selector);
            if (range->getValue().isUninitialized())
              return;
            bounds = range->getValue().getValue();
          }
          if (scopedRanges) {
            const auto *scoped = getOrCreateFor<ScopedRangeLattice>(
                getProgramPointAfter(op), getProgramPointBefore(op));
            if (!scoped->reachable)
              return;
            if (auto constraint = scopedRanges->getRange(selector, *scoped))
              bounds = bounds ? bounds->intersection(*constraint) : *constraint;
          }
          if (bounds) {
            selectorValid = covers(bounds->smin(), bounds->smax());
            if (!selectorValid && validSelectors && scopedRanges) {
              const auto *scoped = getOrCreateFor<ScopedRangeLattice>(
                  getProgramPointAfter(op), getProgramPointBefore(op));
              selectorValid = scopedRanges->proveBounds(
                  selector, *scoped,
                  APInt(comparisonWidth, validSelectors->first, true),
                  APInt(comparisonWidth, validSelectors->second, true));
            }
          }
        }
        // A four-state selector without that unconditional proof can still
        // address storage for every value it takes once known. Its
        // selections are then invalid only through X/Z bits (IEEE 1800-2023
        // 7.4.5, 11.5.1), which consumers must exclude separately.
        bool validIfKnown = selectorValid;
        if (!selectorValid && logicBits && selectorWidth &&
            isa<sim::LogicType>(selector.getType())) {
          const LogicBitFacts &bits = getOrCreateFor<LogicBitLattice>(
                                          getProgramPointAfter(op), selector)
                                          ->getValue();
          if (!bits.initialized)
            return;
          if (bits.known.getBitWidth() == *selectorWidth) {
            auto [low, high] = getKnownValueSignedRange(bits);
            validIfKnown = covers(low, high);
          }
        }
        c.inBounds &= selectorValid;
        c.inBoundsIfKnown &= validIfKnown;
        if (c.inBoundsIfKnown && !selectorValid &&
            !llvm::is_contained(c.knownSelectors, selector)) {
          if (c.knownSelectors.size() == maximumKnownSelectors) {
            c.inBoundsIfKnown = false;
            c.knownSelectors.clear();
          } else {
            c.knownSelectors.push_back(selector);
          }
        }
        bool wholeRoot = !p.dynamic && p.low == 0 && p.width == p.rootWidth &&
                         c.constantAddress;
        // Array selectors validate against their declared parent range before
        // adding its fixed root offset (LRM 7.4.5). A bounded array field is
        // therefore as direct as a whole-root array. Packed part-selects need
        // the whole-root proof unless they are proven contained, because they
        // can overlap a boundary.
        bool boundedArray = array && !p.dynamic && c.constantAddress &&
                            c.laneKnown && !c.clipped;
        // A packed part-select proven to lie within its fixed parent cannot
        // reach the parent's boundary, so it needs no clipping there
        // (IEEE 1800-2023 11.5.1) and is as direct as a whole-root one.
        bool containedPacked =
            !array && !p.dynamic && c.constantAddress && selectorValid;
        auto stride = array ? sim::getArrayElementStorageStride(parentType)
                            : std::optional<uint64_t>{1};
        bool lane = !p.dynamic && c.laneKnown && *width && stride &&
                    (!array || c.width % *stride == 0);
        c.constantAddress = c.projected = false;
        c.laneKnown = lane;
        if (lane) {
          c.width = *width;
          c.stride = *stride;
          c.clipped = !array;
        } else {
          c.low = c.width = c.stride = 0;
          c.clipped = false;
        }
        c.directDynamicSelection = (wholeRoot || boundedArray ||
                                    containedPacked || c.directDynamicSelection)
                                       ? result
                                       : Value{};
        p.dynamic = true;
      }
      put(value);
    };
    llvm::TypeSwitch<Operation *>(op)
        .Case<sim::SimContextStorageOp>([&](auto x) {
          declare(x.getResult(), schedule::ComputeResourceKind::Storage,
                  x.getId(), /*projected=*/true);
        })
        .Case<sim::SimContextNetOp>([&](auto x) {
          declare(x.getResult(), schedule::ComputeResourceKind::Net, x.getId(),
                  /*projected=*/true);
        })
        .Case<sim::SimContextEventOp>([&](auto x) {
          declare(x.getResult(), schedule::ComputeResourceKind::Event,
                  x.getId());
        })
        .Case<sim::SimContextDriverOp>([&](auto x) {
          auto net = driverNets.find(x.getId());
          declare(
              x.getResult(),
              net == driverNets.end() ? schedule::ComputeResourceKind::Unknown
                                      : schedule::ComputeResourceKind::Net,
              net == driverNets.end() ? std::nullopt
                                      : std::optional<uint64_t>(net->second));
        })
        .Case<sim::SimRefAllocOp>([&](auto x) {
          declare(x.getResult(), schedule::ComputeResourceKind::Local, {});
        })
        .Case<sim::SimRefNullOp, sim::SimNetNullOp>(
            [&](auto) { put(ReferenceValue::null()); })
        .Case<arith::SelectOp>([&](auto x) {
          if (resourceKind(x.getType()) ==
              schedule::ComputeResourceKind::Unknown)
            return put(ReferenceValue::unknown());
          put(ReferenceValue::join(operands[1]->getValue(),
                                   operands[2]->getValue()));
        })
        .Case<sim::SimRefExtractOp, sim::SimNetExtractOp,
              sim::SimDriverExtractOp>(
            [&](auto x) { select(x.getResult(), x.getLowBit(), false); })
        .Case<sim::SimRefDynExtractOp, schedule::NativeWordViewOp,
              sim::SimDriverDynExtractOp>(
            [&](auto x) { select(x.getResult(), {}, false); })
        .Case<sim::SimRefArrayElementOp, sim::SimDriverArrayElementOp>(
            [&](auto x) { select(x.getResult(), {}, true); })
        .Case<sim::SimRefSubelementOp, sim::SimDriverSubelementOp>([&](auto x) {
          Type type = x.getInput().getType().getElementType();
          uint64_t low = 0;
          for (int64_t index : x.getIndices()) {
            if (index < 0 || uint64_t(index) > UINT_MAX)
              return forgetSelection();
            auto child = sim::getAggregateProvenanceSubelement(type, index);
            if (!child || child->first > UINT64_MAX - low)
              return forgetSelection();
            low += child->first;
            type = sim::getAggregateElementType(type, index);
          }
          select(x.getResult(), low, false);
        })
        // A formal passed by reference shares the representation of its actual
        // (IEEE 1800-2023 13.5.2): the erased handle names the same bits. It
        // proves no address for lowering.
        .Case<sim::SimArgumentRefFromRefOp, sim::SimArgumentRefRetypeOp,
              sim::SimArgumentRefFromPathOp,
              sim::SimCovergroupTypeOptionReferenceOp>([&](Operation *op) {
          // A type option also carries the context before its static field.
          unsigned index = isa<sim::SimCovergroupTypeOptionReferenceOp>(op);
          ReferenceValue value = operands[index]->getValue();
          if (!value.initialized)
            return;
          value.proof = {};
          put(value);
        })
        // Class properties and instance options live in their objects.
        .Case<sim::SimArgumentRefFromManagedOp,
              sim::SimCovergroupOptionReferenceOp>([&](auto) {
          ReferenceValue value = ReferenceValue::unknown();
          value.target.resource = schedule::ComputeResourceKind::Object;
          put(value);
        })
        // An access to an element of an array or string counts as one to the
        // variable that holds it (7.5, 7.8, 7.10, 6.16).
        .Case<sim::SimReferencePathIndexOp, sim::SimReferencePathAssocOp,
              sim::SimReferencePathStringCharacterOp,
              sim::SimReferencePathAggregateElementOp,
              sim::SimReferencePathAggregateSliceOp>([&](auto x) {
          Value owner = x.getOwnerReference();
          if (!owner)
            return put(ReferenceValue::unknown());
          const ReferenceLattice *held = nullptr;
          for (auto [operand, lattice] :
               llvm::zip_equal(op->getOperands(), operands))
            if (operand == owner)
              held = lattice;
          ReferenceValue value = held->getValue();
          if (!value.initialized)
            return;
          if (value.isNull)
            return put(ReferenceValue::null());
          value.proof = {};
          if (!value.candidates.empty()) {
            for (HandleFact &cand : value.candidates) {
              if (cand.rootWidth) {
                cand.low = 0;
                cand.width = cand.rootWidth;
                cand.dynamic = true;
              }
            }
            return put(value);
          }
          // Object and unknown targets have no range.
          if (value.target.rootWidth) {
            value.target.low = 0;
            value.target.width = value.target.rootWidth;
            value.target.dynamic = true;
          }
          put(value);
        })
        .Default([&](Operation *) { put(ReferenceValue::unknown()); });
    return success();
  }

private:
  void setToEntryState(ReferenceLattice *lattice) override {
    ReferenceValue value = ReferenceValue::unknown();
    auto argument = dyn_cast<BlockArgument>(lattice->getAnchor());
    auto function =
        argument ? dyn_cast<sim::SimFuncOp>(argument.getOwner()->getParentOp())
                 : sim::SimFuncOp{};
    if (!function || argument.getOwner() != &function.getBody().front())
      return propagateIfChanged(lattice, lattice->join(value));
    unsigned index = argument.getArgNumber();
    auto resource = resourceKind(argument.getType());
    auto erased = dyn_cast<sim::ArgumentRefType>(argument.getType());
    auto width = sim::getElementStorageSpan(erased ? erased.getElementType()
                                                   : argument.getType());
    if (resource == schedule::ComputeResourceKind::Unknown || !width ||
        (isa<sim::DriverType>(argument.getType()) &&
         function.getArgAttr(index,
                             sim::metadata::UserNetDriver::getNameStr())))
      return propagateIfChanged(lattice, lattice->join(value));
    value.target = {resource, {}, {}, 0, *width, *width};
    auto rootType = function.getArgAttrOfType<TypeAttr>(
        index, sim::metadata::DescriptorRootType::getNameStr());
    if (rootType) {
      auto root = sim::getElementStorageSpan(rootType.getValue());
      auto low = function.getArgAttrOfType<IntegerAttr>(
          index, sim::metadata::DescriptorLow::getNameStr());
      if (!root || !low || low.getValue().isNegative() ||
          low.getValue().getActiveBits() > 64 || low.getUInt() > *root ||
          *width > *root - low.getUInt())
        return propagateIfChanged(lattice,
                                  lattice->join(ReferenceValue::unknown()));
      value.target.low = low.getUInt();
      value.target.rootWidth = *root;
    }
    auto capture = function.getArgAttrOfType<sim::CaptureKindAttr>(
        index, sim::metadata::CaptureKind::getNameStr());
    auto descriptor = function.getArgAttrOfType<IntegerAttr>(
        index, sim::metadata::DescriptorId::getNameStr());
    bool observer = function.getEntryKind() == sim::EntryKind::Observer &&
                    index != 0 && capture &&
                    capture.getValue() == sim::CaptureKind::Value;
    if (capture && (capture.getValue() == sim::CaptureKind::Formal || observer))
      value.target.formal = index;
    else if (descriptor) {
      if (descriptor.getValue().isNegative() ||
          descriptor.getValue().getActiveBits() > 64)
        return propagateIfChanged(lattice,
                                  lattice->join(ReferenceValue::unknown()));
      value.target.descriptor = descriptor.getUInt();
      if (isa<sim::DriverType>(argument.getType())) {
        auto net = driverNets.find(*value.target.descriptor);
        if (net == driverNets.end())
          return propagateIfChanged(lattice,
                                    lattice->join(ReferenceValue::unknown()));
        value.target.descriptor = net->second;
      }
    } else if (erased) {
      return propagateIfChanged(lattice,
                                lattice->join(ReferenceValue::unknown()));
    }
    value.proof = {false, true, value.target.low, value.target.width, 0,
                   false, {}};
    value.proof.inBounds = value.proof.inBoundsIfKnown = true;
    propagateIfChanged(lattice, lattice->join(value));
  }
  const DenseMap<uint64_t, uint64_t> &driverNets;
  ScopedIntegerRangeAnalysis *scopedRanges;
  /// Whether the solver also derives logic bit facts for selectors.
  bool logicBits;
};

static sim::SimDesignOp getDriverDesign(sim::SimFuncOp function) {
  // Only inspect the owned function. Storage-only convenience queries should
  // not walk all design declarations for each function.
  WalkResult result = function.walk([](Operation *op) {
    for (Value value : op->getResults())
      if (isa<sim::DriverType>(value.getType()))
        return WalkResult::interrupt();
    for (Region &region : op->getRegions())
      for (Block &block : region)
        for (BlockArgument argument : block.getArguments())
          if (isa<sim::DriverType>(argument.getType()))
            return WalkResult::interrupt();
    return WalkResult::advance();
  });
  return result.wasInterrupted() ? function->getParentOfType<sim::SimDesignOp>()
                                 : sim::SimDesignOp();
}

/// Exact input revision of one function analysis: a 128-bit digest of what
/// MLIR's OperationFingerPrint covers (operation, parent, block and value
/// identities, attributes, properties, locations, operands, successors and
/// result types), plus operation names, because a new operation can reuse an
/// erased one's address, and block argument types, because in-place retyping
/// keeps the argument identity. The solver reads nothing else except the
/// design's driver-to-net normalization.
struct HandleRevision {
  llvm::XXH128_hash_t body;
  uint64_t drivers;
  bool operator==(const HandleRevision &other) const {
    return body == other.body && drivers == other.drivers;
  }
};

/// Many independent passes and analyses each construct a
/// HandleDataflowAnalysis and solve the same unchanged functions, small
/// callees once per call site. Every function reuses its solved result while
/// its revision is unchanged; any IR edit changes the key. Checking a revision
/// walks the body once, far cheaper than solving it. Only the latest revision
/// of each function is kept. Revisions identify IR by addresses, so the cache
/// lives in the function's context (see SimulationContextCache.h).
class HandleResultCache {
public:
  std::shared_ptr<const HandleDataflowResult>
  lookup(Operation *function, const HandleRevision &revision) {
    std::lock_guard<std::mutex> lock(mutex);
    auto found = entries.find(function);
    return found != entries.end() && found->second.revision == revision
               ? found->second.result
               : nullptr;
  }
  void insert(Operation *function, const HandleRevision &revision,
              std::shared_ptr<const HandleDataflowResult> result) {
    std::lock_guard<std::mutex> lock(mutex);
    Entry entry{revision, std::move(result)};
    auto [found, inserted] = entries.try_emplace(function, entry);
    if (!inserted)
      found->second = std::move(entry);
  }

private:
  struct Entry {
    HandleRevision revision;
    std::shared_ptr<const HandleDataflowResult> result;
  };
  std::mutex mutex;
  DenseMap<Operation *, Entry> entries;
};
std::shared_ptr<HandleResultCache> getHandleResultCache(MLIRContext *context) {
  return sim::getContextCache<HandleResultCache>(context);
}
} // namespace

HandleDataflowAnalysis::HandleDataflowAnalysis(sim::SimDesignOp design)
    // The immutable normalization snapshot, before parallel consumers run.
    : drivers(getIsolatedWireDriverTopology(design)) {}
HandleDataflowAnalysis::HandleDataflowAnalysis(sim::SimFuncOp function)
    : HandleDataflowAnalysis(getDriverDesign(function)) {}
SmallVector<HandleDataflowAnalysis::DriveAlias>
HandleDataflowAnalysis::getExclusiveDriveAliases(uint64_t net, uint64_t low,
                                                 uint64_t width) const {
  SmallVector<DriveAlias> aliases;
  auto runs = drivers->connectedExclusiveAliases.find(net);
  if (runs == drivers->connectedExclusiveAliases.end() || !width ||
      low > UINT64_MAX - width || !hasExclusiveDriverSlice(net, low, width))
    return aliases;
  for (const auto &run : runs->second) {
    uint64_t first = std::max(low, run.low);
    uint64_t end = std::min(low + width, run.low + run.width);
    if (first >= end)
      continue;
    // Driven bit `first - low` lands on the run's bit `first - run.low`.
    uint64_t skipped = first - run.low;
    uint64_t taken = end - first;
    DriveAlias alias;
    alias.net = run.member;
    alias.width = taken;
    alias.rootWidth = run.memberWidth;
    alias.drivenLow = first - low;
    alias.reversed = run.reversed;
    alias.low = run.reversed ? run.memberLow + run.width - skipped - taken
                             : run.memberLow + skipped;
    aliases.push_back(alias);
  }
  return aliases;
}
namespace {
HandleDataflowResult
solveHandles(sim::SimFuncOp function,
             const DenseMap<uint64_t, uint64_t> &driverNets,
             bool dynamicSelectors) {
  HandleDataflowResult result;
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<dataflow::DeadCodeAnalysis>();
  solver.load<dataflow::SparseConstantPropagation>();
  // Only a dynamic view queries the bounds of an integer selector.
  // Constant offsets need just the handle and control-flow facts.
  if (dynamicSelectors)
    solver.load<dataflow::IntegerRangeAnalysis>();
  auto *scopedRanges =
      dynamicSelectors
          ? solver.load<ScopedIntegerRangeAnalysis>(function.getOperation())
          : nullptr;
  if (dynamicSelectors)
    solver.load<SparseLogicBitAnalysis>();
  solver.load<ReferenceAnalysis>(driverNets, scopedRanges, dynamicSelectors);
  if (failed(solver.initializeAndRun(function)))
    return result;
  auto record = [&](Value value) {
    if (scopedRanges && isa<sim::LogicType>(value.getType()) &&
        scopedRanges->excludesXZ(value))
      result.knownLogicValues.insert(value);
    if (resourceKind(value.getType()) == schedule::ComputeResourceKind::Unknown)
      return;
    auto *state = solver.lookupState<ReferenceLattice>(value);
    if (!state || !state->getValue().initialized)
      return;
    result.facts.try_emplace(value, state->getValue().target);
    result.certificates.try_emplace(value, state->getValue().proof);
    if (state->getValue().isNull)
      result.nullHandles.insert(value);
    if (!state->getValue().candidates.empty())
      result.candidates.try_emplace(value, state->getValue().candidates.begin(),
                                    state->getValue().candidates.end());
  };
  auto *entryExecutable =
      function.getBody().empty()
          ? nullptr
          : solver.lookupState<dataflow::Executable>(
                solver.getProgramPointBefore(&function.getBody().front()));
  bool entryLive = entryExecutable && entryExecutable->isLive();
  function.walk<WalkOrder::PreOrder>([&](Operation *op) {
    for (Value value : op->getResults())
      record(value);
    bool parentDead = op != function.getOperation() &&
                      result.nonExecutableBlocks.contains(op->getBlock());
    for (auto &region : op->getRegions()) {
      bool tracked = entryLive && (&region == &function.getBody() ||
                                   isa<RegionBranchOpInterface>(op));
      for (auto &block : region) {
        if (parentDead) {
          result.nonExecutableBlocks.insert(&block);
        } else if (auto *state = solver.lookupState<dataflow::Executable>(
                       solver.getProgramPointBefore(&block));
                   state ? !state->isLive() : tracked) {
          result.nonExecutableBlocks.insert(&block);
        }
        for (Value value : block.getArguments())
          record(value);
      }
    }
  });
  return result;
}
} // namespace
HandleDataflowResult
HandleDataflowAnalysis::analyze(sim::SimFuncOp function) const {
  if (function.isExternal() || function.getBody().empty())
    return HandleDataflowResult();
  bool hasHandles = false, dynamicSelectors = false, driverHandles = false;
  // The revision's words, gathered in the same walk that inspects the body
  // and hashed once.
  std::vector<uintptr_t> words;
  auto add = [&](const void *pointer) {
    words.push_back(reinterpret_cast<uintptr_t>(pointer));
  };
  auto inspect = [&](Value value) {
    hasHandles |=
        resourceKind(value.getType()) != schedule::ComputeResourceKind::Unknown;
    driverHandles |= isa<sim::DriverType>(value.getType());
  };
  Operation *top = function.getOperation();
  function.walk([&](Operation *op) {
    add(op);
    add(op->getName().getAsOpaquePointer());
    if (op != top)
      add(op->getParentOp());
    add(op->getRawDictionaryAttrs().getAsOpaquePointer());
    words.push_back(static_cast<uintptr_t>(size_t(op->hashProperties())));
    add(op->getLoc().getAsOpaquePointer());
    // The list lengths delimit the variable-length parts below.
    words.push_back(uint64_t(op->getNumResults()) << 32 | op->getNumOperands());
    words.push_back(uint64_t(op->getNumRegions()) << 32 |
                    op->getNumSuccessors());
    dynamicSelectors |=
        isa<sim::SimRefArrayElementOp, sim::SimRefDynExtractOp,
            schedule::NativeWordViewOp, sim::SimDriverArrayElementOp,
            sim::SimDriverDynExtractOp>(op);
    for (auto value : op->getResults()) {
      inspect(value);
      add(value.getType().getAsOpaquePointer());
    }
    for (auto &region : op->getRegions())
      for (auto &block : region) {
        add(&block);
        words.push_back(block.getNumArguments());
        for (auto value : block.getArguments()) {
          inspect(value);
          add(value.getAsOpaquePointer());
          add(value.getType().getAsOpaquePointer());
        }
      }
    for (Value operand : op->getOperands())
      add(operand.getAsOpaquePointer());
    for (Block *successor : op->getSuccessors())
      add(successor);
  });
  if (!hasHandles)
    return HandleDataflowResult();
  // A function without driver handles never reads the driver map. Key it as
  // the function constructor does, so every design index shares its result.
  static const uint64_t noDriverDigest =
      HandleDataflowAnalysis(sim::SimDesignOp()).drivers->driverDigest;
  HandleRevision revision{
      llvm::xxh3_128bits(reinterpret_cast<const uint8_t *>(words.data()),
                         words.size() * sizeof(uintptr_t)),
      driverHandles ? drivers->driverDigest : noDriverDigest};
  std::shared_ptr<HandleResultCache> cache =
      getHandleResultCache(function->getContext());
  if (auto cached = cache->lookup(function, revision))
    return *cached;
  auto solved = std::make_shared<const HandleDataflowResult>(
      solveHandles(function, drivers->driverNets, dynamicSelectors));
  cache->insert(function, revision, solved);
  return *solved;
}
void HandleDataflowAnalysis::prepare(sim::SimDesignOp design) const {
  if (design.getBody().empty())
    return;
  SmallVector<sim::SimFuncOp> functions(
      design.getBody().front().getOps<sim::SimFuncOp>());
  if (!walksConcurrently(design, functions.size()))
    return;
  // Each worker solves only its own function; see analyze.
  mlir::parallelFor(design.getContext(), 0, functions.size(),
                    [&](size_t index) { (void)analyze(functions[index]); });
}
HandleFacts HandleDataflowAnalysis::derive(sim::SimFuncOp function) const {
  return analyze(function).facts;
}
HandleFacts deriveHandleFacts(sim::SimFuncOp function) {
  return HandleDataflowAnalysis(function).derive(function);
}
} // namespace talos::analysis
