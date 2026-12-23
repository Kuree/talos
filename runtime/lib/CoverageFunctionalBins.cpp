//===- CoverageFunctionalBins.cpp - Functional coverage bins --------------===//
//
// FunctionalTypeResolver's bins: state and transition bins, their value sets
// and expansions, default arrays and automatic bins.
//
//===----------------------------------------------------------------------===//

#include "CoverageFunctionalTypeResolver.h"

using namespace talos::runtime::coverage;

std::vector<FunctionalTypeResolver::PendingAtom>
FunctionalTypeResolver::unpackPendingAtoms(const PendingSet &pending) {
  std::vector<PendingAtom> result;
  result.reserve(pending.atoms.size());
  for (const auto &atom : pending.atoms) {
    PendingAtom unpacked;
    unpacked.atom = atom;
    unpacked.atom.firstLimb = 0;
    unpacked.limbs.insert(
        unpacked.limbs.end(), pending.limbs.begin() + atom.firstLimb,
        pending.limbs.begin() + atom.firstLimb + atom.limbCount);
    result.push_back(std::move(unpacked));
  }
  return result;
}

static talos_rt_status
reportLengthZeroTransition(const talos::coverage::FunctionalBin &bin) {
  std::fprintf(stderr,
               "error: transition bin '%s' has a transition of length 0\n",
               bin.name.c_str());
  return TALOS_RT_INVALID_DESIGN;
}

/// The number of transitions that one bin array may expand to. A repeated item
/// with several values multiplies them with each repetition, so a short
/// declaration can ask for more bins than memory holds. This is four times the
/// 65,536 bins of ([0:15] [*4]), and as in DecisionIndex the bound of a
/// symbolic expansion.
static constexpr uint64_t maxTransitionArrayBins = uint64_t{1} << 18;

static talos_rt_status
reportTransitionArrayLimit(const talos::coverage::FunctionalBin &bin) {
  std::fprintf(stderr,
               "error: transition bin array '%s' expands to more than %llu "
               "bins\n",
               bin.name.c_str(),
               static_cast<unsigned long long>(maxTransitionArrayBins));
  return TALOS_RT_OUT_OF_RESOURCES;
}

/// The repetition of a transition is a constant expression that can depend on
/// the arguments of the covergroup, so its value is only known here.
static talos_rt_status
reportTransitionRepetition(const talos::coverage::FunctionalBin &bin) {
  std::fprintf(
      stderr,
      "error: transition bin '%s' has a repetition range that is not a "
      "range of positive numbers\n",
      bin.name.c_str());
  return TALOS_RT_INVALID_DESIGN;
}

/// The number of values that an array of bins with one bin for each value may
/// list, and the largest size of an array. Each bin takes about 3 KB.
static constexpr uint64_t maxValueArrayBins = uint64_t{1} << 20;

static talos_rt_status
reportValueArrayLimit(const talos::coverage::FunctionalBin &bin) {
  std::fprintf(stderr, "error: bin array '%s' expands to more than %llu bins\n",
               bin.name.c_str(),
               static_cast<unsigned long long>(maxValueArrayBins));
  return TALOS_RT_OUT_OF_RESOURCES;
}

static talos_rt_status
reportValueArraySize(const talos::coverage::FunctionalBin &bin) {
  std::fprintf(stderr,
               "error: the size of bin array '%s' is not a positive number\n",
               bin.name.c_str());
  return TALOS_RT_INVALID_DESIGN;
}

bool FunctionalTypeResolver::decodeTransitionBound(uint64_t expressionID,
                                                   uint64_t &bound) const {
  using namespace talos::coverage;
  const FunctionalExpression *boundExpression = expressionSchema(expressionID);
  const auto *boundValue = expressionValue(expressionID);
  FunctionalInteger integer;
  bool unknown = false;
  if (!boundExpression || !boundValue ||
      !decodeFunctionalInteger(*boundValue, boundExpression->signedness,
                               integer, unknown) ||
      unknown || integer.negative || integer.magnitude.size() > 1)
    return false;
  bound = integer.magnitude.empty() ? 0 : integer.magnitude.front();
  return true;
}

bool FunctionalTypeResolver::resolveTransitionBounds(
    const talos::coverage::TransitionStep &step, uint64_t &lowerBound,
    uint64_t &upperBound, bool &positive) const {
  using namespace talos::coverage;
  positive = true;
  const bool once = step.repetition == TransitionRepetitionKind::Once;
  if (once) {
    lowerBound = upperBound = 1;
    return !step.flags && !step.lowerExpression && !step.upperExpression &&
           step.lowerBound == 1 && step.upperBound == 1;
  }
  if (!step.flags) {
    if (step.lowerExpression || step.upperExpression)
      return false;
    lowerBound = step.lowerBound;
    upperBound = step.upperBound;
  } else if (step.flags == TransitionStepNeedsResolution) {
    if (!step.lowerExpression || !expressionSchema(step.lowerExpression) ||
        !expressionValue(step.lowerExpression) ||
        (step.upperExpression && (!expressionSchema(step.upperExpression) ||
                                  !expressionValue(step.upperExpression))))
      return false;
    positive = decodeTransitionBound(step.lowerExpression, lowerBound);
    upperBound = lowerBound;
    if (step.upperExpression)
      positive &= decodeTransitionBound(step.upperExpression, upperBound);
  } else
    return false;
  positive &= lowerBound && upperBound >= lowerBound;
  return !positive ||
         step.repetition != TransitionRepetitionKind::Consecutive ||
         upperBound != TransitionUnbounded;
}

talos_rt_status FunctionalTypeResolver::resolveTransitionAtom(
    const talos::coverage::FunctionalValueAtom &atom,
    const talos::coverage::FunctionalValueSet &set, bool wildcard,
    std::vector<PendingAtom> &result) const {
  using namespace talos::coverage;
  if (atom.kind != FunctionalValueAtomKind::IntegralValue &&
      atom.kind != FunctionalValueAtomKind::IntegralRange)
    return TALOS_RT_INVALID_DESIGN;
  const bool singleton = atom.kind == FunctionalValueAtomKind::IntegralValue;
  const bool lowerUnbounded = atom.flags & FunctionalValueAtomLowerUnbounded;
  const bool upperUnbounded = atom.flags & FunctionalValueAtomUpperUnbounded;
  if (singleton && (lowerUnbounded || upperUnbounded))
    return TALOS_RT_INVALID_DESIGN;
  const auto *low =
      lowerUnbounded ? nullptr : expressionValue(atom.lowerExpression);
  const auto *high = upperUnbounded ? nullptr
                     : singleton    ? low
                                    : expressionValue(atom.upperExpression);
  const FunctionalExpression *lowExpression =
      lowerUnbounded ? nullptr : expressionSchema(atom.lowerExpression);
  const FunctionalExpression *highExpression =
      upperUnbounded ? nullptr
                     : expressionSchema(singleton ? atom.lowerExpression
                                                  : atom.upperExpression);
  if ((!lowerUnbounded && (!low || !lowExpression)) ||
      (!upperUnbounded && (!high || !highExpression)))
    return TALOS_RT_INVALID_DESIGN;

  const bool targetSigned = set.signedness == CoverageSignedness::Signed;
  const FunctionalInteger targetMinimum =
      targetSigned ? functionalPowerOfTwo(set.bitWidth - 1, true)
                   : FunctionalInteger{};
  const FunctionalInteger targetMaximum =
      functionalMaximum(set.bitWidth, targetSigned);

  const uint32_t limbCount = functionalLimbCount(set.bitWidth);
  auto appendKnown = [&](const FunctionalInteger &lowValue,
                         const FunctionalInteger &highValue) {
    PendingAtom pending;
    pending.atom.kind = atom.kind;
    pending.atom.flags = atom.flags & (FunctionalValueAtomLowerInclusive |
                                       FunctionalValueAtomUpperInclusive);
    pending.atom.limbCount = limbCount;
    std::vector<uint64_t> lowLimbs =
        encodeFunctionalInteger(lowValue, set.bitWidth);
    std::vector<uint64_t> highLimbs =
        encodeFunctionalInteger(highValue, set.bitWidth);
    for (uint32_t limb = 0; limb != limbCount; ++limb)
      pending.limbs.push_back(
          {0, 0, limb, lowLimbs[limb], 0, highLimbs[limb], 0, 0});
    result.push_back(std::move(pending));
  };
  auto clipRange = [&](FunctionalInteger &lowValue,
                       FunctionalInteger &highValue,
                       const char *warningPrefix) {
    if (compareFunctionalInteger(lowValue, highValue) > 0) {
      std::fprintf(stderr,
                   "warning: %stransition bin range has reversed bounds "
                   "and is ignored\n",
                   warningPrefix);
      return false;
    }
    FunctionalInteger clippedLow =
        compareFunctionalInteger(lowValue, targetMinimum) < 0 ? targetMinimum
                                                              : lowValue;
    FunctionalInteger clippedHigh =
        compareFunctionalInteger(highValue, targetMaximum) > 0 ? targetMaximum
                                                               : highValue;
    if (compareFunctionalInteger(clippedLow, clippedHigh) > 0) {
      std::fprintf(stderr,
                   "warning: %stransition bin range is outside the "
                   "effective coverpoint type and is ignored\n",
                   warningPrefix);
      return false;
    }
    if (compareFunctionalInteger(clippedLow, lowValue) != 0 ||
        compareFunctionalInteger(clippedHigh, highValue) != 0)
      std::fprintf(stderr,
                   "warning: %stransition bin range is clipped to the "
                   "effective coverpoint type\n",
                   warningPrefix);
    lowValue = std::move(clippedLow);
    highValue = std::move(clippedHigh);
    return true;
  };

  if (wildcard) {
    FunctionalWildcardCube lowCube, highCube;
    if ((!lowerUnbounded && !decodeFunctionalWildcardCube(
                                *low, lowExpression->signedness, lowCube)) ||
        (!upperUnbounded && !decodeFunctionalWildcardCube(
                                *high, highExpression->signedness, highCube)))
      return TALOS_RT_INVALID_DESIGN;
    if (singleton) {
      std::vector<FunctionalWildcardCube> alternatives =
          castFunctionalWildcardCube(lowCube, set.bitWidth, set.signedness);
      if (alternatives.empty()) {
        std::fputs("warning: wildcard transition bin singleton is outside "
                   "the effective coverpoint type and is ignored\n",
                   stderr);
        return TALOS_RT_OK;
      }
      if (alternatives.size() > ParseLimits{}.maxRecords - result.size())
        return TALOS_RT_OUT_OF_RESOURCES;
      for (const FunctionalWildcardCube &cube : alternatives) {
        PendingAtom pending;
        pending.atom.kind = atom.kind;
        pending.atom.flags = atom.flags;
        pending.atom.limbCount = limbCount;
        for (uint32_t limb = 0; limb != limbCount; ++limb) {
          uint64_t mask = cube.wildcard[limb];
          uint64_t aval = cube.aval[limb] & ~mask;
          pending.limbs.push_back({0, 0, limb, aval, mask, aval, mask, mask});
        }
        result.push_back(std::move(pending));
      }
      return TALOS_RT_OK;
    }
    FunctionalInteger lowValue =
        lowerUnbounded ? targetMinimum : wildcardCubeExtreme(lowCube, false);
    FunctionalInteger highValue =
        upperUnbounded ? targetMaximum : wildcardCubeExtreme(highCube, true);
    if (clipRange(lowValue, highValue, "wildcard "))
      appendKnown(lowValue, highValue);
    return TALOS_RT_OK;
  }

  FunctionalInteger lowValue = targetMinimum;
  FunctionalInteger highValue = targetMaximum;
  bool lowUnknown = false, highUnknown = false;
  if ((!lowerUnbounded &&
       !decodeFunctionalInteger(*low, lowExpression->signedness, lowValue,
                                lowUnknown)) ||
      (!upperUnbounded &&
       !decodeFunctionalInteger(*high, highExpression->signedness, highValue,
                                highUnknown)))
    return TALOS_RT_INVALID_DESIGN;
  if (lowUnknown || highUnknown) {
    std::fputs(singleton
                   ? "warning: transition bin singleton contains X or Z "
                     "and is ignored\n"
                   : "warning: transition bin range contains X or Z and is "
                     "ignored\n",
               stderr);
    return TALOS_RT_OK;
  }
  if (singleton) {
    if (!functionalIntegerRepresentable(lowValue, set.bitWidth,
                                        set.signedness)) {
      std::fputs("warning: transition bin singleton is outside the "
                 "effective coverpoint type and is ignored\n",
                 stderr);
      return TALOS_RT_OK;
    }
    highValue = lowValue;
  } else if (!clipRange(lowValue, highValue, "")) {
    return TALOS_RT_OK;
  }
  appendKnown(lowValue, highValue);
  return TALOS_RT_OK;
}

talos_rt_status FunctionalTypeResolver::resolveBins() {
  using namespace talos::coverage;
  for (const FunctionalBin *bin : templateBins)
    if (talos_rt_status status = resolveBin(bin); status != TALOS_RT_OK)
      return status;
  return TALOS_RT_OK;
}

talos_rt_status
FunctionalTypeResolver::resolveBin(const talos::coverage::FunctionalBin *bin) {
  using namespace talos::coverage;
  auto item = resolvedItems.find(bin->item);
  if (item == resolvedItems.end())
    return TALOS_RT_INVALID_DESIGN;
  const auto *sample = lookup(coverpointSamples, bin->item);
  const bool shortRealPoint =
      sample && sample->resultKind == FunctionalExpressionResultKind::ShortReal;
  if (bin->kind == FunctionalBinKind::Cross) {
    uint64_t binID = resolvedFunctionalID("functional.resolved.bin", typeID,
                                          bin->id, 0, binIDs);
    if (!binID)
      return TALOS_RT_INVALID_DESIGN;
    binIDs.insert(binID);
    resolvedCrossBinRows.push_back({typeID,
                                    {},
                                    binID,
                                    bin->id,
                                    item->second,
                                    bin->name,
                                    bin->kind,
                                    bin->flags,
                                    bin->ordinal,
                                    0,
                                    effectiveAtLeast(item->second),
                                    bin->hierarchy});
    return TALOS_RT_OK;
  }
  if (bin->kind == FunctionalBinKind::Transition)
    return resolveTransitionBin(bin, item);
  if (bin->kind != FunctionalBinKind::State)
    return TALOS_RT_INVALID_DESIGN;
  const auto *plan = lookup(binPlans, bin->id);
  const bool isDefault = (bin->flags & FunctionalBinDefault) != 0;
  if (!plan || (isDefault ? plan->valueSet != 0 : plan->valueSet == 0) ||
      (isDefault && plan->arrayMode == FunctionalBinArrayMode::Fixed) ||
      (plan->arrayMode == FunctionalBinArrayMode::Scalar &&
       (plan->arrayCardinality || plan->cardinalityExpression ||
        plan->distribution != FunctionalBinDistributionKind::None)) ||
      (plan->arrayMode == FunctionalBinArrayMode::Unsized &&
       (plan->arrayCardinality || plan->cardinalityExpression ||
        plan->distribution != FunctionalBinDistributionKind::PerValue)) ||
      (plan->arrayMode == FunctionalBinArrayMode::Fixed &&
       ((bool(plan->arrayCardinality) == bool(plan->cardinalityExpression)) ||
        plan->distribution != FunctionalBinDistributionKind::Uniform)))
    return TALOS_RT_INVALID_DESIGN;
  uint64_t binID = resolvedFunctionalID("functional.resolved.bin", typeID,
                                        bin->id, 0, binIDs);
  if (!binID)
    return TALOS_RT_INVALID_DESIGN;
  binIDs.insert(binID);
  uint64_t resolvedSetID = 0;
  std::optional<PendingSet> resolvedTemplateSet;
  static const std::vector<const FunctionalExpression *> noWithExpressions;
  auto withOwner = binWithExpressions.find(bin->id);
  const auto &withExpressions = withOwner == binWithExpressions.end()
                                    ? noWithExpressions
                                    : withOwner->second;
  if (withExpressions.size() > MaxFunctionalWithCandidates)
    return TALOS_RT_OUT_OF_RESOURCES;
  std::vector<bool> withPredicateResults;
  withPredicateResults.reserve(withExpressions.size());
  for (uint32_t ordinal = 0; ordinal != withExpressions.size(); ++ordinal) {
    const FunctionalExpression &withExpression = *withExpressions[ordinal];
    const talos_rt_functional_value_v1 *predicate =
        expressionValue(withExpression.id);
    if (withExpression.ownerOrdinal != ordinal ||
        withExpression.ownerSubordinal != 0 ||
        withExpression.resultKind != FunctionalExpressionResultKind::Boolean ||
        withExpression.evaluationPhase !=
            FunctionalExpressionEvaluationPhase::Constructor ||
        !predicate ||
        (predicate->kind != TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL &&
         predicate->kind != TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE) ||
        predicate->bit_width != 1 || predicate->value_size != 1 ||
        !predicate->value || predicate->owner || predicate->payload ||
        predicate->argument_ref_kind ||
        (predicate->kind == TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE) !=
            (predicate->unknown != nullptr))
      return TALOS_RT_INVALID_DESIGN;
    withPredicateResults.push_back(functionalBooleanTrue(*predicate));
  }
  if (!isDefault) {
    const auto *set = lookup(valueSets, plan->valueSet);
    if (!set || (set->flags & ~FunctionalValueSetNeedsResolution))
      return TALOS_RT_INVALID_DESIGN;
    resolvedSetID = resolvedFunctionalID("functional.resolved.value-set",
                                         typeID, set->id, 0, valueSetIDs);
    if (!resolvedSetID)
      return TALOS_RT_INVALID_DESIGN;
    valueSetIDs.insert(resolvedSetID);
    PendingSet pending;
    pending.set = {typeID,
                   {},
                   resolvedSetID,
                   set->id,
                   item->second,
                   0,
                   set->atomCount,
                   set->bitWidth,
                   set->kind,
                   0,
                   set->signedness,
                   binID,
                   0,
                   0,
                   0,
                   ResolvedFunctionalValueSetRole::StateBin};
    if (set->setExpression) {
      const FunctionalExpression *setExpression =
          expressionSchema(set->setExpression);
      const talos_rt_functional_value_v1 *construction =
          expressionValue(set->setExpression);
      if (!setExpression || !construction ||
          setExpression->resultKind != FunctionalExpressionResultKind::Set ||
          construction->kind != TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER)
        return TALOS_RT_INVALID_DESIGN;
      const bool sourceReal =
          setExpression->signedness == CoverageSignedness::NotApplicable;
      const bool sourceFourState =
          setExpression->flags & FunctionalExpressionSetElementFourState;
      const uint32_t sourceKind = sourceReal        ? TALOS_RT_ELEMENT_REAL
                                  : sourceFourState ? TALOS_RT_ELEMENT_LOGIC
                                                    : TALOS_RT_ELEMENT_BITS;
      CoverageSetSnapshot snapshot;
      talos_rt_status snapshotStatus = talos_rt_coverage_set_snapshot(
          context, construction->owner, setExpression->bitWidth, sourceKind,
          sourceFourState, ParseLimits{}.maxRecords, snapshot);
      if (snapshotStatus != TALOS_RT_OK)
        return snapshotStatus;

      const bool wildcard = (bin->flags & FunctionalBinWildcard) != 0;
      const uint32_t targetLimbCount = functionalLimbCount(set->bitWidth);
      const ParseLimits limits;
      auto canAppend = [&](size_t current, uint64_t additional,
                           uint32_t recordSize) {
        const uint64_t maximum = std::min<uint64_t>(
            limits.maxRecords, limits.maxSectionBytes / recordSize);
        return current <= maximum && additional <= maximum - current;
      };
      auto elementDescriptor = [&](uint64_t ordinal) {
        talos_rt_functional_value_v1 value{};
        value.id = setExpression->id;
        value.bit_width = setExpression->bitWidth;
        value.value_size = snapshot.valueSize;
        value.value = snapshot.value.data() + ordinal * snapshot.valueSize;
        if (sourceFourState)
          value.unknown =
              snapshot.unknown.data() + ordinal * snapshot.valueSize;
        value.kind = sourceReal ? (setExpression->bitWidth == 32
                                       ? TALOS_RT_FUNCTIONAL_VALUE_SHORTREAL
                                       : TALOS_RT_FUNCTIONAL_VALUE_REAL)
                     : sourceFourState ? TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE
                                       : TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL;
        return value;
      };
      auto decodeReal = [&](const talos_rt_functional_value_v1 &value,
                            double &result) {
        auto real = functionalRealValue(value);
        if (!real)
          return false;
        result = *real;
        return true;
      };
      auto appendInteger = [&](const FunctionalInteger &integer) {
        if (!functionalIntegerRepresentable(integer, set->bitWidth,
                                            set->signedness)) {
          std::fputs("warning: functional bin set element is outside the "
                     "effective coverpoint type and is ignored\n",
                     stderr);
          return TALOS_RT_OK;
        }
        if (!canAppend(pending.atoms.size(), 1,
                       ResolvedFunctionalValueAtomRecord::Size) ||
            !canAppend(pending.limbs.size(), targetLimbCount,
                       ResolvedFunctionalValueLimbRecord::Size))
          return TALOS_RT_OUT_OF_RESOURCES;
        const uint32_t atomOrdinal = pending.atoms.size();
        const uint32_t firstLimb = pending.limbs.size();
        std::vector<uint64_t> limbs =
            encodeFunctionalInteger(integer, set->bitWidth);
        for (uint32_t limb = 0; limb != targetLimbCount; ++limb)
          pending.limbs.push_back({resolvedSetID, atomOrdinal, limb,
                                   limbs[limb], 0, limbs[limb], 0, 0});
        pending.atoms.push_back({resolvedSetID, 0, 0, firstLimb,
                                 targetLimbCount, atomOrdinal,
                                 FunctionalValueAtomKind::IntegralValue,
                                 FunctionalValueAtomLowerInclusive |
                                     FunctionalValueAtomUpperInclusive});
        return TALOS_RT_OK;
      };
      auto appendReal = [&](double value) {
        if (!std::isfinite(value)) {
          std::fputs("warning: functional bin set element is not a finite "
                     "real value and is ignored\n",
                     stderr);
          return TALOS_RT_OK;
        }
        if (shortRealPoint &&
            (std::abs(value) > std::numeric_limits<float>::max() ||
             static_cast<double>(static_cast<float>(value)) != value)) {
          std::fputs("warning: functional bin set real element changes value "
                     "when converted to the effective coverpoint type and "
                     "is ignored\n",
                     stderr);
          return TALOS_RT_OK;
        }
        if (!canAppend(pending.atoms.size(), 1,
                       ResolvedFunctionalValueAtomRecord::Size))
          return TALOS_RT_OUT_OF_RESOURCES;
        uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        const uint32_t atomOrdinal = pending.atoms.size();
        pending.atoms.push_back({resolvedSetID, bits, bits, 0, 0, atomOrdinal,
                                 FunctionalValueAtomKind::RealInterval,
                                 FunctionalValueAtomLowerInclusive |
                                     FunctionalValueAtomUpperInclusive});
        return TALOS_RT_OK;
      };

      for (uint64_t ordinal = 0; ordinal != snapshot.count; ++ordinal) {
        talos_rt_functional_value_v1 element = elementDescriptor(ordinal);
        if (set->kind == FunctionalValueSetKind::Real) {
          if (sourceReal) {
            double value = 0.0;
            if (!decodeReal(element, value))
              return TALOS_RT_INVALID_DESIGN;
            if (talos_rt_status status = appendReal(value);
                status != TALOS_RT_OK)
              return status;
            continue;
          }
          FunctionalInteger integer;
          bool unknown = false;
          if (!decodeFunctionalInteger(element, setExpression->signedness,
                                       integer, unknown))
            return TALOS_RT_INVALID_DESIGN;
          if (unknown) {
            std::fputs("warning: functional bin set element contains X or "
                       "Z and is ignored\n",
                       stderr);
            continue;
          }
          long double magnitude =
              floatingFunctionalMagnitude(integer.magnitude);
          double value =
              static_cast<double>(integer.negative ? -magnitude : magnitude);
          FunctionalInteger roundTrip;
          if (!functionalIntegerFromReal(value, roundTrip) ||
              roundTrip.negative != integer.negative ||
              roundTrip.magnitude != integer.magnitude) {
            std::fputs("warning: functional bin set integral element "
                       "changes value when converted to the effective "
                       "coverpoint type and is ignored\n",
                       stderr);
            continue;
          }
          if (talos_rt_status status = appendReal(value); status != TALOS_RT_OK)
            return status;
          continue;
        }
        if (set->kind != FunctionalValueSetKind::Integral)
          return TALOS_RT_INVALID_DESIGN;
        if (sourceReal) {
          double value = 0.0;
          if (!decodeReal(element, value))
            return TALOS_RT_INVALID_DESIGN;
          FunctionalInteger integer;
          if (!functionalIntegerFromReal(value, integer)) {
            std::fputs("warning: functional bin set real element changes "
                       "value when converted to the effective coverpoint "
                       "type and is ignored\n",
                       stderr);
            continue;
          }
          if (talos_rt_status status = appendInteger(integer);
              status != TALOS_RT_OK)
            return status;
          continue;
        }
        if (!wildcard) {
          FunctionalInteger integer;
          bool unknown = false;
          if (!decodeFunctionalInteger(element, setExpression->signedness,
                                       integer, unknown))
            return TALOS_RT_INVALID_DESIGN;
          if (unknown) {
            std::fputs("warning: functional bin set element contains X or "
                       "Z and is ignored\n",
                       stderr);
            continue;
          }
          if (talos_rt_status status = appendInteger(integer);
              status != TALOS_RT_OK)
            return status;
          continue;
        }
        FunctionalWildcardCube sourceCube;
        if (!decodeFunctionalWildcardCube(element, setExpression->signedness,
                                          sourceCube))
          return TALOS_RT_INVALID_DESIGN;
        // Casting widens each candidate to the effective point width. Check
        // that even one physical result fits the database limits
        // before the helper allocates its target-width planes; the exact
        // candidate count is checked below after conversion.
        if (!canAppend(0, targetLimbCount,
                       ResolvedFunctionalValueLimbRecord::Size))
          return TALOS_RT_OUT_OF_RESOURCES;
        std::vector<FunctionalWildcardCube> alternatives =
            castFunctionalWildcardCube(sourceCube, set->bitWidth,
                                       set->signedness);
        if (alternatives.empty()) {
          std::fputs("warning: wildcard functional bin set element is "
                     "outside the effective coverpoint type and is ignored\n",
                     stderr);
          continue;
        }
        if (!canAppend(pending.atoms.size(), alternatives.size(),
                       ResolvedFunctionalValueAtomRecord::Size) ||
            (targetLimbCount &&
             alternatives.size() > UINT64_MAX / uint64_t{targetLimbCount}) ||
            !canAppend(pending.limbs.size(),
                       alternatives.size() * uint64_t{targetLimbCount},
                       ResolvedFunctionalValueLimbRecord::Size))
          return TALOS_RT_OUT_OF_RESOURCES;
        for (const FunctionalWildcardCube &cube : alternatives) {
          const uint32_t atomOrdinal = pending.atoms.size();
          const uint32_t firstLimb = pending.limbs.size();
          for (uint32_t limb = 0; limb != targetLimbCount; ++limb) {
            const uint64_t mask = cube.wildcard[limb];
            const uint64_t aval = cube.aval[limb] & ~mask;
            pending.limbs.push_back({resolvedSetID, atomOrdinal, limb, aval,
                                     mask, aval, mask, mask});
          }
          pending.atoms.push_back({resolvedSetID, 0, 0, firstLimb,
                                   targetLimbCount, atomOrdinal,
                                   FunctionalValueAtomKind::IntegralValue,
                                   FunctionalValueAtomLowerInclusive |
                                       FunctionalValueAtomUpperInclusive});
        }
      }
    } else {
      for (uint32_t atomIndex = 0; atomIndex != set->atomCount; ++atomIndex) {
        const auto &atom =
            schema.functionalValueAtoms[set->firstAtom + atomIndex];
        uint32_t firstLimb = pending.limbs.size();
        if (set->flags & FunctionalValueSetNeedsResolution) {
          const bool lowerUnbounded =
              atom.flags & FunctionalValueAtomLowerUnbounded;
          const bool upperUnbounded =
              atom.flags & FunctionalValueAtomUpperUnbounded;
          const auto *low =
              lowerUnbounded ? nullptr : expressionValue(atom.lowerExpression);
          const bool singleton =
              atom.kind == FunctionalValueAtomKind::IntegralValue ||
              (atom.kind == FunctionalValueAtomKind::RealInterval &&
               !atom.upperExpression && !upperUnbounded);
          const auto *high = upperUnbounded ? nullptr
                             : singleton
                                 ? low
                                 : expressionValue(atom.upperExpression);
          if ((!lowerUnbounded && !low) || (!upperUnbounded && !high))
            return TALOS_RT_INVALID_DESIGN;
          if (set->kind == FunctionalValueSetKind::Real) {
            if (atom.kind != FunctionalValueAtomKind::RealInterval)
              return TALOS_RT_INVALID_DESIGN;
            uint64_t lowBits = 0, highBits = 0;
            bool hasUnknown = false;
            auto lower =
                lowerUnbounded
                    ? std::optional<double>(0)
                    : decodeRealBound(*low, atom.lowerExpression, hasUnknown);
            auto upper =
                upperUnbounded ? std::optional<double>(0)
                : singleton
                    ? lower
                    : decodeRealBound(*high, atom.upperExpression, hasUnknown);
            if (!lower || !upper)
              return TALOS_RT_INVALID_DESIGN;
            if (hasUnknown) {
              std::fputs("warning: functional bin real element contains X "
                         "or Z and is ignored\n",
                         stderr);
              continue;
            }
            double lowValue = *lower, highValue = *upper;
            if (shortRealPoint && singleton &&
                (std::abs(lowValue) > std::numeric_limits<float>::max() ||
                 static_cast<double>(static_cast<float>(lowValue)) !=
                     lowValue)) {
              std::fputs("warning: functional bin real element changes value "
                         "when converted to the effective coverpoint type "
                         "and is ignored\n",
                         stderr);
              continue;
            }
            if ((!lowerUnbounded && !std::isfinite(lowValue)) ||
                (!upperUnbounded && !std::isfinite(highValue)) ||
                (!lowerUnbounded && !upperUnbounded && lowValue > highValue))
              return TALOS_RT_INVALID_DESIGN;
            if (shortRealPoint && !singleton) {
              // Intersect a real range with the binary32 domain. Each end
              // moves at most one ULP after rounding; never enumerate values.
              constexpr double limit = std::numeric_limits<float>::max();
              double originalLow = lowValue, originalHigh = highValue;
              if ((!lowerUnbounded && lowValue > limit) ||
                  (!upperUnbounded && highValue < -limit)) {
                std::fputs("warning: functional bin real range is outside "
                           "the effective coverpoint type and is ignored\n",
                           stderr);
                continue;
              }
              if (!lowerUnbounded) {
                float clipped = static_cast<float>(std::max(lowValue, -limit));
                if (static_cast<double>(clipped) < lowValue)
                  clipped = std::nextafter(
                      clipped, std::numeric_limits<float>::infinity());
                lowValue = clipped;
              }
              if (!upperUnbounded) {
                float clipped = static_cast<float>(std::min(highValue, limit));
                if (static_cast<double>(clipped) > highValue)
                  clipped = std::nextafter(
                      clipped, -std::numeric_limits<float>::infinity());
                highValue = clipped;
              }
              if (!lowerUnbounded && !upperUnbounded && lowValue > highValue) {
                std::fputs("warning: functional bin real range has no values "
                           "in the effective coverpoint type and is ignored\n",
                           stderr);
                continue;
              }
              if ((!lowerUnbounded && lowValue != originalLow) ||
                  (!upperUnbounded && highValue != originalHigh))
                std::fputs("warning: functional bin real range is clipped "
                           "to the effective coverpoint type\n",
                           stderr);
            }
            std::memcpy(&lowBits, &lowValue, sizeof(lowBits));
            std::memcpy(&highBits, &highValue, sizeof(highBits));
            uint32_t resolvedOrdinal = pending.atoms.size();
            pending.atoms.push_back(
                {resolvedSetID, lowBits, highBits, firstLimb, 0,
                 resolvedOrdinal, atom.kind,
                 atom.flags & (FunctionalValueAtomLowerInclusive |
                               FunctionalValueAtomUpperInclusive |
                               FunctionalValueAtomLowerUnbounded |
                               FunctionalValueAtomUpperUnbounded |
                               FunctionalValueAtomRealRange)});
            continue;
          }
          if (set->kind != FunctionalValueSetKind::Integral ||
              (!lowerUnbounded && isFunctionalRealValueKind(low->kind)) ||
              (!upperUnbounded && isFunctionalRealValueKind(high->kind)))
            return TALOS_RT_INVALID_DESIGN;
          uint32_t limbCount = (uint64_t{set->bitWidth} + 63) / 64;
          bool wildcard = (bin->flags & FunctionalBinWildcard) != 0;
          const bool targetSigned =
              set->signedness == CoverageSignedness::Signed;
          const FunctionalInteger targetMinimum =
              targetSigned ? functionalPowerOfTwo(set->bitWidth - 1, true)
                           : FunctionalInteger{};
          const FunctionalInteger targetMaximum =
              functionalMaximum(set->bitWidth, targetSigned);
          if (!wildcard) {
            const FunctionalExpression *lowExpression =
                lowerUnbounded ? nullptr
                               : expressionSchema(atom.lowerExpression);
            const FunctionalExpression *highExpression =
                upperUnbounded
                    ? nullptr
                    : expressionSchema(
                          atom.kind == FunctionalValueAtomKind::IntegralValue
                              ? atom.lowerExpression
                              : atom.upperExpression);
            FunctionalInteger originalLow = targetMinimum;
            FunctionalInteger originalHigh = targetMaximum;
            bool lowUnknown = false, highUnknown = false;
            if ((!lowerUnbounded &&
                 (!lowExpression ||
                  !decodeFunctionalInteger(*low, lowExpression->signedness,
                                           originalLow, lowUnknown))) ||
                (!upperUnbounded &&
                 (!highExpression ||
                  !decodeFunctionalInteger(*high, highExpression->signedness,
                                           originalHigh, highUnknown))))
              return TALOS_RT_INVALID_DESIGN;

            if (lowUnknown || highUnknown) {
              std::fputs(atom.kind == FunctionalValueAtomKind::IntegralValue
                             ? "warning: functional bin singleton contains "
                               "X or Z and is ignored\n"
                             : "warning: functional bin range contains X or "
                               "Z and is ignored\n",
                         stderr);
              continue;
            }

            if (atom.kind == FunctionalValueAtomKind::IntegralValue) {
              if (!functionalIntegerRepresentable(originalLow, set->bitWidth,
                                                  set->signedness)) {
                std::fputs("warning: functional bin singleton is outside the "
                           "effective coverpoint type and is ignored\n",
                           stderr);
                continue;
              }
              originalHigh = originalLow;
            } else {
              // IEEE 1800-2017 11.4.13: an integral value range with a left
              // bound greater than its right bound is empty.
              if (compareFunctionalInteger(originalLow, originalHigh) > 0) {
                std::fputs("warning: functional bin range has reversed "
                           "bounds and is ignored\n",
                           stderr);
                continue;
              }
              FunctionalInteger clippedLow =
                  compareFunctionalInteger(originalLow, targetMinimum) < 0
                      ? targetMinimum
                      : originalLow;
              FunctionalInteger clippedHigh =
                  compareFunctionalInteger(originalHigh, targetMaximum) > 0
                      ? targetMaximum
                      : originalHigh;
              if (compareFunctionalInteger(clippedLow, clippedHigh) > 0) {
                std::fputs("warning: functional bin range is outside the "
                           "effective coverpoint type and is ignored\n",
                           stderr);
                continue;
              }
              if (compareFunctionalInteger(clippedLow, originalLow) != 0 ||
                  compareFunctionalInteger(clippedHigh, originalHigh) != 0)
                std::fputs("warning: functional bin range is clipped to the "
                           "effective coverpoint type\n",
                           stderr);
              originalLow = std::move(clippedLow);
              originalHigh = std::move(clippedHigh);
            }

            std::vector<uint64_t> lowLimbs =
                encodeFunctionalInteger(originalLow, set->bitWidth);
            std::vector<uint64_t> highLimbs =
                encodeFunctionalInteger(originalHigh, set->bitWidth);
            uint32_t resolvedOrdinal = pending.atoms.size();
            for (uint32_t limbIndex = 0; limbIndex != limbCount; ++limbIndex)
              pending.limbs.push_back({resolvedSetID, resolvedOrdinal,
                                       limbIndex, lowLimbs[limbIndex], 0,
                                       highLimbs[limbIndex], 0, 0});
            pending.atoms.push_back(
                {resolvedSetID, 0, 0, firstLimb, limbCount, resolvedOrdinal,
                 atom.kind,
                 atom.flags & (FunctionalValueAtomLowerInclusive |
                               FunctionalValueAtomUpperInclusive)});
            continue;
          }
          const FunctionalExpression *lowExpression =
              lowerUnbounded ? nullptr : expressionSchema(atom.lowerExpression);
          const FunctionalExpression *highExpression =
              upperUnbounded
                  ? nullptr
                  : expressionSchema(
                        atom.kind == FunctionalValueAtomKind::IntegralValue
                            ? atom.lowerExpression
                            : atom.upperExpression);
          FunctionalWildcardCube lowCube, highCube;
          if ((!lowerUnbounded &&
               (!lowExpression ||
                !decodeFunctionalWildcardCube(*low, lowExpression->signedness,
                                              lowCube))) ||
              (!upperUnbounded &&
               (!highExpression ||
                !decodeFunctionalWildcardCube(*high, highExpression->signedness,
                                              highCube))))
            return TALOS_RT_INVALID_DESIGN;
          if (atom.kind == FunctionalValueAtomKind::IntegralValue) {
            std::vector<FunctionalWildcardCube> alternatives =
                castFunctionalWildcardCube(lowCube, set->bitWidth,
                                           set->signedness);
            if (alternatives.empty()) {
              std::fputs(
                  "warning: wildcard functional bin singleton is outside "
                  "the effective coverpoint type and is ignored\n",
                  stderr);
              continue;
            }
            for (const FunctionalWildcardCube &cube : alternatives) {
              uint32_t alternativeFirstLimb = pending.limbs.size();
              uint32_t resolvedOrdinal = pending.atoms.size();
              for (uint32_t limbIndex = 0; limbIndex != limbCount;
                   ++limbIndex) {
                uint64_t wildcardMask = cube.wildcard[limbIndex];
                uint64_t aval = cube.aval[limbIndex] & ~wildcardMask;
                pending.limbs.push_back({resolvedSetID, resolvedOrdinal,
                                         limbIndex, aval, wildcardMask, aval,
                                         wildcardMask, wildcardMask});
              }
              pending.atoms.push_back({resolvedSetID, 0, 0,
                                       alternativeFirstLimb, limbCount,
                                       resolvedOrdinal, atom.kind, atom.flags});
            }
            continue;
          }

          FunctionalInteger originalLow =
              lowerUnbounded ? targetMinimum
                             : wildcardCubeExtreme(lowCube, false);
          FunctionalInteger originalHigh =
              upperUnbounded ? targetMaximum
                             : wildcardCubeExtreme(highCube, true);
          if (compareFunctionalInteger(originalLow, originalHigh) > 0) {
            std::fputs("warning: wildcard functional bin range has reversed "
                       "bounds and is ignored\n",
                       stderr);
            continue;
          }
          FunctionalInteger clippedLow =
              compareFunctionalInteger(originalLow, targetMinimum) < 0
                  ? targetMinimum
                  : originalLow;
          FunctionalInteger clippedHigh =
              compareFunctionalInteger(originalHigh, targetMaximum) > 0
                  ? targetMaximum
                  : originalHigh;
          if (compareFunctionalInteger(clippedLow, clippedHigh) > 0) {
            std::fputs("warning: wildcard functional bin range is outside "
                       "the effective coverpoint type and is ignored\n",
                       stderr);
            continue;
          }
          if (compareFunctionalInteger(clippedLow, originalLow) != 0 ||
              compareFunctionalInteger(clippedHigh, originalHigh) != 0)
            std::fputs("warning: wildcard functional bin range is clipped to "
                       "the effective coverpoint type\n",
                       stderr);
          std::vector<uint64_t> lowLimbs =
              encodeFunctionalInteger(clippedLow, set->bitWidth);
          std::vector<uint64_t> highLimbs =
              encodeFunctionalInteger(clippedHigh, set->bitWidth);
          uint32_t resolvedOrdinal = pending.atoms.size();
          for (uint32_t limbIndex = 0; limbIndex != limbCount; ++limbIndex)
            pending.limbs.push_back({resolvedSetID, resolvedOrdinal, limbIndex,
                                     lowLimbs[limbIndex], 0,
                                     highLimbs[limbIndex], 0, 0});
          pending.atoms.push_back(
              {resolvedSetID, 0, 0, firstLimb, limbCount, resolvedOrdinal,
               atom.kind,
               atom.flags & (FunctionalValueAtomLowerInclusive |
                             FunctionalValueAtomUpperInclusive)});
          continue;
        }
        if (atom.lowerExpression || atom.upperExpression)
          return TALOS_RT_INVALID_DESIGN;
        for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex) {
          const auto &limb =
              schema.functionalValueLimbs[atom.firstLimb + limbIndex];
          uint32_t resolvedOrdinal = pending.atoms.size();
          pending.limbs.push_back({resolvedSetID, resolvedOrdinal, limb.ordinal,
                                   limb.lowAval, limb.lowBval, limb.highAval,
                                   limb.highBval, limb.wildcardMask});
        }
        uint32_t resolvedOrdinal = pending.atoms.size();
        pending.atoms.push_back({resolvedSetID, atom.realLowBits,
                                 atom.realHighBits, firstLimb, atom.limbCount,
                                 resolvedOrdinal, atom.kind, atom.flags});
      }
    }
    pending.set.atomCount = static_cast<uint32_t>(pending.atoms.size());
    resolvedTemplateSet = std::move(pending);
  }

  if (isDefault && plan->arrayMode == FunctionalBinArrayMode::Unsized) {
    pendingDefaultArrays.push_back(
        {bin, plan, item->second, binID,
         static_cast<uint32_t>(resolvedGroupRows.size())});
    resolvedGroupRows.push_back({typeID,
                                 {},
                                 item->second,
                                 bin->id,
                                 static_cast<uint32_t>(resolvedBinRows.size()),
                                 0,
                                 0,
                                 FunctionalBinArrayMode::Unsized,
                                 FunctionalBinDistributionKind::PerValue,
                                 plan->flags,
                                 bin->kind});
    return TALOS_RT_OK;
  }

  std::vector<std::vector<PendingAtom>> expansionAtoms;
  std::vector<std::string> expansionLabels;
  bool expansionLabelsIncludeClosingBracket = false;
  uint32_t arrayCardinality = 0;
  if (plan->arrayMode == FunctionalBinArrayMode::Scalar) {
    arrayCardinality = 0;
    expansionAtoms.resize(1);
    if (resolvedTemplateSet)
      expansionAtoms.front() = unpackPendingAtoms(*resolvedTemplateSet);
    if (!withExpressions.empty()) {
      if (!resolvedTemplateSet ||
          resolvedTemplateSet->set.kind != FunctionalValueSetKind::Integral)
        return TALOS_RT_INVALID_DESIGN;
      const uint32_t bitWidth = resolvedTemplateSet->set.bitWidth;
      const auto signedness = resolvedTemplateSet->set.signedness;
      const uint32_t limbCount = functionalLimbCount(bitWidth);
      std::vector<PendingAtom> selected;
      uint32_t candidateOrdinal = 0;
      for (const PendingAtom &source : expansionAtoms.front()) {
        if (source.limbs.size() != limbCount ||
            (source.atom.kind != FunctionalValueAtomKind::IntegralValue &&
             source.atom.kind != FunctionalValueAtomKind::IntegralRange) ||
            std::any_of(
                source.limbs.begin(), source.limbs.end(), [](const auto &limb) {
                  return limb.lowBval || limb.highBval || limb.wildcardMask;
                }))
          return TALOS_RT_INVALID_DESIGN;
        FunctionalMagnitude current(limbCount), high(limbCount);
        for (uint32_t limb = 0; limb != limbCount; ++limb) {
          current[limb] = source.limbs[limb].lowAval;
          high[limb] = source.limbs[limb].highAval;
        }
        if (signedness == CoverageSignedness::Signed) {
          toggleFunctionalSignBias(current, bitWidth);
          toggleFunctionalSignBias(high, bitWidth);
        }
        normalizeFunctionalMagnitude(current);
        normalizeFunctionalMagnitude(high);
        if (compareMagnitude(current, high) > 0)
          return TALOS_RT_INVALID_DESIGN;
        while (true) {
          if (candidateOrdinal == withPredicateResults.size())
            return TALOS_RT_INVALID_DESIGN;
          if (withPredicateResults[candidateOrdinal]) {
            FunctionalMagnitude encoded = current;
            encoded.resize(limbCount);
            if (signedness == CoverageSignedness::Signed)
              toggleFunctionalSignBias(encoded, bitWidth);
            PendingAtom atom;
            atom.atom.kind = FunctionalValueAtomKind::IntegralValue;
            atom.atom.flags = FunctionalValueAtomLowerInclusive |
                              FunctionalValueAtomUpperInclusive;
            atom.atom.limbCount = limbCount;
            for (uint32_t limb = 0; limb != limbCount; ++limb)
              atom.limbs.push_back(
                  {0, 0, limb, encoded[limb], 0, encoded[limb], 0, 0});
            selected.push_back(std::move(atom));
          }
          ++candidateOrdinal;
          if (compareMagnitude(current, high) == 0)
            break;
          current = addFunctionalMagnitudes(current, FunctionalMagnitude{1});
        }
      }
      if (candidateOrdinal != withPredicateResults.size())
        return TALOS_RT_INVALID_DESIGN;
      expansionAtoms.front() = std::move(selected);
    }
  } else {
    if (!resolvedTemplateSet)
      return TALOS_RT_INVALID_DESIGN;
    if (resolvedTemplateSet->set.kind == FunctionalValueSetKind::Real) {
      if (plan->arrayMode != FunctionalBinArrayMode::Unsized &&
          plan->arrayMode != FunctionalBinArrayMode::Fixed)
        return TALOS_RT_INVALID_DESIGN;
      const double interval = effectiveRealInterval(item->second);
      if (!std::isfinite(interval) || interval <= 0.0)
        return TALOS_RT_INVALID_DESIGN;

      auto decodeRealBits = [](uint64_t bits) {
        double value = 0.0;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
      };
      auto encodeRealBits = [](double value) {
        uint64_t bits = 0;
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
      };
      auto makeRealAtom = [&](double low, double high, uint32_t flags) {
        PendingAtom result;
        result.atom.kind = FunctionalValueAtomKind::RealInterval;
        result.atom.realLowBits = encodeRealBits(low);
        result.atom.realHighBits = encodeRealBits(high);
        result.atom.flags = flags;
        return result;
      };

      std::vector<PendingAtom> realItems;
      for (const PendingAtom &source :
           unpackPendingAtoms(*resolvedTemplateSet)) {
        if (source.atom.kind != FunctionalValueAtomKind::RealInterval ||
            !source.limbs.empty())
          return TALOS_RT_INVALID_DESIGN;
        const bool lowerUnbounded =
            source.atom.flags & FunctionalValueAtomLowerUnbounded;
        const bool upperUnbounded =
            source.atom.flags & FunctionalValueAtomUpperUnbounded;
        const bool range = source.atom.flags & FunctionalValueAtomRealRange;
        const double low = decodeRealBits(source.atom.realLowBits);
        const double high = decodeRealBits(source.atom.realHighBits);
        if (!range || lowerUnbounded || upperUnbounded ||
            high - low <= interval) {
          if (realItems.size() == ParseLimits{}.maxRecords)
            return TALOS_RT_OUT_OF_RESOURCES;
          realItems.push_back(source);
          continue;
        }

        const double span = high - low;
        const double partitionCount = std::ceil(span / interval);
        const uint64_t remainingLimit =
            ParseLimits{}.maxRecords - realItems.size();
        if (!std::isfinite(span) || !std::isfinite(partitionCount) ||
            partitionCount > static_cast<double>(remainingLimit) + 1.0)
          return TALOS_RT_OUT_OF_RESOURCES;
        uint64_t partitions = static_cast<uint64_t>(partitionCount);
        auto boundary = [&](uint64_t ordinal) {
          return low + interval * static_cast<double>(ordinal);
        };
        // Division and endpoint construction round independently in
        // binary64. Select the smallest ordinal whose constructed boundary
        // reaches the range high, so 0.75 + 3*0.01 ending at 0.78 does not
        // acquire a spurious sliver while nextafter(10,+inf) still does.
        while (partitions > 1 && boundary(partitions - 1) >= high)
          --partitions;
        while (boundary(partitions) < high) {
          if (partitions == remainingLimit)
            return TALOS_RT_OUT_OF_RESOURCES;
          ++partitions;
        }
        if (partitions > remainingLimit)
          return TALOS_RT_OUT_OF_RESOURCES;
        for (uint64_t partition = 0; partition != partitions; ++partition) {
          const bool last = partition + 1 == partitions;
          const double current = partition ? boundary(partition) : low;
          const double next = last ? high : boundary(partition + 1);
          if (!std::isfinite(current) || !std::isfinite(next) ||
              next <= current || (!last && next >= high))
            return TALOS_RT_INVALID_DESIGN;
          if (realItems.size() == ParseLimits{}.maxRecords)
            return TALOS_RT_OUT_OF_RESOURCES;
          realItems.push_back(
              makeRealAtom(current, next,
                           FunctionalValueAtomLowerInclusive |
                               (last ? FunctionalValueAtomUpperInclusive : 0) |
                               FunctionalValueAtomRealRange));
        }
      }

      auto realItemKey = [&](const PendingAtom &entry) {
        constexpr uint32_t identityFlags = FunctionalValueAtomLowerInclusive |
                                           FunctionalValueAtomUpperInclusive |
                                           FunctionalValueAtomLowerUnbounded |
                                           FunctionalValueAtomUpperUnbounded |
                                           FunctionalValueAtomRealRange;
        const bool lowerUnbounded =
            entry.atom.flags & FunctionalValueAtomLowerUnbounded;
        const bool upperUnbounded =
            entry.atom.flags & FunctionalValueAtomUpperUnbounded;
        uint64_t lowBits = lowerUnbounded ? 0 : entry.atom.realLowBits;
        uint64_t highBits = upperUnbounded ? 0 : entry.atom.realHighBits;
        // IEEE 754 signed zeros compare equal and therefore describe the
        // same real item for duplicate merging.
        if (!lowerUnbounded && decodeRealBits(lowBits) == 0.0)
          lowBits = 0;
        if (!upperUnbounded && decodeRealBits(highBits) == 0.0)
          highBits = 0;
        return std::make_tuple(entry.atom.flags & identityFlags, lowBits,
                               highBits);
      };
      auto formatReal = [](double value, std::string &result) {
        char buffer[128];
        auto formatted = std::to_chars(std::begin(buffer), std::end(buffer),
                                       value, std::chars_format::general);
        if (formatted.ec != std::errc{})
          return false;
        result.assign(buffer, formatted.ptr);
        if (result.find_first_of(".eE") == std::string::npos)
          result += ".0";
        return true;
      };
      auto realItemLabel = [&](const PendingAtom &entry, std::string &result) {
        const bool range = entry.atom.flags & FunctionalValueAtomRealRange;
        const bool lowerUnbounded =
            entry.atom.flags & FunctionalValueAtomLowerUnbounded;
        const bool upperUnbounded =
            entry.atom.flags & FunctionalValueAtomUpperUnbounded;
        std::string low;
        if (lowerUnbounded)
          low = "$";
        else if (!formatReal(decodeRealBits(entry.atom.realLowBits), low))
          return false;
        if (!range) {
          result = std::move(low) + "]";
          return true;
        }
        std::string high;
        if (upperUnbounded)
          high = "$";
        else if (!formatReal(decodeRealBits(entry.atom.realHighBits), high))
          return false;
        result = std::move(low) + ":" + high +
                 ((entry.atom.flags & FunctionalValueAtomUpperInclusive) ? "]"
                                                                         : ")");
        return true;
      };

      if (plan->arrayMode == FunctionalBinArrayMode::Unsized) {
        std::vector<PendingAtom> uniqueItems;
        uniqueItems.reserve(realItems.size());
        std::set<std::tuple<uint32_t, uint64_t, uint64_t>> seenItems;
        for (PendingAtom &entry : realItems) {
          if (seenItems.insert(realItemKey(entry)).second)
            uniqueItems.push_back(std::move(entry));
        }
        if (uniqueItems.size() > UINT32_MAX)
          return TALOS_RT_OUT_OF_RESOURCES;
        arrayCardinality = static_cast<uint32_t>(uniqueItems.size());
        expansionAtoms.reserve(uniqueItems.size());
        expansionLabels.reserve(uniqueItems.size());
        expansionLabelsIncludeClosingBracket = true;
        for (PendingAtom &entry : uniqueItems) {
          std::string label;
          if (!realItemLabel(entry, label))
            return TALOS_RT_INVALID_DESIGN;
          expansionAtoms.push_back({std::move(entry)});
          expansionLabels.push_back(std::move(label));
        }
      } else {
        if (plan->arrayCardinality) {
          if (plan->arrayCardinality > UINT32_MAX)
            return TALOS_RT_OUT_OF_RESOURCES;
          arrayCardinality = static_cast<uint32_t>(plan->arrayCardinality);
        } else {
          const FunctionalExpression *cardinalitySchema =
              expressionSchema(plan->cardinalityExpression);
          const talos_rt_functional_value_v1 *cardinalityValue =
              expressionValue(plan->cardinalityExpression);
          FunctionalInteger cardinality;
          bool unknown = false;
          if (!cardinalitySchema || !cardinalityValue ||
              !decodeFunctionalInteger(*cardinalityValue,
                                       cardinalitySchema->signedness,
                                       cardinality, unknown))
            return TALOS_RT_INVALID_DESIGN;
          if (unknown || cardinality.negative || cardinality.magnitude.empty())
            return reportValueArraySize(*bin);
          if (!functionalMagnitudeFitsU32(cardinality.magnitude))
            return reportValueArrayLimit(*bin);
          arrayCardinality = functionalMagnitudeAsU32(cardinality.magnitude);
        }
        if (arrayCardinality > maxValueArrayBins)
          return reportValueArrayLimit(*bin);
        if (!arrayCardinality)
          return TALOS_RT_INVALID_DESIGN;
        expansionAtoms.resize(arrayCardinality);
        expansionLabels.reserve(arrayCardinality);
        const size_t perBin =
            std::max<size_t>(1, realItems.size() / arrayCardinality);
        size_t cursor = 0;
        for (uint32_t expansion = 0; expansion != arrayCardinality;
             ++expansion) {
          expansionLabels.push_back(std::to_string(expansion));
          const size_t remaining = realItems.size() - cursor;
          const size_t count = expansion + 1 == arrayCardinality
                                   ? remaining
                                   : std::min(perBin, remaining);
          expansionAtoms[expansion].insert(
              expansionAtoms[expansion].end(),
              std::make_move_iterator(realItems.begin() + cursor),
              std::make_move_iterator(realItems.begin() + cursor + count));
          cursor += count;
        }
      }
    } else {
      if (resolvedTemplateSet->set.kind != FunctionalValueSetKind::Integral)
        return TALOS_RT_INVALID_DESIGN;
      const uint32_t bitWidth = resolvedTemplateSet->set.bitWidth;
      const auto signedness = resolvedTemplateSet->set.signedness;
      const uint32_t limbCount = functionalLimbCount(bitWidth);
      std::vector<PendingAtom> sourceAtoms =
          unpackPendingAtoms(*resolvedTemplateSet);

      auto endpoint = [&](const PendingAtom &atom, bool high) {
        FunctionalMagnitude result(limbCount);
        for (uint32_t ordinal = 0; ordinal != limbCount; ++ordinal)
          result[ordinal] =
              high ? atom.limbs[ordinal].highAval : atom.limbs[ordinal].lowAval;
        if (signedness == CoverageSignedness::Signed)
          toggleFunctionalSignBias(result, bitWidth);
        normalizeFunctionalMagnitude(result);
        return result;
      };
      auto atomCardinality = [&](const PendingAtom &atom,
                                 FunctionalMagnitude &result) {
        if (atom.atom.kind == FunctionalValueAtomKind::IntegralRange) {
          FunctionalMagnitude low = endpoint(atom, false);
          FunctionalMagnitude high = endpoint(atom, true);
          if (compareMagnitude(low, high) > 0)
            return false;
          result = subtractFunctionalMagnitudes(high, low);
          result = addFunctionalMagnitudes(result, FunctionalMagnitude{1});
          return true;
        }
        if (atom.atom.kind != FunctionalValueAtomKind::IntegralValue)
          return false;
        uint32_t wildcardBits = 0;
        for (const auto &limb : atom.limbs) {
          uint64_t wildcard = limb.wildcardMask;
          while (wildcard) {
            wildcard &= wildcard - 1;
            ++wildcardBits;
          }
        }
        result = functionalPowerOfTwoMagnitude(wildcardBits);
        return true;
      };

      std::vector<FunctionalMagnitude> sourceCardinalities;
      FunctionalMagnitude total;
      for (const PendingAtom &atom : sourceAtoms) {
        FunctionalMagnitude count;
        if (atom.limbs.size() != limbCount || !atomCardinality(atom, count))
          return TALOS_RT_INVALID_DESIGN;
        sourceCardinalities.push_back(count);
        total = addFunctionalMagnitudes(total, count);
      }

      struct ConcreteValue {
        FunctionalMagnitude aval;
        FunctionalMagnitude bval;
      };
      auto materializeConcreteValues =
          [&](const std::vector<PendingAtom> &atoms,
              std::vector<ConcreteValue> &values) -> talos_rt_status {
        for (const PendingAtom &atom : atoms) {
          FunctionalMagnitude count;
          if (atom.limbs.size() != limbCount || !atomCardinality(atom, count))
            return TALOS_RT_OUT_OF_RESOURCES;
          if (!functionalMagnitudeFitsU32(count) ||
              functionalMagnitudeAsU32(count) >
                  maxValueArrayBins - values.size())
            return reportValueArrayLimit(*bin);
          uint32_t concreteCount = functionalMagnitudeAsU32(count);
          if (atom.atom.kind == FunctionalValueAtomKind::IntegralRange) {
            FunctionalMagnitude current = endpoint(atom, false);
            for (uint32_t ordinal = 0; ordinal != concreteCount; ++ordinal) {
              FunctionalMagnitude encoded = current;
              if (encoded.size() < limbCount)
                encoded.resize(limbCount);
              if (signedness == CoverageSignedness::Signed)
                toggleFunctionalSignBias(encoded, bitWidth);
              values.push_back(
                  {std::move(encoded), FunctionalMagnitude(limbCount)});
              current =
                  addFunctionalMagnitudes(current, FunctionalMagnitude{1});
            }
            continue;
          }
          FunctionalMagnitude base(limbCount), bval(limbCount), wildcard;
          wildcard.resize(limbCount);
          std::vector<uint32_t> wildcardPositions;
          for (uint32_t ordinal = 0; ordinal != limbCount; ++ordinal) {
            base[ordinal] = atom.limbs[ordinal].lowAval;
            wildcard[ordinal] = atom.limbs[ordinal].wildcardMask;
            bval[ordinal] = atom.limbs[ordinal].lowBval & ~wildcard[ordinal];
          }
          for (uint32_t bitIndex = 0; bitIndex != bitWidth; ++bitIndex)
            if (functionalMagnitudeBit(wildcard, bitIndex))
              wildcardPositions.push_back(bitIndex);
          for (uint32_t ordinal = 0; ordinal != concreteCount; ++ordinal) {
            FunctionalMagnitude concrete = base;
            for (uint32_t position = 0; position != wildcardPositions.size();
                 ++position) {
              uint32_t bitIndex = wildcardPositions[position];
              uint64_t mask = uint64_t{1} << (bitIndex % 64);
              if ((ordinal >> position) & 1)
                concrete[bitIndex / 64] |= mask;
              else
                concrete[bitIndex / 64] &= ~mask;
            }
            values.push_back({std::move(concrete), bval});
          }
        }
        return TALOS_RT_OK;
      };
      auto makeConcreteAtom = [&](const ConcreteValue &value) {
        PendingAtom concrete;
        concrete.atom.kind = FunctionalValueAtomKind::IntegralValue;
        concrete.atom.flags = FunctionalValueAtomLowerInclusive |
                              FunctionalValueAtomUpperInclusive;
        concrete.atom.limbCount = limbCount;
        for (uint32_t ordinal = 0; ordinal != limbCount; ++ordinal)
          concrete.limbs.push_back({0, 0, ordinal, value.aval[ordinal],
                                    value.bval[ordinal], value.aval[ordinal],
                                    value.bval[ordinal], 0});
        return concrete;
      };
      auto concreteLabel = [&](const ConcreteValue &value) {
        if (std::any_of(value.bval.begin(), value.bval.end(),
                        [](uint64_t limb) { return limb != 0; }))
          return std::string("four-state");
        FunctionalInteger integer =
            functionalIntegerFromBits(value.aval, bitWidth, signedness);
        std::string label = functionalMagnitudeDecimal(integer.magnitude);
        return integer.negative ? "-" + label : label;
      };

      // IEEE 1800-2023 19.5.1 makes a separate bin for each value, so one that
      // several ranges list has one bin. Only a fixed number of bins retains
      // duplicates.
      auto removeDuplicates = [](auto &values, auto valueOf) {
        std::set<std::pair<FunctionalMagnitude, FunctionalMagnitude>> seen;
        values.erase(std::remove_if(
                         values.begin(), values.end(),
                         [&](const auto &entry) {
                           const ConcreteValue &value = valueOf(entry);
                           return !seen.insert({value.aval, value.bval}).second;
                         }),
                     values.end());
      };

      if (plan->arrayMode == FunctionalBinArrayMode::Unsized) {
        std::vector<ConcreteValue> values;
        talos_rt_status materialized =
            materializeConcreteValues(sourceAtoms, values);
        if (materialized != TALOS_RT_OK)
          return materialized;
        removeDuplicates(
            values, [](const ConcreteValue &value) -> auto & { return value; });
        if (values.size() > UINT32_MAX)
          return TALOS_RT_OUT_OF_RESOURCES;
        arrayCardinality = static_cast<uint32_t>(values.size());
        expansionAtoms.reserve(values.size());
        expansionLabels.reserve(values.size());
        for (const ConcreteValue &value : values) {
          expansionAtoms.push_back({makeConcreteAtom(value)});
          expansionLabels.push_back(concreteLabel(value));
        }
      } else {
        if (plan->arrayMode != FunctionalBinArrayMode::Fixed)
          return TALOS_RT_INVALID_DESIGN;
        if (plan->arrayCardinality) {
          if (plan->arrayCardinality > UINT32_MAX)
            return TALOS_RT_OUT_OF_RESOURCES;
          arrayCardinality = static_cast<uint32_t>(plan->arrayCardinality);
        } else {
          const FunctionalExpression *cardinalitySchema =
              expressionSchema(plan->cardinalityExpression);
          const talos_rt_functional_value_v1 *cardinalityValue =
              expressionValue(plan->cardinalityExpression);
          FunctionalInteger cardinality;
          bool unknown = false;
          if (!cardinalitySchema || !cardinalityValue ||
              !decodeFunctionalInteger(*cardinalityValue,
                                       cardinalitySchema->signedness,
                                       cardinality, unknown))
            return TALOS_RT_INVALID_DESIGN;
          if (unknown || cardinality.negative || cardinality.magnitude.empty())
            return reportValueArraySize(*bin);
          if (!functionalMagnitudeFitsU32(cardinality.magnitude))
            return reportValueArrayLimit(*bin);
          arrayCardinality = functionalMagnitudeAsU32(cardinality.magnitude);
        }
        if (arrayCardinality > maxValueArrayBins)
          return reportValueArrayLimit(*bin);
        if (!arrayCardinality)
          return TALOS_RT_INVALID_DESIGN;
        expansionAtoms.resize(arrayCardinality);
        expansionLabels.reserve(arrayCardinality);
        uint32_t remainder = 0;
        FunctionalMagnitude quotient =
            divideFunctionalMagnitude(total, arrayCardinality, remainder);
        // IEEE 1800-2017/2023 19.5.1 defines B as the integer quotient,
        // but never less than one. When bins outnumber values, assign the
        // source occurrences to the leading bins and retain the remaining
        // bins as empty.
        if (quotient.empty()) {
          quotient = FunctionalMagnitude{1};
          remainder = 0;
        }
        size_t sourceIndex = 0;
        FunctionalMagnitude sourceOffset;

        auto appendSlice = [&](const PendingAtom &source,
                               const FunctionalMagnitude &offset,
                               const FunctionalMagnitude &length,
                               std::vector<PendingAtom> &output) {
          if (length.empty())
            return true;
          if (source.atom.kind == FunctionalValueAtomKind::IntegralRange) {
            FunctionalMagnitude low =
                addFunctionalMagnitudes(endpoint(source, false), offset);
            FunctionalMagnitude high = addFunctionalMagnitudes(
                low,
                subtractFunctionalMagnitudes(length, FunctionalMagnitude{1}));
            low.resize(limbCount);
            high.resize(limbCount);
            if (signedness == CoverageSignedness::Signed) {
              toggleFunctionalSignBias(low, bitWidth);
              toggleFunctionalSignBias(high, bitWidth);
            }
            PendingAtom slice;
            slice.atom.kind = compareMagnitude(low, high) == 0
                                  ? FunctionalValueAtomKind::IntegralValue
                                  : FunctionalValueAtomKind::IntegralRange;
            slice.atom.flags = FunctionalValueAtomLowerInclusive |
                               FunctionalValueAtomUpperInclusive;
            slice.atom.limbCount = limbCount;
            for (uint32_t ordinal = 0; ordinal != limbCount; ++ordinal)
              slice.limbs.push_back(
                  {0, 0, ordinal, low[ordinal], 0, high[ordinal], 0, 0});
            output.push_back(std::move(slice));
            return true;
          }

          FunctionalMagnitude wildcard(limbCount), biasedValue(limbCount);
          std::vector<uint32_t> wildcardPositions;
          for (uint32_t ordinal = 0; ordinal != limbCount; ++ordinal) {
            wildcard[ordinal] = source.limbs[ordinal].wildcardMask;
            biasedValue[ordinal] = source.limbs[ordinal].lowAval;
          }
          if (signedness == CoverageSignedness::Signed) {
            uint32_t signBit = bitWidth - 1;
            if (!functionalMagnitudeBit(wildcard, signBit))
              toggleFunctionalSignBias(biasedValue, bitWidth);
          }
          for (uint32_t bitIndex = 0; bitIndex != bitWidth; ++bitIndex)
            if (functionalMagnitudeBit(wildcard, bitIndex))
              wildcardPositions.push_back(bitIndex);
          if (wildcardPositions.empty()) {
            output.push_back(source);
            return length == FunctionalMagnitude{1};
          }

          FunctionalMagnitude current = offset;
          FunctionalMagnitude remaining = length;
          while (!remaining.empty()) {
            uint32_t alignment = functionalMagnitudeTrailingZeros(current);
            uint32_t lengthPower = functionalMagnitudeBitWidth(remaining) - 1;
            uint32_t blockPower =
                std::min<uint32_t>(wildcardPositions.size(), lengthPower);
            if (alignment != UINT32_MAX)
              blockPower = std::min(blockPower, alignment);
            PendingAtom slice = source;
            for (uint32_t ordinal = 0; ordinal != limbCount; ++ordinal) {
              slice.limbs[ordinal].lowAval = biasedValue[ordinal];
              slice.limbs[ordinal].highAval = biasedValue[ordinal];
              slice.limbs[ordinal].lowBval = 0;
              slice.limbs[ordinal].highBval = 0;
              slice.limbs[ordinal].wildcardMask = 0;
            }
            for (uint32_t position = 0; position != wildcardPositions.size();
                 ++position) {
              uint32_t bitIndex = wildcardPositions[position];
              uint64_t mask = uint64_t{1} << (bitIndex % 64);
              auto &limb = slice.limbs[bitIndex / 64];
              if (position < blockPower) {
                limb.lowAval &= ~mask;
                limb.highAval &= ~mask;
                limb.lowBval |= mask;
                limb.highBval |= mask;
                limb.wildcardMask |= mask;
              } else if (functionalMagnitudeBit(current, position)) {
                limb.lowAval |= mask;
                limb.highAval |= mask;
              } else {
                limb.lowAval &= ~mask;
                limb.highAval &= ~mask;
              }
            }
            if (signedness == CoverageSignedness::Signed) {
              uint32_t signBit = bitWidth - 1;
              if (!(slice.limbs[signBit / 64].wildcardMask &
                    (uint64_t{1} << (signBit % 64)))) {
                slice.limbs[signBit / 64].lowAval ^= uint64_t{1}
                                                     << (signBit % 64);
                slice.limbs[signBit / 64].highAval ^= uint64_t{1}
                                                      << (signBit % 64);
              }
            }
            output.push_back(std::move(slice));
            FunctionalMagnitude block =
                functionalPowerOfTwoMagnitude(blockPower);
            current = addFunctionalMagnitudes(current, block);
            remaining = subtractFunctionalMagnitudes(remaining, block);
          }
          return true;
        };

        for (uint32_t expansion = 0; expansion != arrayCardinality;
             ++expansion) {
          expansionLabels.push_back(std::to_string(expansion));
          FunctionalMagnitude required = quotient;
          if (expansion + 1 == arrayCardinality && remainder)
            required = addFunctionalMagnitudes(required,
                                               FunctionalMagnitude{remainder});
          while (!required.empty()) {
            if (sourceIndex == sourceAtoms.size())
              break;
            FunctionalMagnitude available = subtractFunctionalMagnitudes(
                sourceCardinalities[sourceIndex], sourceOffset);
            FunctionalMagnitude take = compareMagnitude(available, required) < 0
                                           ? available
                                           : required;
            if (!appendSlice(sourceAtoms[sourceIndex], sourceOffset, take,
                             expansionAtoms[expansion]))
              return TALOS_RT_INVALID_DESIGN;
            sourceOffset = addFunctionalMagnitudes(sourceOffset, take);
            required = subtractFunctionalMagnitudes(required, take);
            if (compareMagnitude(sourceOffset,
                                 sourceCardinalities[sourceIndex]) == 0) {
              ++sourceIndex;
              sourceOffset.clear();
            }
          }
        }
      }

      if (!withExpressions.empty()) {
        // IEEE 1800-2017/2023 19.5.1.1 applies the predicate to each
        // source occurrence, preserving duplicates and range-list order.
        // The compiler transports one Boolean result per occurrence; the
        // runtime independently reconstructs that stream and requires an
        // exact cardinality match before using it.
        std::vector<ConcreteValue> candidates;
        talos_rt_status materialized =
            materializeConcreteValues(sourceAtoms, candidates);
        if (materialized != TALOS_RT_OK)
          return materialized;
        if (candidates.size() != withPredicateResults.size())
          return TALOS_RT_INVALID_DESIGN;
        for (const ConcreteValue &candidate : candidates)
          if (std::any_of(candidate.bval.begin(), candidate.bval.end(),
                          [](uint64_t limb) { return limb != 0; }))
            return TALOS_RT_INVALID_DESIGN;

        std::vector<uint32_t> occurrences;
        occurrences.reserve(candidates.size());
        for (uint32_t ordinal = 0; ordinal != candidates.size(); ++ordinal)
          if (groupDistributeFirst || withPredicateResults[ordinal])
            occurrences.push_back(ordinal);

        expansionAtoms.clear();
        expansionLabels.clear();
        expansionLabelsIncludeClosingBracket = false;
        if (plan->arrayMode == FunctionalBinArrayMode::Scalar) {
          expansionAtoms.resize(1);
          for (uint32_t ordinal : occurrences)
            if (withPredicateResults[ordinal])
              expansionAtoms.front().push_back(
                  makeConcreteAtom(candidates[ordinal]));
          arrayCardinality = 0;
        } else if (plan->arrayMode == FunctionalBinArrayMode::Unsized) {
          // The clause preserves equivalent items for the distribution, which
          // makes one bin of them here.
          removeDuplicates(occurrences,
                           [&](uint32_t ordinal) -> const ConcreteValue & {
                             return candidates[ordinal];
                           });
          if (occurrences.size() > UINT32_MAX)
            return TALOS_RT_OUT_OF_RESOURCES;
          arrayCardinality = static_cast<uint32_t>(occurrences.size());
          expansionAtoms.resize(arrayCardinality);
          expansionLabels.reserve(arrayCardinality);
          for (uint32_t expansion = 0; expansion != arrayCardinality;
               ++expansion) {
            uint32_t ordinal = occurrences[expansion];
            expansionLabels.push_back(concreteLabel(candidates[ordinal]));
            if (withPredicateResults[ordinal])
              expansionAtoms[expansion].push_back(
                  makeConcreteAtom(candidates[ordinal]));
          }
        } else if (plan->arrayMode == FunctionalBinArrayMode::Fixed) {
          if (!arrayCardinality)
            return TALOS_RT_INVALID_DESIGN;
          expansionAtoms.resize(arrayCardinality);
          expansionLabels.reserve(arrayCardinality);
          const size_t valuesPerBin =
              std::max<size_t>(1, occurrences.size() / arrayCardinality);
          size_t cursor = 0;
          for (uint32_t expansion = 0; expansion != arrayCardinality;
               ++expansion) {
            expansionLabels.push_back(std::to_string(expansion));
            const size_t remaining = occurrences.size() - cursor;
            const size_t count = expansion + 1 == arrayCardinality
                                     ? remaining
                                     : std::min(valuesPerBin, remaining);
            for (size_t index = 0; index != count; ++index) {
              uint32_t ordinal = occurrences[cursor + index];
              if (withPredicateResults[ordinal])
                expansionAtoms[expansion].push_back(
                    makeConcreteAtom(candidates[ordinal]));
            }
            cursor += count;
          }
        } else {
          return TALOS_RT_INVALID_DESIGN;
        }
      }
    }
  }

  const uint32_t firstBin = static_cast<uint32_t>(resolvedBinRows.size());
  for (uint32_t expansion = 0; expansion != expansionAtoms.size();
       ++expansion) {
    uint64_t expansionBinID = binID;
    uint64_t expansionSetID = resolvedSetID;
    if (expansion) {
      expansionBinID = resolvedFunctionalID("functional.resolved.bin", typeID,
                                            bin->id, expansion, binIDs);
      expansionSetID =
          resolvedFunctionalID("functional.resolved.value-set", typeID,
                               plan->valueSet, expansion, valueSetIDs);
      if (!expansionBinID || !expansionSetID)
        return TALOS_RT_INVALID_DESIGN;
      binIDs.insert(expansionBinID);
      valueSetIDs.insert(expansionSetID);
    }
    std::string resolvedName = bin->name;
    std::string resolvedHierarchy = bin->hierarchy;
    if (plan->arrayMode != FunctionalBinArrayMode::Scalar) {
      const std::string suffix =
          "[" + expansionLabels[expansion] +
          (expansionLabelsIncludeClosingBracket ? "" : "]");
      resolvedName += suffix;
      resolvedHierarchy += suffix;
    }
    uint32_t flags = bin->flags;
    if (resolvedTemplateSet && expansionAtoms[expansion].empty())
      flags |= FunctionalBinEmpty;
    resolvedBinRows.push_back({typeID,
                               {},
                               expansionBinID,
                               bin->id,
                               item->second,
                               std::move(resolvedName),
                               bin->kind,
                               flags,
                               nextResolvedBinOrdinal[item->second]++,
                               expansion,
                               effectiveAtLeast(item->second),
                               std::move(resolvedHierarchy)});
    if (resolvedTemplateSet)
      pendingSets.push_back(
          packPendingSet(*resolvedTemplateSet, expansionAtoms[expansion],
                         expansionSetID, expansionBinID, expansion));
    resolvedPlanRows.push_back({typeID,
                                {},
                                expansionBinID,
                                expansionSetID,
                                plan->iffExpression,
                                plan->cardinalityExpression,
                                arrayCardinality,
                                plan->arrayMode,
                                plan->distribution,
                                plan->flags});
  }
  resolvedGroupRows.push_back({typeID,
                               {},
                               item->second,
                               bin->id,
                               firstBin,
                               static_cast<uint32_t>(expansionAtoms.size()),
                               arrayCardinality,
                               plan->arrayMode,
                               plan->distribution,
                               plan->flags,
                               bin->kind});
  return TALOS_RT_OK;
}

talos_rt_status FunctionalTypeResolver::resolveTransitionBin(
    const talos::coverage::FunctionalBin *bin,
    IndexMap<uint64_t, uint64_t>::iterator item) {
  using namespace talos::coverage;
  const auto *plan = lookup(binPlans, bin->id);
  const auto *program = lookup(transitionPrograms, bin->id);
  const bool defaultSequence = (bin->flags & FunctionalBinDefaultSequence) != 0;
  const bool scalar = plan && plan->arrayMode == FunctionalBinArrayMode::Scalar;
  const bool multiple =
      plan && plan->arrayMode == FunctionalBinArrayMode::Unsized;
  if (!plan || !program || plan->valueSet || (!scalar && !multiple) ||
      plan->cardinalityExpression || plan->arrayCardinality ||
      (scalar && plan->distribution != FunctionalBinDistributionKind::None) ||
      (multiple &&
       plan->distribution != FunctionalBinDistributionKind::PerValue) ||
      (defaultSequence && !scalar) ||
      (defaultSequence ? program->alternativeCount != 0
                       : program->alternativeCount == 0) ||
      uint64_t{program->firstAlternative} + program->alternativeCount >
          schema.transitionAlternatives.size())
    return TALOS_RT_INVALID_DESIGN;

  if (multiple) {
    struct ConcreteValue {
      PendingAtom atom;
      std::string label;
    };
    struct ConcreteStep {
      const FunctionalValueSet *templateSet = nullptr;
      std::vector<ConcreteValue> values;
      uint64_t lowerBound = 1;
      uint64_t upperBound = 1;
      TransitionRepetitionKind repetition = TransitionRepetitionKind::Once;
    };
    struct ConcreteSelection {
      uint32_t step = 0;
      uint32_t value = 0;
      uint64_t repetitions = 1;
    };
    struct ConcreteSequence {
      std::vector<ConcreteSelection> selections;
      std::string label;
    };
    // The transition itself, however it is written: 1=>1 is 1[*2].
    using TransitionKey = std::vector<std::pair<std::string, uint64_t>>;

    const uint32_t firstBin = static_cast<uint32_t>(resolvedBinRows.size());
    const uint32_t firstPlan = static_cast<uint32_t>(resolvedPlanRows.size());
    uint32_t binExpansionOrdinal = 0;
    std::set<TransitionKey> emittedTransitions;
    uint64_t requestedBins = 0;
    for (uint32_t alternativeOrdinal = 0;
         alternativeOrdinal != program->alternativeCount;
         ++alternativeOrdinal) {
      const TransitionAlternative &templateAlternative =
          schema.transitionAlternatives[program->firstAlternative +
                                        alternativeOrdinal];
      if (templateAlternative.bin != bin->id ||
          templateAlternative.ordinal != alternativeOrdinal ||
          !templateAlternative.stepCount ||
          uint64_t{templateAlternative.firstStep} +
                  templateAlternative.stepCount >
              schema.transitionSteps.size())
        return TALOS_RT_INVALID_DESIGN;

      std::vector<ConcreteStep> concreteSteps;
      concreteSteps.reserve(templateAlternative.stepCount);
      bool alternativeSurvives = true;
      for (uint32_t stepOrdinal = 0;
           stepOrdinal != templateAlternative.stepCount; ++stepOrdinal) {
        const TransitionStep &templateStep =
            schema.transitionSteps[templateAlternative.firstStep + stepOrdinal];
        const bool once =
            templateStep.repetition == TransitionRepetitionKind::Once;
        const bool consecutive =
            templateStep.repetition == TransitionRepetitionKind::Consecutive;
        uint64_t lowerBound = 1;
        uint64_t upperBound = 1;
        bool positive = true;
        if (templateStep.bin != bin->id ||
            templateStep.alternativeOrdinal != alternativeOrdinal ||
            templateStep.ordinal != stepOrdinal || (!once && !consecutive) ||
            !resolveTransitionBounds(templateStep, lowerBound, upperBound,
                                     positive))
          return TALOS_RT_INVALID_DESIGN;
        if (!positive)
          return reportTransitionRepetition(*bin);
        const auto *set = lookup(valueSets, templateStep.valueSet);
        if (!set || set->kind != FunctionalValueSetKind::Integral ||
            set->setExpression || !set->atomCount ||
            (set->flags & ~FunctionalValueSetNeedsResolution) ||
            uint64_t{set->firstAtom} + set->atomCount >
                schema.functionalValueAtoms.size())
          return TALOS_RT_INVALID_DESIGN;

        if (templateAlternative.stepCount == 1 &&
            hasLengthZeroTransition(templateStep.repetition, lowerBound,
                                    upperBound))
          return reportLengthZeroTransition(*bin);

        const bool targetSigned = set->signedness == CoverageSignedness::Signed;
        const uint32_t limbCount = functionalLimbCount(set->bitWidth);
        std::vector<PendingAtom> resolvedAtoms;
        for (uint32_t atomIndex = 0; atomIndex != set->atomCount; ++atomIndex) {
          const FunctionalValueAtom &atom =
              schema.functionalValueAtoms[set->firstAtom + atomIndex];
          talos_rt_status status = resolveTransitionAtom(
              atom, *set, (bin->flags & FunctionalBinWildcard) != 0,
              resolvedAtoms);
          if (status != TALOS_RT_OK)
            return status;
        }
        std::vector<IntegralCoverageShape> shapes;
        shapes.reserve(resolvedAtoms.size());
        for (const PendingAtom &atom : resolvedAtoms) {
          if (atom.limbs.size() != limbCount)
            return TALOS_RT_INVALID_DESIGN;
          IntegralCoverageShape shape;
          shape.interval =
              atom.atom.kind == FunctionalValueAtomKind::IntegralRange;
          if (!shape.interval &&
              atom.atom.kind != FunctionalValueAtomKind::IntegralValue)
            return TALOS_RT_INVALID_DESIGN;
          if (shape.interval) {
            shape.low.resize(limbCount);
            shape.high.resize(limbCount);
          } else {
            shape.value.resize(limbCount);
            shape.wildcard.resize(limbCount);
          }
          for (uint32_t limb = 0; limb != limbCount; ++limb) {
            const auto &value = atom.limbs[limb];
            if (shape.interval) {
              if (value.lowBval || value.highBval || value.wildcardMask)
                return TALOS_RT_INVALID_DESIGN;
              shape.low[limb] = value.lowAval;
              shape.high[limb] = value.highAval;
            } else {
              if (value.lowBval & ~value.wildcardMask)
                return TALOS_RT_INVALID_DESIGN;
              shape.value[limb] = value.lowAval & ~value.wildcardMask;
              shape.wildcard[limb] = value.wildcardMask;
            }
          }
          if (targetSigned) {
            const uint32_t signBit = set->bitWidth - 1;
            const uint32_t signLimb = signBit / 64;
            const uint64_t signMask = uint64_t{1} << (signBit % 64);
            if (shape.interval) {
              shape.low[signLimb] ^= signMask;
              shape.high[signLimb] ^= signMask;
            } else {
              shape.value[signLimb] ^= signMask;
              shape.value[signLimb] &= ~shape.wildcard[signLimb];
            }
          }
          shapes.push_back(std::move(shape));
        }

        ConcreteStep concreteStep;
        concreteStep.templateSet = &*set;
        concreteStep.lowerBound = lowerBound;
        concreteStep.upperBound = upperBound;
        concreteStep.repetition = templateStep.repetition;
        std::vector<FunctionalMagnitude> values;
        talos_rt_status enumerationStatus = enumerateIntegralShapeUnion(
            shapes, set->bitWidth, maxTransitionArrayBins, values);
        if (enumerationStatus == TALOS_RT_OUT_OF_RESOURCES)
          return reportTransitionArrayLimit(*bin);
        if (enumerationStatus != TALOS_RT_OK)
          return enumerationStatus;
        concreteStep.values.reserve(values.size());
        for (FunctionalMagnitude &orderedValue : values) {
          if (targetSigned)
            toggleFunctionalSignBias(orderedValue, set->bitWidth);
          PendingAtom concrete;
          concrete.atom.kind = FunctionalValueAtomKind::IntegralValue;
          concrete.atom.flags = FunctionalValueAtomLowerInclusive |
                                FunctionalValueAtomUpperInclusive;
          concrete.atom.limbCount = limbCount;
          for (uint32_t limb = 0; limb != limbCount; ++limb)
            concrete.limbs.push_back(
                {0, 0, limb, orderedValue[limb], 0, orderedValue[limb], 0, 0});
          FunctionalInteger integer = functionalIntegerFromBits(
              orderedValue, set->bitWidth, set->signedness);
          std::string label = functionalMagnitudeDecimal(integer.magnitude);
          concreteStep.values.push_back(
              {std::move(concrete), integer.negative ? "-" + label : label});
        }
        if (concreteStep.values.empty())
          alternativeSurvives = false;
        concreteSteps.push_back(std::move(concreteStep));
      }

      std::vector<ConcreteSequence> sequences(1);
      if (!alternativeSurvives)
        sequences.clear();

      // Count the transitions before any of them takes memory.
      constexpr uint64_t limit = maxTransitionArrayBins;
      uint64_t expansions = alternativeSurvives ? 1 : 0;
      for (const ConcreteStep &step : concreteSteps) {
        if (!expansions)
          break;
        const uint64_t valueCount = step.values.size();
        uint64_t choices = 0;
        if (valueCount == 1) {
          choices = std::min(step.upperBound - step.lowerBound, limit) + 1;
        } else {
          uint64_t power = 1;
          for (uint64_t repetitions = 0;
               repetitions <= step.upperBound && choices <= limit;
               ++repetitions) {
            if (repetitions >= step.lowerBound)
              choices += power;
            power = std::min(power * valueCount, limit + 1);
          }
        }
        if (choices > limit / expansions)
          return reportTransitionArrayLimit(*bin);
        expansions *= choices;
      }
      requestedBins += expansions;
      if (requestedBins > limit)
        return reportTransitionArrayLimit(*bin);

      for (uint32_t stepIndex = 0; stepIndex != concreteSteps.size();
           ++stepIndex) {
        const ConcreteStep &step = concreteSteps[stepIndex];
        if (step.values.empty()) {
          sequences.clear();
          break;
        }
        // IEEE 1800-2023 19.5.2 repeats the item, not one value of it:
        // 1,2[*2] is 1,2 => 1,2. Each repetition of an item with several
        // values selects its own one.
        std::vector<ConcreteSequence> components;
        for (uint64_t repetitions = step.lowerBound;
             repetitions <= step.upperBound; ++repetitions) {
          if (step.values.size() == 1) {
            std::string label = step.values.front().label;
            if (step.repetition == TransitionRepetitionKind::Consecutive)
              label += "[*" + std::to_string(repetitions) + "]";
            components.push_back(
                {{{stepIndex, 0, repetitions}}, std::move(label)});
            continue;
          }
          uint64_t choices = 1;
          for (uint64_t repeat = 0; repeat != repetitions; ++repeat)
            choices *= step.values.size();
          for (uint64_t choice = 0; choice != choices; ++choice) {
            ConcreteSequence component;
            uint64_t remaining = choice;
            for (uint64_t repeat = 0; repeat != repetitions; ++repeat) {
              const uint32_t value = remaining % step.values.size();
              remaining /= step.values.size();
              component.selections.push_back({stepIndex, value, 1});
              if (repeat)
                component.label += "=>";
              component.label += step.values[value].label;
            }
            components.push_back(std::move(component));
          }
        }
        std::vector<ConcreteSequence> expanded;
        expanded.reserve(sequences.size() * components.size());
        // IEEE 1800-2023 19.5.2 presents the leftmost transition item as
        // the fastest-varying component (7=>11, 8=>11, ..., 10=>12).
        for (const ConcreteSequence &component : components)
          for (const ConcreteSequence &prefix : sequences) {
            ConcreteSequence sequence = prefix;
            sequence.selections.insert(sequence.selections.end(),
                                       component.selections.begin(),
                                       component.selections.end());
            const uint64_t separator = sequence.label.empty() ? 0 : 2;
            if (component.label.size() > ParseLimits{}.maxStringBytes ||
                sequence.label.size() + separator >
                    ParseLimits{}.maxStringBytes - component.label.size())
              return TALOS_RT_OUT_OF_RESOURCES;
            if (separator)
              sequence.label += "=>";
            sequence.label += component.label;
            expanded.push_back(std::move(sequence));
          }
        sequences = std::move(expanded);
      }
      sequences.erase(
          std::remove_if(
              sequences.begin(), sequences.end(),
              [&](const ConcreteSequence &sequence) {
                TransitionKey key;
                for (const ConcreteSelection &selection : sequence.selections) {
                  const std::string &value = concreteSteps[selection.step]
                                                 .values[selection.value]
                                                 .label;
                  if (key.empty() || key.back().first != value)
                    key.emplace_back(value, 0);
                  key.back().second += selection.repetitions;
                }
                return !emittedTransitions.insert(std::move(key)).second;
              }),
          sequences.end());

      const uint32_t firstAlternative =
          static_cast<uint32_t>(resolvedTransitionAlternativeRows.size());
      for (uint32_t expansionOrdinal = 0; expansionOrdinal != sequences.size();
           ++expansionOrdinal) {
        const ConcreteSequence &sequence = sequences[expansionOrdinal];
        const uint32_t binOrdinal = binExpansionOrdinal++;
        uint64_t binID = resolvedFunctionalID("functional.resolved.bin", typeID,
                                              bin->id, binOrdinal, binIDs);
        if (!binID)
          return TALOS_RT_INVALID_DESIGN;
        binIDs.insert(binID);
        if (sequence.label.size() > ParseLimits{}.maxStringBytes - 2)
          return TALOS_RT_OUT_OF_RESOURCES;
        const std::string suffix = "[" + sequence.label + "]";
        if (bin->name.size() > ParseLimits{}.maxStringBytes - suffix.size() ||
            bin->hierarchy.size() >
                ParseLimits{}.maxStringBytes - suffix.size())
          return TALOS_RT_OUT_OF_RESOURCES;
        resolvedBinRows.push_back({typeID,
                                   {},
                                   binID,
                                   bin->id,
                                   item->second,
                                   bin->name + suffix,
                                   bin->kind,
                                   bin->flags,
                                   nextResolvedBinOrdinal[item->second]++,
                                   binOrdinal,
                                   effectiveAtLeast(item->second),
                                   bin->hierarchy + suffix});
        resolvedPlanRows.push_back({typeID,
                                    {},
                                    binID,
                                    0,
                                    plan->iffExpression,
                                    0,
                                    0,
                                    FunctionalBinArrayMode::Unsized,
                                    FunctionalBinDistributionKind::PerValue,
                                    plan->flags});

        uint64_t alternativeID =
            resolvedFunctionalID("functional.resolved.transition-alternative",
                                 typeID, binID, 0, transitionAlternativeIDs);
        if (!alternativeID)
          return TALOS_RT_INVALID_DESIGN;
        transitionAlternativeIDs.insert(alternativeID);
        const uint32_t firstStep =
            static_cast<uint32_t>(resolvedTransitionStepRows.size());
        for (uint32_t stepOrdinal = 0;
             stepOrdinal != sequence.selections.size(); ++stepOrdinal) {
          const ConcreteSelection &selection = sequence.selections[stepOrdinal];
          const ConcreteStep &step = concreteSteps[selection.step];
          // The repetitions of one item share its template set, so only their
          // position in the transition tells them apart.
          bool unrolled = sequence.selections.size() != concreteSteps.size();
          uint64_t setID =
              unrolled
                  ? resolvedFunctionalID(
                        "functional.resolved.transition-repetition-value-set",
                        typeID, alternativeID, stepOrdinal, valueSetIDs)
                  : resolvedFunctionalID(
                        "functional.resolved.transition-value-set", typeID,
                        step.templateSet->id, binOrdinal, valueSetIDs);
          if (!setID)
            return TALOS_RT_INVALID_DESIGN;
          valueSetIDs.insert(setID);
          PendingSet base;
          base.set = {typeID,
                      {},
                      0,
                      step.templateSet->id,
                      item->second,
                      0,
                      0,
                      step.templateSet->bitWidth,
                      step.templateSet->kind,
                      0,
                      step.templateSet->signedness,
                      binID,
                      0,
                      0,
                      stepOrdinal,
                      ResolvedFunctionalValueSetRole::TransitionStep};
          pendingSets.push_back(packPendingSet(
              base, {step.values[selection.value].atom}, setID, binID, 0));
          resolvedTransitionStepRows.push_back({typeID,
                                                {},
                                                binID,
                                                alternativeID,
                                                setID,
                                                selection.repetitions,
                                                selection.repetitions,
                                                stepOrdinal,
                                                0});
        }
        resolvedTransitionAlternativeRows.push_back(
            {typeID,
             {},
             alternativeID,
             binID,
             alternativeOrdinal,
             expansionOrdinal,
             firstStep,
             static_cast<uint32_t>(sequence.selections.size()),
             0,
             0});
      }
      resolvedTransitionExpansionGroupRows.push_back(
          {typeID,
           {},
           item->second,
           bin->id,
           alternativeOrdinal,
           firstAlternative,
           static_cast<uint32_t>(sequences.size()),
           0,
           sequences.size()});
    }
    for (uint32_t index = firstPlan; index != resolvedPlanRows.size(); ++index)
      resolvedPlanRows[index].arrayCardinality = binExpansionOrdinal;
    resolvedGroupRows.push_back({typeID,
                                 {},
                                 item->second,
                                 bin->id,
                                 firstBin,
                                 binExpansionOrdinal,
                                 binExpansionOrdinal,
                                 FunctionalBinArrayMode::Unsized,
                                 FunctionalBinDistributionKind::PerValue,
                                 plan->flags,
                                 bin->kind});
    return TALOS_RT_OK;
  }

  uint64_t binID = resolvedFunctionalID("functional.resolved.bin", typeID,
                                        bin->id, 0, binIDs);
  if (!binID)
    return TALOS_RT_INVALID_DESIGN;
  binIDs.insert(binID);
  const uint32_t firstBin = static_cast<uint32_t>(resolvedBinRows.size());
  resolvedBinRows.push_back({typeID,
                             {},
                             binID,
                             bin->id,
                             item->second,
                             bin->name,
                             bin->kind,
                             bin->flags,
                             nextResolvedBinOrdinal[item->second]++,
                             0,
                             effectiveAtLeast(item->second),
                             bin->hierarchy});
  resolvedPlanRows.push_back({typeID,
                              {},
                              binID,
                              0,
                              plan->iffExpression,
                              0,
                              0,
                              FunctionalBinArrayMode::Scalar,
                              FunctionalBinDistributionKind::None,
                              plan->flags});
  resolvedGroupRows.push_back({typeID,
                               {},
                               item->second,
                               bin->id,
                               firstBin,
                               1,
                               0,
                               FunctionalBinArrayMode::Scalar,
                               FunctionalBinDistributionKind::None,
                               plan->flags,
                               bin->kind});

  if (defaultSequence)
    return TALOS_RT_OK;

  uint32_t resolvedAlternativeOrdinal = 0;
  for (uint32_t alternativeOrdinal = 0;
       alternativeOrdinal != program->alternativeCount; ++alternativeOrdinal) {
    const TransitionAlternative &templateAlternative =
        schema.transitionAlternatives[program->firstAlternative +
                                      alternativeOrdinal];
    if (templateAlternative.bin != bin->id ||
        templateAlternative.ordinal != alternativeOrdinal ||
        !templateAlternative.stepCount ||
        uint64_t{templateAlternative.firstStep} +
                templateAlternative.stepCount >
            schema.transitionSteps.size())
      return TALOS_RT_INVALID_DESIGN;
    uint64_t alternativeID = resolvedFunctionalID(
        "functional.resolved.transition-alternative", typeID, bin->id,
        alternativeOrdinal, transitionAlternativeIDs);
    if (!alternativeID)
      return TALOS_RT_INVALID_DESIGN;
    transitionAlternativeIDs.insert(alternativeID);
    const uint32_t firstStep =
        static_cast<uint32_t>(resolvedTransitionStepRows.size());
    std::vector<PendingSet> alternativeSets;
    std::vector<ResolvedTransitionStep> alternativeSteps;
    bool alternativeSurvives = true;
    for (uint32_t stepOrdinal = 0; stepOrdinal != templateAlternative.stepCount;
         ++stepOrdinal) {
      const TransitionStep &templateStep =
          schema.transitionSteps[templateAlternative.firstStep + stepOrdinal];
      const bool once =
          templateStep.repetition == TransitionRepetitionKind::Once;
      const bool consecutive =
          templateStep.repetition == TransitionRepetitionKind::Consecutive;
      const bool gotoRepetition =
          templateStep.repetition == TransitionRepetitionKind::Goto;
      const bool nonconsecutive =
          templateStep.repetition == TransitionRepetitionKind::Nonconsecutive;
      uint64_t lowerBound = 1;
      uint64_t upperBound = 1;
      bool positive = true;
      if (templateStep.bin != bin->id ||
          templateStep.alternativeOrdinal != alternativeOrdinal ||
          templateStep.ordinal != stepOrdinal ||
          (!once && !consecutive && !gotoRepetition && !nonconsecutive) ||
          !resolveTransitionBounds(templateStep, lowerBound, upperBound,
                                   positive))
        return TALOS_RT_INVALID_DESIGN;
      if (!positive)
        return reportTransitionRepetition(*bin);
      const auto *set = lookup(valueSets, templateStep.valueSet);
      if (!set || set->kind != FunctionalValueSetKind::Integral ||
          set->setExpression || !set->atomCount ||
          (set->flags & ~FunctionalValueSetNeedsResolution))
        return TALOS_RT_INVALID_DESIGN;
      uint64_t resolvedSetID =
          resolvedFunctionalID("functional.resolved.transition-value-set",
                               typeID, set->id, 0, valueSetIDs);
      if (!resolvedSetID)
        return TALOS_RT_INVALID_DESIGN;
      valueSetIDs.insert(resolvedSetID);
      PendingSet base;
      base.set = {typeID,
                  {},
                  resolvedSetID,
                  set->id,
                  item->second,
                  0,
                  0,
                  set->bitWidth,
                  set->kind,
                  0,
                  set->signedness,
                  binID,
                  0,
                  resolvedAlternativeOrdinal,
                  stepOrdinal,
                  ResolvedFunctionalValueSetRole::TransitionStep};
      std::vector<PendingAtom> resolvedAtoms;
      for (uint32_t atomIndex = 0; atomIndex != set->atomCount; ++atomIndex) {
        const FunctionalValueAtom &atom =
            schema.functionalValueAtoms[set->firstAtom + atomIndex];
        talos_rt_status status = resolveTransitionAtom(
            atom, *set, (bin->flags & FunctionalBinWildcard) != 0,
            resolvedAtoms);
        if (status != TALOS_RT_OK)
          return status;
      }
      if (resolvedAtoms.empty()) {
        alternativeSurvives = false;
        break;
      }
      PendingSet pending = packPendingSet(base, resolvedAtoms, resolvedSetID,
                                          binID, resolvedAlternativeOrdinal);
      alternativeSets.push_back(std::move(pending));
      // The bounds can depend on constructor arguments, so enforce this while
      // resolving each instance as well as in database validation.
      if (templateAlternative.stepCount == 1 &&
          hasLengthZeroTransition(templateStep.repetition, lowerBound,
                                  upperBound))
        return reportLengthZeroTransition(*bin);
      alternativeSteps.push_back({typeID,
                                  {},
                                  binID,
                                  alternativeID,
                                  resolvedSetID,
                                  lowerBound,
                                  upperBound,
                                  stepOrdinal,
                                  0});
    }
    const uint32_t firstAlternative =
        static_cast<uint32_t>(resolvedTransitionAlternativeRows.size());
    if (!alternativeSurvives) {
      resolvedTransitionExpansionGroupRows.push_back({typeID,
                                                      {},
                                                      item->second,
                                                      bin->id,
                                                      alternativeOrdinal,
                                                      firstAlternative,
                                                      0,
                                                      0,
                                                      0});
      continue;
    }
    pendingSets.insert(pendingSets.end(),
                       std::make_move_iterator(alternativeSets.begin()),
                       std::make_move_iterator(alternativeSets.end()));
    resolvedTransitionStepRows.insert(resolvedTransitionStepRows.end(),
                                      alternativeSteps.begin(),
                                      alternativeSteps.end());
    resolvedTransitionAlternativeRows.push_back({typeID,
                                                 {},
                                                 alternativeID,
                                                 binID,
                                                 alternativeOrdinal,
                                                 0,
                                                 firstStep,
                                                 templateAlternative.stepCount,
                                                 resolvedAlternativeOrdinal,
                                                 0});
    resolvedTransitionExpansionGroupRows.push_back({typeID,
                                                    {},
                                                    item->second,
                                                    bin->id,
                                                    alternativeOrdinal,
                                                    firstAlternative,
                                                    1,
                                                    0,
                                                    1});
    ++resolvedAlternativeOrdinal;
  }
  if (!resolvedAlternativeOrdinal)
    resolvedBinRows[firstBin].flags |= FunctionalBinEmpty;
  return TALOS_RT_OK;
}

talos_rt_status FunctionalTypeResolver::resolveDefaultArrays() {
  using namespace talos::coverage;
  // Resolve each default-array domain from its owner's sets, without scanning
  // unrelated bins or sets. Numeric positions survive appending more rows.
  IndexMap<uint64_t, uint32_t> resolvedBinFlags;
  for (const auto &bin : resolvedBinRows)
    resolvedBinFlags.emplace(bin.id, bin.flags);
  std::vector<std::vector<size_t>> associatedSets(resolvedItemRows.size());
  for (size_t index = 0; index != pendingSets.size(); ++index) {
    const auto &set = pendingSets[index].set;
    auto owner = resolvedBinFlags.find(set.ownerBin);
    auto item = resolvedItemPositions.find(set.item);
    if (owner != resolvedBinFlags.end() &&
        !(owner->second & FunctionalBinDefault) &&
        set.kind == FunctionalValueSetKind::Integral &&
        item != resolvedItemPositions.end())
      associatedSets[item->second].push_back(index);
  }
  std::vector<std::optional<std::vector<FunctionalMagnitude>>> defaultDomains(
      resolvedItemRows.size());
  for (const PendingDefaultArray &pendingDefault : pendingDefaultArrays) {
    auto position = resolvedItemPositions.find(pendingDefault.item);
    const ResolvedFunctionalItem *resolvedItem =
        position == resolvedItemPositions.end()
            ? nullptr
            : &resolvedItemRows[position->second];
    const FunctionalExpression *sampleExpression =
        resolvedItem ? lookup(coverpointSamples, resolvedItem->templateItem)
                     : nullptr;
    if (!resolvedItem || !sampleExpression ||
        isRealResultKind(sampleExpression->resultKind) ||
        !sampleExpression->bitWidth ||
        (sampleExpression->signedness != CoverageSignedness::Signed &&
         sampleExpression->signedness != CoverageSignedness::Unsigned))
      return TALOS_RT_INVALID_DESIGN;

    const uint32_t bitWidth = sampleExpression->bitWidth;
    const uint32_t limbCount = functionalLimbCount(bitWidth);
    const auto signedness = sampleExpression->signedness;
    auto &domain = defaultDomains[position->second];
    if (!domain) {
      std::vector<IntegralCoverageShape> associatedShapes;
      for (size_t setIndex : associatedSets[position->second]) {
        const PendingSet &set = pendingSets[setIndex];
        if (set.set.bitWidth != bitWidth || set.set.signedness != signedness)
          continue;
        for (const auto &atom : set.atoms) {
          if (atom.limbCount != limbCount ||
              atom.firstLimb > set.limbs.size() ||
              limbCount > set.limbs.size() - atom.firstLimb)
            return TALOS_RT_INVALID_DESIGN;
          IntegralCoverageShape shape;
          shape.interval = atom.kind == FunctionalValueAtomKind::IntegralRange;
          if (!shape.interval &&
              atom.kind != FunctionalValueAtomKind::IntegralValue)
            continue;
          if (shape.interval) {
            shape.low.resize(limbCount);
            shape.high.resize(limbCount);
          } else {
            shape.value.resize(limbCount);
            shape.wildcard.resize(limbCount);
          }
          bool coversKnownValues = true;
          for (uint32_t ordinal = 0; ordinal != limbCount; ++ordinal) {
            const auto &limb = set.limbs[atom.firstLimb + ordinal];
            uint64_t valid = ordinal + 1 == limbCount && bitWidth % 64
                                 ? lowBitsMask(bitWidth % 64)
                                 : UINT64_MAX;
            if (shape.interval) {
              if ((limb.lowBval | limb.highBval | limb.wildcardMask) & valid) {
                coversKnownValues = false;
                break;
              }
              shape.low[ordinal] = limb.lowAval & valid;
              shape.high[ordinal] = limb.highAval & valid;
            } else {
              if (limb.lowBval & ~limb.wildcardMask & valid) {
                coversKnownValues = false;
                break;
              }
              shape.wildcard[ordinal] = limb.wildcardMask & valid;
              shape.value[ordinal] = limb.lowAval & ~limb.wildcardMask & valid;
            }
          }
          if (!coversKnownValues)
            continue;
          if (signedness == CoverageSignedness::Signed) {
            const uint32_t signBit = bitWidth - 1;
            const uint32_t signLimb = signBit / 64;
            const uint64_t signMask = uint64_t{1} << (signBit % 64);
            if (shape.interval) {
              shape.low[signLimb] ^= signMask;
              shape.high[signLimb] ^= signMask;
            } else {
              shape.value[signLimb] ^= signMask;
              shape.value[signLimb] &= ~shape.wildcard[signLimb];
            }
          }
          associatedShapes.push_back(std::move(shape));
        }
      }

      struct MissingBlock {
        FunctionalMagnitude prefix;
        int64_t remainingBit = -1;
      };
      struct SearchFrame {
        FunctionalMagnitude prefix;
        int64_t remainingBit = -1;
        std::vector<size_t> candidates;
      };
      std::vector<MissingBlock> missingBlocks;
      FunctionalMagnitude missingCardinality;
      SearchFrame root;
      root.prefix.resize(limbCount);
      root.remainingBit = static_cast<int64_t>(bitWidth) - 1;
      root.candidates.resize(associatedShapes.size());
      for (size_t index = 0; index != associatedShapes.size(); ++index)
        root.candidates[index] = index;
      std::vector<SearchFrame> search;
      search.push_back(std::move(root));
      while (!search.empty()) {
        SearchFrame frame = std::move(search.back());
        search.pop_back();
        std::vector<size_t> intersecting;
        intersecting.reserve(frame.candidates.size());
        bool associated = false;
        for (size_t index : frame.candidates) {
          const IntegralCoverageShape &shape = associatedShapes[index];
          if (!coverageShapeIntersectsPrefix(shape, frame.prefix,
                                             frame.remainingBit, bitWidth))
            continue;
          if (coverageShapeContainsPrefix(shape, frame.prefix,
                                          frame.remainingBit, bitWidth)) {
            associated = true;
            break;
          }
          intersecting.push_back(index);
        }
        if (associated)
          continue;
        if (intersecting.empty() || frame.remainingBit < 0) {
          FunctionalMagnitude blockCardinality =
              frame.remainingBit < 0
                  ? FunctionalMagnitude{1}
                  : functionalPowerOfTwoMagnitude(
                        static_cast<uint32_t>(frame.remainingBit) + 1);
          missingCardinality =
              addFunctionalMagnitudes(missingCardinality, blockCardinality);
          if (!functionalMagnitudeFitsU32(missingCardinality) ||
              functionalMagnitudeAsU32(missingCardinality) > binRecordLimit)
            return TALOS_RT_OUT_OF_RESOURCES;
          missingBlocks.push_back(
              {std::move(frame.prefix), frame.remainingBit});
          continue;
        }
        SearchFrame one{frame.prefix, frame.remainingBit - 1, intersecting};
        setCubeBit(one.prefix, static_cast<uint32_t>(frame.remainingBit), true);
        search.push_back(std::move(one));
        search.push_back({std::move(frame.prefix), frame.remainingBit - 1,
                          std::move(intersecting)});
      }

      std::vector<FunctionalMagnitude> values;
      values.reserve(functionalMagnitudeAsU32(missingCardinality));
      for (const MissingBlock &block : missingBlocks) {
        FunctionalMagnitude blockCardinality =
            block.remainingBit < 0
                ? FunctionalMagnitude{1}
                : functionalPowerOfTwoMagnitude(
                      static_cast<uint32_t>(block.remainingBit) + 1);
        const uint32_t count = functionalMagnitudeAsU32(blockCardinality);
        for (uint32_t offset = 0; offset != count; ++offset) {
          FunctionalMagnitude value = addFunctionalMagnitudes(
              block.prefix, FunctionalMagnitude{offset});
          value.resize(limbCount);
          if (signedness == CoverageSignedness::Signed)
            toggleFunctionalSignBias(value, bitWidth);
          values.push_back(std::move(value));
        }
      }
      domain = std::move(values);
    }
    const auto &values = *domain;
    const uint32_t cardinality = static_cast<uint32_t>(values.size());
    if (resolvedBinRows.size() > binRecordLimit ||
        cardinality > binRecordLimit - resolvedBinRows.size())
      return TALOS_RT_OUT_OF_RESOURCES;
    auto &group = resolvedGroupRows[pendingDefault.groupIndex];
    group.firstBin = static_cast<uint32_t>(resolvedBinRows.size());
    group.binCount = cardinality;
    group.arrayCardinality = cardinality;
    PendingSet base;
    base.set = {typeID,
                {},
                0,
                0,
                pendingDefault.item,
                0,
                0,
                bitWidth,
                FunctionalValueSetKind::Integral,
                0,
                signedness,
                0,
                0,
                0,
                0,
                ResolvedFunctionalValueSetRole::StateBin};
    for (uint32_t expansion = 0; expansion != cardinality; ++expansion) {
      uint64_t binID = pendingDefault.firstBinID;
      if (expansion) {
        binID = resolvedFunctionalID("functional.resolved.bin", typeID,
                                     pendingDefault.bin->id, expansion, binIDs);
        if (!binID)
          return TALOS_RT_INVALID_DESIGN;
        binIDs.insert(binID);
      }
      uint64_t setID =
          resolvedFunctionalID("functional.resolved.value-set", typeID,
                               pendingDefault.bin->id, expansion, valueSetIDs);
      if (!setID)
        return TALOS_RT_INVALID_DESIGN;
      valueSetIDs.insert(setID);

      PendingAtom atom;
      atom.atom.kind = FunctionalValueAtomKind::IntegralValue;
      atom.atom.flags =
          FunctionalValueAtomLowerInclusive | FunctionalValueAtomUpperInclusive;
      atom.atom.limbCount = limbCount;
      for (uint32_t ordinal = 0; ordinal != limbCount; ++ordinal)
        atom.limbs.push_back({0, 0, ordinal, values[expansion][ordinal], 0,
                              values[expansion][ordinal], 0, 0});
      pendingSets.push_back(
          packPendingSet(base, {atom}, setID, binID, expansion));

      FunctionalInteger integer =
          functionalIntegerFromBits(values[expansion], bitWidth, signedness);
      std::string label = functionalMagnitudeDecimal(integer.magnitude);
      if (integer.negative)
        label.insert(label.begin(), '-');
      std::string name = pendingDefault.bin->name + "[" + label + "]";
      std::string hierarchy = pendingDefault.bin->hierarchy + "[" + label + "]";
      resolvedBinRows.push_back({typeID,
                                 {},
                                 binID,
                                 pendingDefault.bin->id,
                                 pendingDefault.item,
                                 std::move(name),
                                 pendingDefault.bin->kind,
                                 pendingDefault.bin->flags,
                                 expansion,
                                 expansion,
                                 effectiveAtLeast(pendingDefault.item),
                                 std::move(hierarchy)});
      resolvedPlanRows.push_back({typeID,
                                  {},
                                  binID,
                                  setID,
                                  pendingDefault.plan->iffExpression,
                                  0,
                                  cardinality,
                                  FunctionalBinArrayMode::Unsized,
                                  FunctionalBinDistributionKind::PerValue,
                                  pendingDefault.plan->flags});
    }
  }
  return TALOS_RT_OK;
}

talos_rt_status FunctionalTypeResolver::addAutomaticBins() {
  using namespace talos::coverage;
  // A coverpoint with no user-defined ordinary bin receives the default set
  // of automatic integral bins (IEEE 1800-2023 19.5.3). Ignore and illegal
  // bins do not suppress creation; they are applied to the uniformly
  // partitioned bins after distribution.
  for (const ResolvedFunctionalItem &resolvedItem : resolvedItemRows) {
    if (resolvedItem.kind != FunctionalItemKind::Coverpoint)
      continue;
    if (suppressAutomaticBins.count(resolvedItem.templateItem))
      continue;

    const FunctionalExpression *sampleExpression =
        lookup(coverpointSamples, resolvedItem.templateItem);
    if (!sampleExpression || !sampleExpression->bitWidth ||
        sampleExpression->resultKind !=
            FunctionalExpressionResultKind::Integral ||
        (sampleExpression->signedness != CoverageSignedness::Signed &&
         sampleExpression->signedness != CoverageSignedness::Unsigned))
      return TALOS_RT_INVALID_DESIGN;

    const uint32_t bitWidth = sampleExpression->bitWidth;
    const uint32_t limbCount = functionalLimbCount(bitWidth);
    const CoverageSignedness signedness = sampleExpression->signedness;
    const uint64_t autoBinMax = effectiveAutoBinMax(resolvedItem.id);
    const uint64_t binCount64 =
        bitWidth < 32 ? std::min(uint64_t{1} << bitWidth, autoBinMax)
                      : autoBinMax;
    if (binCount64 > binRecordLimit)
      return TALOS_RT_OUT_OF_RESOURCES;
    const uint32_t binCount = static_cast<uint32_t>(binCount64);

    if (resolvedBinRows.size() > binRecordLimit ||
        binCount > binRecordLimit - resolvedBinRows.size())
      return TALOS_RT_OUT_OF_RESOURCES;
    const uint32_t firstBin = static_cast<uint32_t>(resolvedBinRows.size());
    if (!binCount) {
      resolvedGroupRows.push_back({typeID,
                                   {},
                                   resolvedItem.id,
                                   0,
                                   firstBin,
                                   0,
                                   0,
                                   FunctionalBinArrayMode::Fixed,
                                   FunctionalBinDistributionKind::Uniform,
                                   0,
                                   FunctionalBinKind::State});
      continue;
    }
    FunctionalMagnitude domain = functionalPowerOfTwoMagnitude(bitWidth);
    uint32_t remainder = 0;
    FunctionalMagnitude uniformWidth =
        divideFunctionalMagnitude(domain, binCount, remainder);
    FunctionalMagnitude current;

    auto label = [](const FunctionalInteger &value) {
      std::string result = functionalMagnitudeDecimal(value.magnitude);
      if (value.negative)
        result.insert(result.begin(), '-');
      return result;
    };
    for (uint32_t expansion = 0; expansion != binCount; ++expansion) {
      FunctionalMagnitude binWidth = uniformWidth;
      if (expansion + 1 == binCount && remainder)
        binWidth = addFunctionalMagnitudes(
            binWidth, FunctionalMagnitude{static_cast<uint64_t>(remainder)});
      FunctionalMagnitude orderedLow = current;
      FunctionalMagnitude orderedHigh = addFunctionalMagnitudes(
          orderedLow,
          subtractFunctionalMagnitudes(binWidth, FunctionalMagnitude{1}));
      current = addFunctionalMagnitudes(current, binWidth);
      orderedLow.resize(limbCount);
      orderedHigh.resize(limbCount);
      FunctionalMagnitude encodedLow = orderedLow;
      FunctionalMagnitude encodedHigh = orderedHigh;
      if (signedness == CoverageSignedness::Signed) {
        toggleFunctionalSignBias(encodedLow, bitWidth);
        toggleFunctionalSignBias(encodedHigh, bitWidth);
      }

      uint64_t binID =
          resolvedFunctionalID("functional.resolved.automatic-bin", typeID,
                               resolvedItem.templateItem, expansion, binIDs);
      uint64_t setID = resolvedFunctionalID(
          "functional.resolved.automatic-value-set", typeID,
          resolvedItem.templateItem, expansion, valueSetIDs);
      if (!binID || !setID)
        return TALOS_RT_INVALID_DESIGN;
      binIDs.insert(binID);
      valueSetIDs.insert(setID);

      FunctionalInteger low =
          functionalIntegerFromBits(encodedLow, bitWidth, signedness);
      FunctionalInteger high =
          functionalIntegerFromBits(encodedHigh, bitWidth, signedness);
      std::string binLabel = label(low);
      if (compareMagnitude(orderedLow, orderedHigh) != 0)
        binLabel += ":" + label(high);
      std::string name = "auto[" + binLabel + "]";
      std::string hierarchy = resolvedItem.hierarchy + "." + name;
      resolvedBinRows.push_back({typeID,
                                 {},
                                 binID,
                                 0,
                                 resolvedItem.id,
                                 std::move(name),
                                 FunctionalBinKind::State,
                                 FunctionalBinAutomatic,
                                 nextResolvedBinOrdinal[resolvedItem.id]++,
                                 expansion,
                                 effectiveAtLeast(resolvedItem.id),
                                 std::move(hierarchy)});

      PendingSet base;
      base.set = {typeID,
                  {},
                  0,
                  0,
                  resolvedItem.id,
                  0,
                  0,
                  bitWidth,
                  FunctionalValueSetKind::Integral,
                  0,
                  signedness,
                  0,
                  0,
                  0,
                  0,
                  ResolvedFunctionalValueSetRole::StateBin};
      PendingAtom atom;
      atom.atom.kind = compareMagnitude(orderedLow, orderedHigh) == 0
                           ? FunctionalValueAtomKind::IntegralValue
                           : FunctionalValueAtomKind::IntegralRange;
      atom.atom.flags =
          FunctionalValueAtomLowerInclusive | FunctionalValueAtomUpperInclusive;
      atom.atom.limbCount = limbCount;
      for (uint32_t ordinal = 0; ordinal != limbCount; ++ordinal)
        atom.limbs.push_back({0, 0, ordinal, encodedLow[ordinal], 0,
                              encodedHigh[ordinal], 0, 0});
      pendingSets.push_back(
          packPendingSet(base, {atom}, setID, binID, expansion));
      resolvedPlanRows.push_back({typeID,
                                  {},
                                  binID,
                                  setID,
                                  0,
                                  0,
                                  binCount,
                                  FunctionalBinArrayMode::Fixed,
                                  FunctionalBinDistributionKind::Uniform,
                                  0});
    }
    resolvedGroupRows.push_back({typeID,
                                 {},
                                 resolvedItem.id,
                                 0,
                                 firstBin,
                                 binCount,
                                 binCount,
                                 FunctionalBinArrayMode::Fixed,
                                 FunctionalBinDistributionKind::Uniform,
                                 0,
                                 FunctionalBinKind::State});
  }
  return TALOS_RT_OK;
}
