//===- CoverageFunctionalCrosses.cpp - Functional coverage crosses --------===//
//
// FunctionalTypeResolver's crosses: cross selector bindings and tuple sets,
// and the resolved crosses.
//
//===----------------------------------------------------------------------===//

#include "CoverageFunctionalTypeResolver.h"

using namespace talos::runtime::coverage;

talos_rt_status FunctionalTypeResolver::resolveCrossSelectors() {
  using namespace talos::coverage;
  struct PendingTupleSet {
    ResolvedFunctionalTupleSet set;
    std::vector<ResolvedFunctionalTuple> tuples;
    std::vector<ResolvedFunctionalTupleComponent> components;
  };
  std::vector<PendingTupleSet> pendingTupleSets;
  std::unordered_set<uint64_t> tupleSetIDs;
  std::unordered_set<uint64_t> tupleIDs;
  for (const auto &set : schema.functionalTupleSets)
    tupleSetIDs.insert(set.id);
  for (const auto &tuple : schema.functionalTupleSetTuples)
    tupleIDs.insert(tuple.id);

  auto captureSelectorInteger =
      [&](uint64_t selector, uint64_t cross, uint32_t ordinal,
          const FunctionalExpression &descriptor,
          const talos_rt_functional_value_v1 &value,
          ResolvedFunctionalValueSetRole role) -> talos_rt_status {
    if (!descriptor.bitWidth || value.bit_width != descriptor.bitWidth ||
        !value.value ||
        (value.kind != TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL &&
         value.kind != TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE))
      return TALOS_RT_INVALID_DESIGN;
    uint64_t id = resolvedFunctionalID(
        role == ResolvedFunctionalValueSetRole::MatchesCount
            ? "functional.resolved.matches-count"
            : "functional.resolved.predicate-value",
        typeID, selector, ordinal, valueSetIDs);
    if (!id)
      return TALOS_RT_INVALID_DESIGN;
    valueSetIDs.insert(id);
    PendingSet pending;
    pending.set.type = typeID;
    pending.set.id = id;
    pending.set.item = cross;
    pending.set.atomCount = 1;
    pending.set.bitWidth = descriptor.bitWidth;
    pending.set.kind = FunctionalValueSetKind::Integral;
    pending.set.signedness = descriptor.signedness;
    pending.set.ownerSelector = selector;
    pending.set.ownerOrdinal = ordinal;
    pending.set.role = role;
    uint32_t limbCount = (uint64_t{descriptor.bitWidth} + 63) / 64;
    const auto *aval = static_cast<const uint8_t *>(value.value);
    const auto *bval = static_cast<const uint8_t *>(value.unknown);
    for (uint32_t limb = 0; limb != limbCount; ++limb) {
      uint64_t a = 0, b = 0;
      for (uint32_t byte = 0;
           byte != 8 && uint64_t{limb} * 8 + byte < value.value_size; ++byte) {
        uint64_t offset = uint64_t{limb} * 8 + byte;
        a |= uint64_t{aval[offset]} << (byte * 8);
        if (bval)
          b |= uint64_t{bval[offset]} << (byte * 8);
      }
      // Simulation transports (aval ^ bval, bval); literal snapshots use
      // IEEE A/B planes, including the distinction between X and Z.
      a ^= b;
      if (limb + 1 == limbCount && descriptor.bitWidth % 64) {
        a &= lowBitsMask(descriptor.bitWidth % 64);
        b &= lowBitsMask(descriptor.bitWidth % 64);
      }
      pending.limbs.push_back({id, 0, limb, a, b, a, b, 0});
    }
    pending.atoms.push_back({id, 0, 0, 0, limbCount, 0,
                             FunctionalValueAtomKind::IntegralValue,
                             FunctionalValueAtomLowerInclusive |
                                 FunctionalValueAtomUpperInclusive});
    pendingSets.push_back(std::move(pending));
    return TALOS_RT_OK;
  };

  const auto programsBySelector =
      detail::groupRecords(schema.crossPredicateNodes,
                           [](const auto &node) { return node.selector; });
  for (const CrossSelectorNode &node : schema.crossSelectorNodes) {
    auto resolvedCross = resolvedItems.find(node.cross);
    if (resolvedCross == resolvedItems.end())
      continue;
    if (prepared && node.withExpression &&
        !(node.flags & CrossSelectorScalarWith))
      continue;
    if (node.tupleSet || (node.kind == CrossSelectorKind::Set) !=
                             (node.constructionExpression != 0))
      return TALOS_RT_INVALID_DESIGN;
    if (!node.withExpression && (node.kind == CrossSelectorKind::Not ||
                                 node.kind == CrossSelectorKind::And ||
                                 node.kind == CrossSelectorKind::Or ||
                                 node.kind == CrossSelectorKind::AllTuples))
      continue;
    auto resolvedTarget = resolvedItems.find(node.target);
    if ((node.kind == CrossSelectorKind::Binsof &&
         resolvedTarget == resolvedItems.end()) ||
        (node.kind != CrossSelectorKind::Binsof &&
         (node.target || node.bin || node.valueSet)))
      return TALOS_RT_INVALID_DESIGN;
    if (node.bin) {
      auto targetBin = std::find_if(
          schema.functionalBins.begin(), schema.functionalBins.end(),
          [&](const FunctionalBin &candidate) {
            return candidate.id == node.bin && candidate.item == node.target;
          });
      if (targetBin == schema.functionalBins.end())
        return TALOS_RT_INVALID_DESIGN;
    }
    uint64_t resolvedSetID = 0;
    if (node.valueSet) {
      auto set = std::find_if(schema.functionalValueSets.begin(),
                              schema.functionalValueSets.end(),
                              [&](const FunctionalValueSet &entry) {
                                return entry.id == node.valueSet;
                              });
      if (set == schema.functionalValueSets.end() || set->item != node.target ||
          (set->kind != FunctionalValueSetKind::Integral &&
           set->kind != FunctionalValueSetKind::Real) ||
          !set->bitWidth || set->setExpression ||
          set->flags != FunctionalValueSetNeedsResolution ||
          uint64_t{set->firstAtom} + set->atomCount >
              schema.functionalValueAtoms.size())
        return TALOS_RT_INVALID_DESIGN;

      resolvedSetID =
          resolvedFunctionalID("functional.resolved.selector-value-set", typeID,
                               set->id, 0, valueSetIDs);
      if (!resolvedSetID)
        return TALOS_RT_INVALID_DESIGN;
      valueSetIDs.insert(resolvedSetID);
      PendingSet pending;
      pending.set = {typeID,
                     {},
                     resolvedSetID,
                     set->id,
                     resolvedTarget->second,
                     0,
                     0,
                     set->bitWidth,
                     set->kind,
                     0,
                     set->signedness,
                     0,
                     node.id,
                     0,
                     0,
                     ResolvedFunctionalValueSetRole::SelectorIntersection};
      const bool targetSigned = set->signedness == CoverageSignedness::Signed;
      const FunctionalInteger targetMinimum =
          targetSigned ? functionalPowerOfTwo(set->bitWidth - 1, true)
                       : FunctionalInteger{};
      const FunctionalInteger targetMaximum =
          functionalMaximum(set->bitWidth, targetSigned);
      const uint32_t limbCount = functionalLimbCount(set->bitWidth);
      for (uint32_t atomIndex = 0; atomIndex != set->atomCount; ++atomIndex) {
        const FunctionalValueAtom &atom =
            schema.functionalValueAtoms[set->firstAtom + atomIndex];
        if (atom.kind != FunctionalValueAtomKind::IntegralValue &&
            atom.kind != FunctionalValueAtomKind::IntegralRange &&
            atom.kind != FunctionalValueAtomKind::RealInterval)
          return TALOS_RT_INVALID_DESIGN;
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
                           : singleton ? low
                                       : expressionValue(atom.upperExpression);
        if ((!lowerUnbounded && !low) || (!upperUnbounded && !high))
          return TALOS_RT_INVALID_DESIGN;
        if (set->kind == FunctionalValueSetKind::Real) {
          if (atom.kind != FunctionalValueAtomKind::RealInterval)
            return TALOS_RT_INVALID_DESIGN;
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
            std::fputs(
                "warning: cross bin real intersect value contains X or Z "
                "and is ignored\n",
                stderr);
            continue;
          }
          if ((!lowerUnbounded && !std::isfinite(*lower)) ||
              (!upperUnbounded && !std::isfinite(*upper)))
            return TALOS_RT_INVALID_DESIGN;
          if (!lowerUnbounded && !upperUnbounded && *lower > *upper) {
            std::fputs("warning: cross bin real intersect range has reversed "
                       "bounds and is ignored\n",
                       stderr);
            continue;
          }
          const auto *sample = lookup(coverpointSamples, node.target);
          bool shortReal =
              sample &&
              sample->resultKind == FunctionalExpressionResultKind::ShortReal;
          if (shortReal && singleton &&
              (std::abs(*lower) > std::numeric_limits<float>::max() ||
               static_cast<double>(static_cast<float>(*lower)) != *lower)) {
            std::fputs("warning: cross bin real intersect value changes value "
                       "when converted to the effective coverpoint type and "
                       "is ignored\n",
                       stderr);
            continue;
          }
          uint64_t lowBits = 0, highBits = 0;
          std::memcpy(&lowBits, &*lower, sizeof(lowBits));
          std::memcpy(&highBits, &*upper, sizeof(highBits));
          pending.atoms.push_back(
              {resolvedSetID, lowBits, highBits, 0, 0,
               static_cast<uint32_t>(pending.atoms.size()), atom.kind,
               atom.flags & (FunctionalValueAtomLowerInclusive |
                             FunctionalValueAtomUpperInclusive |
                             FunctionalValueAtomLowerUnbounded |
                             FunctionalValueAtomUpperUnbounded |
                             FunctionalValueAtomRealRange)});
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
        FunctionalInteger originalLow = targetMinimum;
        FunctionalInteger originalHigh = targetMaximum;
        bool lowUnknown = false, highUnknown = false;
        if ((!lowerUnbounded &&
             (!low || !lowExpression ||
              !decodeFunctionalInteger(*low, lowExpression->signedness,
                                       originalLow, lowUnknown))) ||
            (!upperUnbounded &&
             (!high || !highExpression ||
              !decodeFunctionalInteger(*high, highExpression->signedness,
                                       originalHigh, highUnknown))))
          return TALOS_RT_INVALID_DESIGN;
        if (lowUnknown || highUnknown) {
          std::fputs("warning: cross bin intersect value contains X or Z and "
                     "is ignored\n",
                     stderr);
          continue;
        }
        if (atom.kind == FunctionalValueAtomKind::IntegralValue) {
          if (!functionalIntegerRepresentable(originalLow, set->bitWidth,
                                              set->signedness)) {
            std::fputs("warning: cross bin intersect value is outside the "
                       "effective coverpoint type and is ignored\n",
                       stderr);
            continue;
          }
          originalHigh = originalLow;
        } else {
          if (compareFunctionalInteger(originalLow, originalHigh) > 0) {
            std::fputs("warning: cross bin intersect range has reversed bounds "
                       "and is ignored\n",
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
            std::fputs("warning: cross bin intersect range is outside the "
                       "effective coverpoint type and is ignored\n",
                       stderr);
            continue;
          }
          originalLow = std::move(clippedLow);
          originalHigh = std::move(clippedHigh);
        }
        const uint32_t resolvedOrdinal = pending.atoms.size();
        const uint32_t firstLimb = pending.limbs.size();
        std::vector<uint64_t> lowLimbs =
            encodeFunctionalInteger(originalLow, set->bitWidth);
        std::vector<uint64_t> highLimbs =
            encodeFunctionalInteger(originalHigh, set->bitWidth);
        for (uint32_t limbIndex = 0; limbIndex != limbCount; ++limbIndex)
          pending.limbs.push_back({resolvedSetID, resolvedOrdinal, limbIndex,
                                   lowLimbs[limbIndex], 0, highLimbs[limbIndex],
                                   0, 0});
        pending.atoms.push_back(
            {resolvedSetID, 0, 0, firstLimb, limbCount, resolvedOrdinal,
             atom.kind,
             atom.flags & (FunctionalValueAtomLowerInclusive |
                           FunctionalValueAtomUpperInclusive)});
      }
      pending.set.atomCount = static_cast<uint32_t>(pending.atoms.size());
      pendingSets.push_back(std::move(pending));
    }

    uint64_t resolvedTupleSetID = 0;
    CrossMatchesPolicy resolvedMatchesPolicy = CrossMatchesPolicy::None;
    uint64_t resolvedMatchesCount = 0;
    uint32_t resolvedBindingFlags = 0;
    if (node.predicateRoot) {
      resolvedBindingFlags = ResolvedCrossSelectorSymbolicWith;
      resolvedMatchesPolicy = node.matchesPolicy;
      resolvedMatchesCount = node.matchesCount;
      for (const auto &operand :
           detail::lookupRows(programsBySelector, node.id)) {
        if (operand.kind != CrossPredicateKind::Value)
          continue;
        const auto *descriptor = expressionSchema(operand.expression);
        const auto *value = expressionValue(operand.expression);
        if (!descriptor || !value)
          return TALOS_RT_INVALID_DESIGN;
        talos_rt_status captured = captureSelectorInteger(
            node.id, resolvedCross->second, operand.ordinal, *descriptor,
            *value, ResolvedFunctionalValueSetRole::PredicateValue);
        if (captured != TALOS_RT_OK)
          return captured;
      }
    } else if (node.flags & CrossSelectorScalarWith) {
      const auto *predicate = expressionValue(node.withExpression);
      if (!predicate ||
          (predicate->kind != TALOS_RT_FUNCTIONAL_VALUE_INTEGRAL &&
           predicate->kind != TALOS_RT_FUNCTIONAL_VALUE_FOUR_STATE) ||
          predicate->bit_width != 1 || predicate->value_size != 1 ||
          !predicate->value)
        return TALOS_RT_INVALID_DESIGN;
      bool truth = (*static_cast<const uint8_t *>(predicate->value) & 1) &&
                   (!predicate->unknown ||
                    !(*static_cast<const uint8_t *>(predicate->unknown) & 1));
      resolvedBindingFlags = ResolvedCrossSelectorScalarWith |
                             (truth ? ResolvedCrossSelectorScalarTrue : 0);
      resolvedMatchesPolicy = node.matchesPolicy;
      resolvedMatchesCount = node.matchesCount;

    } else if (node.constructionExpression || node.withExpression) {
      const auto *staticPlan = lookup(templateCrossPlans, node.cross);
      const auto *construction =
          expressionValue(node.withExpression ? node.withExpression
                                              : node.constructionExpression);
      if (!staticPlan || !construction ||
          construction->kind != TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER ||
          uint64_t{staticPlan->firstTarget} + staticPlan->targetCount >
              schema.crossTargets.size())
        return TALOS_RT_INVALID_DESIGN;

      CoverageTupleQueueSnapshot snapshot;
      talos_rt_status snapshotStatus = talos_rt_coverage_tuple_queue_snapshot(
          context, construction->owner, staticPlan->tupleElementType,
          staticPlan->tupleProvenanceSpan,
          (staticPlan->tupleFlags & CrossTupleFourState) != 0,
          node.withExpression ? MaxFunctionalCrossWithCandidates
                              : ParseLimits{}.maxRecords,
          snapshot);
      if (snapshotStatus != TALOS_RT_OK)
        return snapshotStatus;

      struct TupleComponentValue {
        const CrossTarget *target = nullptr;
        uint64_t resolvedItem = 0;
        std::vector<uint64_t> aval;
        std::vector<uint64_t> bval;
        uint64_t realBits = 0;
      };
      struct TupleValue {
        std::vector<TupleComponentValue> components;
        std::vector<uint8_t> key;
      };
      std::vector<TupleValue> values;
      IndexSet<std::vector<uint8_t>> uniqueValues;
      std::vector<uint8_t> usedBits(snapshot.valueSize);
      auto bitAt = [](const uint8_t *bytes, uint64_t bit) {
        return (bytes[bit / 8] >> (bit % 8)) & 1;
      };
      auto setBit = [](std::vector<uint8_t> &bytes, uint64_t bit, bool value) {
        if (value)
          bytes[bit / 8] |= uint8_t{1} << (bit % 8);
      };
      for (uint32_t ordinal = 0; ordinal != staticPlan->targetCount;
           ++ordinal) {
        const CrossTarget &target =
            schema.crossTargets[staticPlan->firstTarget + ordinal];
        if (target.cross != node.cross || target.ordinal != ordinal)
          return TALOS_RT_INVALID_DESIGN;
        for (uint32_t bit = 0; bit != target.tupleBitWidth; ++bit)
          setBit(usedBits, target.tupleBitOffset + bit, true);
      }
      for (uint64_t tupleOrdinal = 0; tupleOrdinal != snapshot.count;
           ++tupleOrdinal) {
        const uint8_t *encoded =
            snapshot.value.data() + tupleOrdinal * snapshot.valueSize;
        const uint8_t *unknown =
            snapshot.fourState
                ? snapshot.unknown.data() + tupleOrdinal * snapshot.valueSize
                : nullptr;
        for (uint64_t byte = 0; byte != snapshot.valueSize; ++byte)
          if ((encoded[byte] & ~usedBits[byte]) ||
              (unknown && (unknown[byte] & ~usedBits[byte])))
            return TALOS_RT_INVALID_DESIGN;

        TupleValue tuple;
        tuple.key.reserve(snapshot.valueSize * (snapshot.fourState ? 2 : 1));
        tuple.key.insert(tuple.key.end(), encoded,
                         encoded + snapshot.valueSize);
        if (unknown)
          tuple.key.insert(tuple.key.end(), unknown,
                           unknown + snapshot.valueSize);
        tuple.components.reserve(staticPlan->targetCount);
        bool usable = true;
        for (uint32_t ordinal = 0; ordinal != staticPlan->targetCount;
             ++ordinal) {
          const CrossTarget &target =
              schema.crossTargets[staticPlan->firstTarget + ordinal];
          auto resolvedTarget = resolvedItems.find(target.target);
          if (resolvedTarget == resolvedItems.end())
            return TALOS_RT_INVALID_DESIGN;
          TupleComponentValue component;
          component.target = &target;
          component.resolvedItem = resolvedTarget->second;
          const uint32_t limbCount = functionalLimbCount(target.tupleBitWidth);
          component.aval.assign(limbCount, 0);
          component.bval.assign(limbCount, 0);
          for (uint32_t bit = 0; bit != target.tupleBitWidth; ++bit) {
            const uint64_t sourceBit = target.tupleBitOffset + bit;
            const bool bval = unknown && bitAt(unknown, sourceBit);
            const bool aval = bitAt(encoded, sourceBit) ^ bval;
            if (aval)
              component.aval[bit / 64] |= uint64_t{1} << (bit % 64);
            if (bval)
              component.bval[bit / 64] |= uint64_t{1} << (bit % 64);
          }
          if (!(target.tupleFlags & CrossTupleFieldFourState) &&
              std::any_of(component.bval.begin(), component.bval.end(),
                          [](uint64_t limb) { return limb != 0; }))
            return TALOS_RT_INVALID_DESIGN;
          if (isRealResultKind(target.tupleResultKind)) {
            double real = 0.0;
            uint64_t encodedBits = component.aval.front();
            if (target.tupleResultKind ==
                FunctionalExpressionResultKind::ShortReal) {
              float shortReal;
              uint32_t bits = static_cast<uint32_t>(encodedBits);
              std::memcpy(&shortReal, &bits, sizeof(shortReal));
              real = shortReal;
            } else
              std::memcpy(&real, &encodedBits, sizeof(real));
            std::memcpy(&component.realBits, &real, sizeof(real));
            if (!std::isfinite(real)) {
              usable = false;
              break;
            }
            if (real == 0.0)
              component.realBits = 0;
          }
          tuple.components.push_back(std::move(component));
        }
        if (!usable)
          continue;
        // Numeric real equality treats -0.0 and +0.0 as the same CrossVal
        // component. Rebuild the key from canonical component planes.
        tuple.key.clear();
        for (const TupleComponentValue &component : tuple.components) {
          if (isRealResultKind(component.target->tupleResultKind)) {
            for (uint32_t byte = 0; byte != sizeof(uint64_t); ++byte)
              tuple.key.push_back(
                  static_cast<uint8_t>(component.realBits >> (byte * 8)));
            continue;
          }
          for (uint64_t limb : component.aval)
            for (uint32_t byte = 0; byte != sizeof(uint64_t); ++byte)
              tuple.key.push_back(static_cast<uint8_t>(limb >> (byte * 8)));
          for (uint64_t limb : component.bval)
            for (uint32_t byte = 0; byte != sizeof(uint64_t); ++byte)
              tuple.key.push_back(static_cast<uint8_t>(limb >> (byte * 8)));
        }
        if (uniqueValues.insert(tuple.key).second)
          values.push_back(std::move(tuple));
      }
      sortByKey(
          values.begin(), values.end(),
          [](const TupleValue &value) -> const auto & { return value.key; });

      resolvedMatchesPolicy = node.matchesPolicy;
      resolvedMatchesCount = node.matchesCount;

      resolvedTupleSetID =
          resolvedFunctionalID("functional.resolved.selector-set-tuples",
                               typeID, node.id, 0, tupleSetIDs);
      if (!resolvedTupleSetID)
        return TALOS_RT_INVALID_DESIGN;
      tupleSetIDs.insert(resolvedTupleSetID);
      PendingTupleSet pendingTupleSet;
      pendingTupleSet.set = {typeID,
                             {},
                             resolvedTupleSetID,
                             0,
                             resolvedCross->second,
                             node.id,
                             0,
                             0,
                             FunctionalTupleElementMode::ValueTuple,
                             0};
      if (values.size() > UINT32_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
      for (uint32_t tupleOrdinal = 0; tupleOrdinal != values.size();
           ++tupleOrdinal) {
        uint64_t tupleID =
            resolvedFunctionalID("functional.resolved.selector-set-tuple",
                                 typeID, node.id, tupleOrdinal, tupleIDs);
        if (!tupleID)
          return TALOS_RT_INVALID_DESIGN;
        tupleIDs.insert(tupleID);
        if (values[tupleOrdinal].components.size() > UINT32_MAX ||
            pendingTupleSet.components.size() >
                UINT32_MAX - values[tupleOrdinal].components.size())
          return TALOS_RT_OUT_OF_RESOURCES;
        const uint32_t firstComponent = pendingTupleSet.components.size();
        for (uint32_t componentOrdinal = 0;
             componentOrdinal != values[tupleOrdinal].components.size();
             ++componentOrdinal) {
          const TupleComponentValue &component =
              values[tupleOrdinal].components[componentOrdinal];
          const uint64_t wideStableOrdinal =
              uint64_t{tupleOrdinal} * staticPlan->targetCount +
              componentOrdinal;
          if (wideStableOrdinal > UINT32_MAX)
            return TALOS_RT_OUT_OF_RESOURCES;
          const uint32_t stableOrdinal =
              static_cast<uint32_t>(wideStableOrdinal);
          uint64_t componentSetID =
              resolvedFunctionalID("functional.resolved.selector-set-value",
                                   typeID, node.id, stableOrdinal, valueSetIDs);
          if (!componentSetID)
            return TALOS_RT_INVALID_DESIGN;
          valueSetIDs.insert(componentSetID);
          PendingSet base;
          base.set = {typeID,
                      {},
                      0,
                      0,
                      component.resolvedItem,
                      0,
                      0,
                      isRealResultKind(component.target->tupleResultKind)
                          ? 64
                          : component.target->tupleBitWidth,
                      isRealResultKind(component.target->tupleResultKind)
                          ? FunctionalValueSetKind::Real
                          : FunctionalValueSetKind::Integral,
                      0,
                      component.target->tupleSignedness,
                      0,
                      node.id,
                      tupleOrdinal,
                      componentOrdinal,
                      ResolvedFunctionalValueSetRole::TupleComponent};
          PendingAtom atom;
          atom.atom.kind = isRealResultKind(component.target->tupleResultKind)
                               ? FunctionalValueAtomKind::RealInterval
                               : FunctionalValueAtomKind::IntegralValue;
          atom.atom.flags = FunctionalValueAtomLowerInclusive |
                            FunctionalValueAtomUpperInclusive;
          if (atom.atom.kind == FunctionalValueAtomKind::RealInterval) {
            atom.atom.realLowBits = component.realBits;
            atom.atom.realHighBits = component.realBits;
          } else {
            atom.atom.limbCount = component.aval.size();
            for (uint32_t limb = 0; limb != component.aval.size(); ++limb)
              atom.limbs.push_back({0, 0, limb, component.aval[limb],
                                    component.bval[limb], component.aval[limb],
                                    component.bval[limb], 0});
          }
          pendingSets.push_back(
              packPendingSet(base, {atom}, componentSetID, 0, tupleOrdinal));
          pendingSets.back().set.ownerBin = 0;
          pendingSets.back().set.ownerOrdinal = tupleOrdinal;
          pendingSets.back().set.ownerSubordinal = componentOrdinal;
          pendingTupleSet.components.push_back({tupleID, component.resolvedItem,
                                                0, componentSetID,
                                                componentOrdinal, 0});
        }
        pendingTupleSet.tuples.push_back(
            {resolvedTupleSetID, tupleID, firstComponent,
             static_cast<uint32_t>(values[tupleOrdinal].components.size()),
             tupleOrdinal, 0});
      }
      pendingTupleSet.set.tupleCount = pendingTupleSet.tuples.size();
      pendingTupleSets.push_back(std::move(pendingTupleSet));
    }
    if (resolvedMatchesPolicy == CrossMatchesPolicy::Count) {
      if (node.matchesExpression) {
        const auto *descriptor = expressionSchema(node.matchesExpression);
        const auto *value = expressionValue(node.matchesExpression);
        FunctionalInteger integer;
        bool unknown = false;
        if (!descriptor || !value ||
            !decodeFunctionalInteger(*value, descriptor->signedness, integer,
                                     unknown) ||
            unknown || integer.negative || integer.magnitude.empty())
          return TALOS_RT_INVALID_DESIGN;
        if (integer.magnitude.size() > 1) {
          talos_rt_status captured = captureSelectorInteger(
              node.id, resolvedCross->second, 0, *descriptor, *value,
              ResolvedFunctionalValueSetRole::MatchesCount);
          if (captured != TALOS_RT_OK)
            return captured;
          resolvedBindingFlags |= ResolvedCrossSelectorWideMatches;
          resolvedMatchesCount = 0;
        } else
          resolvedMatchesCount = integer.magnitude.front();
      }
      if (!resolvedMatchesCount &&
          !(resolvedBindingFlags & ResolvedCrossSelectorWideMatches))
        return TALOS_RT_INVALID_DESIGN;
    } else if (resolvedMatchesPolicy != CrossMatchesPolicy::None &&
               resolvedMatchesPolicy != CrossMatchesPolicy::All)
      return TALOS_RT_INVALID_DESIGN;
    if (!resolvedSetID && !resolvedTupleSetID && !resolvedBindingFlags)
      continue;
    resolvedSelectorBindingRows.push_back({typeID,
                                           {},
                                           resolvedCross->second,
                                           node.id,
                                           resolvedSetID,
                                           node.withExpression,
                                           resolvedTupleSetID,
                                           resolvedMatchesPolicy,
                                           resolvedBindingFlags,
                                           resolvedMatchesCount});
  }
  sortByKey(pendingTupleSets.begin(), pendingTupleSets.end(),
            [](const auto &pending) { return pending.set.id; });
  for (PendingTupleSet &pending : pendingTupleSets) {
    pending.set.firstTuple = resolvedTupleRows.size();
    for (ResolvedFunctionalTuple &tuple : pending.tuples) {
      tuple.firstComponent += resolvedTupleComponentRows.size();
      resolvedTupleRows.push_back(tuple);
    }
    resolvedTupleComponentRows.insert(resolvedTupleComponentRows.end(),
                                      pending.components.begin(),
                                      pending.components.end());
    resolvedTupleSetRows.push_back(pending.set);
  }
  sortByKey(resolvedSelectorBindingRows.begin(),
            resolvedSelectorBindingRows.end(),
            [](const auto &row) { return std::tie(row.cross, row.node); });
  return TALOS_RT_OK;
}

talos_rt_status FunctionalTypeResolver::resolveCrosses() {
  using namespace talos::coverage;
  PreparedFunctionalConstruction selectionIndex;
  initializeSelectionIndex(selectionIndex, *fingerprintInput, *setQueries,
                           typeID, Digest{}, suppressedTransitionAlternatives);
  IndexMap<std::pair<uint64_t, uint64_t>, size_t> resolvedBinTemplates;
  IndexMap<uint64_t, std::vector<const ResolvedFunctionalBin *>> orderedBins;
  for (size_t ordinal = 0; ordinal != resolvedBinRows.size(); ++ordinal) {
    const auto &bin = resolvedBinRows[ordinal];
    resolvedBinTemplates.emplace(std::make_pair(bin.item, bin.templateBin),
                                 ordinal);
    constexpr uint32_t omitted =
        FunctionalBinDefault | FunctionalBinDefaultSequence |
        FunctionalBinIgnore | FunctionalBinIllegal | FunctionalBinEmpty;
    if ((bin.kind == FunctionalBinKind::State ||
         bin.kind == FunctionalBinKind::Transition) &&
        !(bin.flags & omitted))
      orderedBins[bin.item].push_back(&bin);
  }
  for (auto &[item, bins] : orderedBins) {
    (void)item;
    sortByKey(bins.begin(), bins.end(),
              [](const auto *bin) { return std::tie(bin->name, bin->id); });
  }

  struct PendingCrossNode {
    ResolvedCrossAutomaticNode node;
    std::vector<ResolvedCrossAutomaticEdge> edges;
  };
  struct PendingCross {
    ResolvedCrossPlan plan;
    FunctionalMagnitude automaticBinCount;
    std::vector<PendingCrossNode> nodes;
  };
  std::unordered_set<uint64_t> crossNodeIDs;
  std::vector<const ResolvedFunctionalItem *> resolvedCrossItems;
  for (const auto &item : resolvedItemRows)
    if (item.kind == FunctionalItemKind::Cross)
      resolvedCrossItems.push_back(&item);
  sortByKey(resolvedCrossItems.begin(), resolvedCrossItems.end(),
            [](const auto *item) { return item->id; });
  const uint64_t recordLimit = ParseLimits{}.maxRecords;
  std::vector<PendingCross> pendingCrosses;
  uint64_t generatedCrossPlanCount = 0;
  uint64_t generatedCrossLimbCount = 0;
  uint64_t generatedCrossNodeCount = 0;
  uint64_t generatedCrossEdgeCount = 0;
  auto recordsFit = [&](size_t existing, uint64_t generated, size_t addition) {
    return existing <= recordLimit && generated <= recordLimit - existing &&
           addition <= recordLimit - existing - generated;
  };
  auto appendPendingCross = [&](PendingCross &&pending) {
    uint64_t edgeCount = 0;
    for (const PendingCrossNode &node : pending.nodes) {
      if (node.edges.size() > recordLimit - edgeCount)
        return false;
      edgeCount += node.edges.size();
    }
    if (!recordsFit(fingerprintInput->resolvedCrossPlans.size(),
                    generatedCrossPlanCount, 1) ||
        !recordsFit(
            fingerprintInput->resolvedCrossAutomaticBinCountLimbs.size(),
            generatedCrossLimbCount, pending.automaticBinCount.size()) ||
        !recordsFit(fingerprintInput->resolvedCrossAutomaticNodes.size(),
                    generatedCrossNodeCount, pending.nodes.size()) ||
        !recordsFit(fingerprintInput->resolvedCrossAutomaticEdges.size(),
                    generatedCrossEdgeCount, edgeCount))
      return false;
    ++generatedCrossPlanCount;
    generatedCrossLimbCount += pending.automaticBinCount.size();
    generatedCrossNodeCount += pending.nodes.size();
    generatedCrossEdgeCount += edgeCount;
    pendingCrosses.push_back(std::move(pending));
    return true;
  };
  for (const ResolvedFunctionalItem *cross : resolvedCrossItems) {
    const auto *staticPlan = lookup(templateCrossPlans, cross->templateItem);
    if (!staticPlan || staticPlan->targetCount < 2 ||
        uint64_t{staticPlan->firstTarget} + staticPlan->targetCount >
            schema.crossTargets.size() ||
        uint64_t{staticPlan->firstBin} + staticPlan->binCount >
            schema.crossBins.size())
      return TALOS_RT_INVALID_DESIGN;

    PendingCross pending;
    CrossRetainAutoPolicy retain = staticPlan->retainAutoPolicy;
    if (retain == CrossRetainAutoPolicy::Deferred)
      retain = effectiveCrossRetainAutoBins(cross->id)
                   ? CrossRetainAutoPolicy::Retain
                   : CrossRetainAutoPolicy::Discard;
    if (retain != CrossRetainAutoPolicy::Retain &&
        retain != CrossRetainAutoPolicy::Discard)
      return TALOS_RT_INVALID_DESIGN;
    pending.plan = {typeID, {}, cross->id, retain, 0, 0, 0, 0};

    std::vector<std::vector<const ResolvedFunctionalBin *>> targetBins;
    targetBins.reserve(staticPlan->targetCount);
    for (uint32_t ordinal = 0; ordinal != staticPlan->targetCount; ++ordinal) {
      const CrossTarget &staticTarget =
          schema.crossTargets[staticPlan->firstTarget + ordinal];
      if (staticTarget.cross != cross->templateItem ||
          staticTarget.ordinal != ordinal)
        return TALOS_RT_INVALID_DESIGN;
      auto target = resolvedItems.find(staticTarget.target);
      if (target == resolvedItems.end())
        return TALOS_RT_INVALID_DESIGN;
      const auto &bins = orderedBins[target->second];
      if (bins.size() > UINT32_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
      targetBins.push_back(bins);
    }
    const auto &allTargetBins = targetBins;
    uint64_t fullRectangleBinEntryCount = 0;
    for (const auto &bins : allTargetBins) {
      if (bins.size() > recordLimit - fullRectangleBinEntryCount)
        return TALOS_RT_OUT_OF_RESOURCES;
      fullRectangleBinEntryCount += bins.size();
    }
    std::unordered_map<uint64_t, const ResolvedFunctionalBin *> binsByID;
    for (const auto &bins : allTargetBins)
      for (const ResolvedFunctionalBin *bin : bins)
        binsByID.emplace(bin->id, bin);

    std::shared_ptr<PreparedCrossValueIndex> symbolic;
    for (uint32_t index = 0; index != staticPlan->binCount; ++index) {
      const auto &bin = schema.crossBins[staticPlan->firstBin + index];
      const auto *root = setQueries->lookup(
          setQueries->selectors, fingerprintInput->crossSelectorNodes,
          bin.rootSelector);
      if (!root)
        return TALOS_RT_INVALID_DESIGN;
      if (crossSelectorUsesWith(schema, *root, *setQueries)) {
        symbolic = selectionKernel(selectionIndex, *staticPlan);
        if (!symbolic->check())
          return symbolic->status;
        break;
      }
    }
    PreparedCrossValueIndex::Root authored = 0;

    struct SelectorRectangle {
      std::vector<std::vector<uint64_t>> allowedBins;
    };
    std::vector<SelectorRectangle> selectorRectangles;
    selectorRectangles.reserve(staticPlan->binCount);
    uint64_t selectorRectangleBinEntryCount = 0;
    // Each nonempty bin's selection, so ordinary bins can be checked against
    // the ignored and illegal products once every bin is known.
    struct BinSelection {
      uint64_t templateBin = 0;
      bool excluding = false;
      size_t firstRectangle = 0;
      size_t endRectangle = 0;
      PreparedCrossValueIndex::Root selected = 0;
    };
    std::vector<BinSelection> binSelections;
    auto markEmpty = [&](uint64_t templateBin) {
      auto mirror = resolvedBinTemplates.find({cross->id, templateBin});
      if (mirror == resolvedBinTemplates.end())
        return TALOS_RT_INVALID_DESIGN;
      auto &row = resolvedBinRows[mirror->second];
      row.flags |= FunctionalBinEmpty;
      fingerprintInput->resolvedFunctionalBins[binBase + mirror->second].flags =
          row.flags;
      if (setQueries->bins.find(row.id) == setQueries->bins.end())
        return TALOS_RT_INVALID_DESIGN;
      return TALOS_RT_OK;
    };

    // IEEE 1800-2023 19.6.1: AND intersects selected products and OR unions
    // them. Convert the Boolean selector to a bounded union of Cartesian
    // rectangles. A user-defined cross bin owns the resulting tuples
    // regardless of its iff guard, so every rectangle participates in
    // retained-auto subtraction, including ignore and illegal bins.
    for (uint32_t binIndex = 0; binIndex != staticPlan->binCount; ++binIndex) {
      const CrossBinPlan &crossBin =
          schema.crossBins[staticPlan->firstBin + binIndex];
      const auto *node = setQueries->lookup(
          setQueries->selectors, fingerprintInput->crossSelectorNodes,
          crossBin.rootSelector);
      CrossSelectorDNF alternatives;
      if (crossBin.cross != cross->templateItem || !node ||
          node->cross != cross->templateItem)
        return TALOS_RT_INVALID_DESIGN;

      bool hasSignificantAlternative = false;
      BinSelection selection;
      selection.templateBin = crossBin.bin;
      selection.firstRectangle = selectorRectangles.size();
      if (symbolic) {
        auto selected = symbolic->select(*node, cross->id, 0);
        selected = symbolic->relation->intersect(
            selected, symbolic->binImage->project(symbolic->universe));
        authored = symbolic->relation->unite(authored, selected);
        if (!symbolic->check())
          return symbolic->status;
        hasSignificantAlternative = selected != 0;
        selection.selected = selected;
      } else {
        const bool usesSet = crossSelectorUsesSet(schema, *node, *setQueries);
        talos_rt_status selectorStatus = decodeCrossSelectorDNF(
            schema, *node, recordLimit, alternatives, usesSet);
        if (selectorStatus != TALOS_RT_OK)
          return selectorStatus;
        for (const CrossSelectorConjunction &terms : alternatives) {
          // Bound both the retained rectangle payload and the full temporary
          // rectangle populated below. Filtering may shrink the latter, but it
          // must not permit an unbounded transient allocation first.
          if (fullRectangleBinEntryCount >
              recordLimit - selectorRectangleBinEntryCount)
            return TALOS_RT_OUT_OF_RESOURCES;
          SelectorRectangle rectangle;
          rectangle.allowedBins.reserve(allTargetBins.size());
          for (const auto &bins : allTargetBins) {
            std::vector<uint64_t> ids;
            ids.reserve(bins.size());
            for (const ResolvedFunctionalBin *bin : bins)
              ids.push_back(bin->id);
            std::sort(ids.begin(), ids.end());
            rectangle.allowedBins.push_back(std::move(ids));
          }
          for (const CrossSelectorTerm &term : terms) {
            const CrossSelectorNode *condition = term.condition;
            auto staticTarget = std::find_if(
                schema.crossTargets.begin() + staticPlan->firstTarget,
                schema.crossTargets.begin() + staticPlan->firstTarget +
                    staticPlan->targetCount,
                [&](const CrossTarget &target) {
                  return target.target == condition->target;
                });
            if (staticTarget == schema.crossTargets.begin() +
                                    staticPlan->firstTarget +
                                    staticPlan->targetCount)
              return TALOS_RT_INVALID_DESIGN;
            const ResolvedFunctionalValueSet *selectedSet = nullptr;
            if (condition->valueSet) {
              auto binding = std::find_if(
                  resolvedSelectorBindingRows.begin(),
                  resolvedSelectorBindingRows.end(),
                  [&](const ResolvedCrossSelectorBinding &candidate) {
                    return candidate.cross == cross->id &&
                           candidate.node == condition->id;
                  });
              auto set =
                  binding == resolvedSelectorBindingRows.end()
                      ? resolvedSetRows.end()
                      : std::find_if(
                            resolvedSetRows.begin(), resolvedSetRows.end(),
                            [&](const ResolvedFunctionalValueSet &candidate) {
                              return candidate.id == binding->valueSet;
                            });
              if (binding == resolvedSelectorBindingRows.end() ||
                  set == resolvedSetRows.end())
                return TALOS_RT_INVALID_DESIGN;
              selectedSet = &*set;
            }
            talos_rt_status selectionStatus = TALOS_RT_OK;
            auto isSelected = [&](uint64_t binID) {
              if (selectionStatus != TALOS_RT_OK)
                return false;
              auto found = binsByID.find(binID);
              if (found == binsByID.end())
                return false;
              const ResolvedFunctionalBin *bin = found->second;
              bool selected =
                  !condition->bin || bin->templateBin == condition->bin;
              if (selected && selectedSet) {
                bool intersects = false;
                selectionStatus = resolvedFunctionalBinIntersectsValueSet(
                    *fingerprintInput, typeID, Digest{}, bin->id, *selectedSet,
                    suppressedTransitionAlternatives, *setQueries, intersects);
                selected = selectionStatus == TALOS_RT_OK && intersects;
              }
              return term.negated ? !selected : selected;
            };
            auto &allowed = rectangle.allowedBins[staticTarget->ordinal];
            allowed.erase(
                std::remove_if(allowed.begin(), allowed.end(),
                               [&](uint64_t id) { return !isSelected(id); }),
                allowed.end());
            if (selectionStatus != TALOS_RT_OK)
              return selectionStatus;
          }
          const bool significant = std::all_of(
              rectangle.allowedBins.begin(), rectangle.allowedBins.end(),
              [](const auto &bins) { return !bins.empty(); });
          if (!significant)
            continue;
          if (selectorRectangles.size() >= recordLimit)
            return TALOS_RT_OUT_OF_RESOURCES;
          uint64_t rectangleBinEntryCount = 0;
          for (const auto &bins : rectangle.allowedBins) {
            if (bins.size() > recordLimit - rectangleBinEntryCount)
              return TALOS_RT_OUT_OF_RESOURCES;
            rectangleBinEntryCount += bins.size();
          }
          if (rectangleBinEntryCount >
              recordLimit - selectorRectangleBinEntryCount)
            return TALOS_RT_OUT_OF_RESOURCES;
          selectorRectangleBinEntryCount += rectangleBinEntryCount;
          hasSignificantAlternative = true;
          selectorRectangles.push_back(std::move(rectangle));
        }
        if (usesSet) {
          std::vector<std::vector<uint64_t>> targetBinIDs(allTargetBins.size());
          for (size_t ordinal = 0; ordinal != allTargetBins.size(); ++ordinal)
            for (const ResolvedFunctionalBin *bin : allTargetBins[ordinal])
              targetBinIDs[ordinal].push_back(bin->id);
          std::vector<std::vector<uint64_t>> candidates;
          selectorStatus = resolvedCrossSelectorSetCandidates(
              *fingerprintInput, typeID, Digest{}, cross->id, *node,
              targetBinIDs, suppressedTransitionAlternatives, *setQueries,
              candidates);
          if (selectorStatus != TALOS_RT_OK)
            return selectorStatus;
          for (const auto &tuple : candidates) {
            if (selectorRectangles.size() >= recordLimit ||
                tuple.size() > recordLimit - selectorRectangleBinEntryCount)
              return TALOS_RT_OUT_OF_RESOURCES;
            SelectorRectangle rectangle;
            rectangle.allowedBins.reserve(tuple.size());
            for (uint64_t bin : tuple)
              rectangle.allowedBins.push_back({bin});
            selectorRectangleBinEntryCount += tuple.size();
            selectorRectangles.push_back(std::move(rectangle));
            hasSignificantAlternative = true;
          }
        }
      }
      if (!hasSignificantAlternative) {
        if (talos_rt_status status = markEmpty(crossBin.bin);
            status != TALOS_RT_OK)
          return status;
        continue;
      }
      auto mirror = resolvedBinTemplates.find({cross->id, crossBin.bin});
      if (mirror == resolvedBinTemplates.end())
        return TALOS_RT_INVALID_DESIGN;
      selection.excluding = resolvedBinRows[mirror->second].flags &
                            (FunctionalBinIgnore | FunctionalBinIllegal);
      selection.endRectangle = selectorRectangles.size();
      binSelections.push_back(selection);
    }

    // IEEE 1800-2023 19.6.2-19.6.3 and 19.11.2: ignored and illegal products
    // are excluded even from other user-defined bins, so an ordinary bin is
    // significant only if one of its products escapes every exclusion.
    if (symbolic) {
      auto &graph = *symbolic->relation;
      PreparedCrossValueIndex::Root excluded = 0;
      for (const BinSelection &selection : binSelections)
        if (selection.excluding)
          excluded = graph.unite(excluded, selection.selected);
      for (const BinSelection &selection : binSelections)
        if (excluded && !selection.excluding &&
            !graph.subtract(selection.selected, excluded))
          if (talos_rt_status status = markEmpty(selection.templateBin);
              status != TALOS_RT_OK)
            return status;
      if (!symbolic->check())
        return symbolic->status;
    } else {
      std::vector<const SelectorRectangle *> exclusions;
      for (const BinSelection &selection : binSelections)
        if (selection.excluding)
          for (size_t index = selection.firstRectangle;
               index != selection.endRectangle; ++index)
            exclusions.push_back(&selectorRectangles[index]);
      // Splitting a rectangle against each exclusion it meets keeps the
      // pieces disjoint; the work is bounded like the rectangles themselves.
      uint64_t splitWork = 0;
      auto escapes = [&](const SelectorRectangle &start,
                         bool &escaped) -> talos_rt_status {
        std::vector<std::pair<SelectorRectangle, size_t>> pending{{start, 0}};
        escaped = false;
        while (!pending.empty()) {
          auto [piece, next] = std::move(pending.back());
          pending.pop_back();
          for (; next != exclusions.size(); ++next) {
            const auto &excluded = exclusions[next]->allowedBins;
            bool meets = true;
            for (size_t axis = 0; meets && axis != piece.allowedBins.size();
                 ++axis) {
              const auto &bins = piece.allowedBins[axis];
              const auto &other = excluded[axis];
              std::vector<uint64_t> common;
              std::set_intersection(bins.begin(), bins.end(), other.begin(),
                                    other.end(), std::back_inserter(common));
              meets = !common.empty();
            }
            if (meets)
              break;
          }
          if (next == exclusions.size()) {
            escaped = true;
            return TALOS_RT_OK;
          }
          const auto &excluded = exclusions[next]->allowedBins;
          SelectorRectangle prefix = piece;
          for (size_t axis = 0; axis != piece.allowedBins.size(); ++axis) {
            const auto &bins = piece.allowedBins[axis];
            const auto &other = excluded[axis];
            std::vector<uint64_t> outside, inside;
            std::set_difference(bins.begin(), bins.end(), other.begin(),
                                other.end(), std::back_inserter(outside));
            std::set_intersection(bins.begin(), bins.end(), other.begin(),
                                  other.end(), std::back_inserter(inside));
            if (!outside.empty()) {
              if (++splitWork > recordLimit)
                return TALOS_RT_OUT_OF_RESOURCES;
              SelectorRectangle split = prefix;
              split.allowedBins[axis] = std::move(outside);
              pending.emplace_back(std::move(split), next + 1);
            }
            prefix.allowedBins[axis] = std::move(inside);
          }
        }
        return TALOS_RT_OK;
      };
      if (!exclusions.empty())
        for (const BinSelection &selection : binSelections) {
          if (selection.excluding)
            continue;
          bool escaped = false;
          for (size_t index = selection.firstRectangle;
               !escaped && index != selection.endRectangle; ++index)
            if (talos_rt_status status =
                    escapes(selectorRectangles[index], escaped);
                status != TALOS_RT_OK)
              return status;
          if (!escaped)
            if (talos_rt_status status = markEmpty(selection.templateBin);
                status != TALOS_RT_OK)
              return status;
        }
    }
    std::sort(
        selectorRectangles.begin(), selectorRectangles.end(),
        [](const SelectorRectangle &left, const SelectorRectangle &right) {
          return left.allowedBins < right.allowedBins;
        });
    selectorRectangles.erase(
        std::unique(
            selectorRectangles.begin(), selectorRectangles.end(),
            [](const SelectorRectangle &left, const SelectorRectangle &right) {
              return left.allowedBins == right.allowedBins;
            }),
        selectorRectangles.end());

    // Discarding automatic bins does not bypass explicit selector resolution:
    // empty explicit bins must still be diagnosed and omitted from the
    // denominator. Only the retained automatic count and Cartesian DAG are
    // absent from this resolved configuration.
    if (retain == CrossRetainAutoPolicy::Discard) {
      if (!appendPendingCross(std::move(pending)))
        return TALOS_RT_OUT_OF_RESOURCES;
      continue;
    }

    if (allTargetBins.empty() ||
        std::any_of(allTargetBins.begin(), allTargetBins.end(),
                    [](const auto &bins) { return bins.empty(); })) {
      if (!appendPendingCross(std::move(pending)))
        return TALOS_RT_OUT_OF_RESOURCES;
      continue;
    }

    // Build a bounded reduced ordered multi-valued decision diagram for the
    // exact language U - union(rectangles). Forward states retain the explicit
    // rectangles that still match a prefix. Backward interning merges equal
    // suffix languages and omits dead edges, yielding the canonical graph.
    using RectangleState = std::vector<uint32_t>;
    struct RawEdge {
      const ResolvedFunctionalBin *bin = nullptr;
      uint32_t successor = 0;
      bool accepts = false;
    };
    struct RawState {
      RectangleState active;
      std::vector<RawEdge> edges;
      PreparedCrossValueIndex::Root label = 0;
    };
    std::vector<std::vector<RawState>> levels(staticPlan->targetCount);
    if (symbolic) {
      using Root = PreparedCrossValueIndex::Root;
      auto &graph = *symbolic->relation;
      Root retained = graph.subtract(
          symbolic->binImage->project(symbolic->universe), authored);
      levels.front().push_back({{}, {}, retained});
      uint64_t rawStateCount = 1, rawEdgeCount = 0;
      for (uint32_t ordinal = 0; ordinal != staticPlan->targetCount;
           ++ordinal) {
        const auto &axis = symbolic->axes[ordinal];
        const bool finalTarget = ordinal + 1 == staticPlan->targetCount;
        std::vector<const ResolvedFunctionalBin *> byLabel(
            allTargetBins[ordinal].size());
        IndexMap<uint64_t, uint32_t> nameOrder;
        for (uint32_t order = 0; order != allTargetBins[ordinal].size();
             ++order) {
          const auto *bin = allTargetBins[ordinal][order];
          auto label = axis.binOrdinals.find(bin->id);
          if (label == axis.binOrdinals.end() ||
              label->second >= byLabel.size())
            return TALOS_RT_INVALID_DESIGN;
          byLabel[label->second] = bin;
          nameOrder.emplace(bin->id, order);
        }
        IndexMap<Root, uint32_t> successors;
        for (RawState &state : levels[ordinal]) {
          struct Frame {
            Root root;
            uint32_t depth;
            uint64_t first;
          };
          std::vector<Frame> pending{{state.label, 0, 0}};
          while (!pending.empty()) {
            Frame frame = pending.back();
            pending.pop_back();
            if (!frame.root || frame.first >= byLabel.size())
              continue;
            const uint64_t span = uint64_t{1} << (axis.binWidth - frame.depth);
            const uint32_t variable = graph.variable(frame.root);
            if (variable >= axis.binFirst + axis.binWidth) {
              uint32_t successor = 0;
              if (finalTarget) {
                if (frame.root != 1)
                  return TALOS_RT_INVALID_DESIGN;
              } else {
                auto [position, inserted] = successors.emplace(
                    frame.root,
                    static_cast<uint32_t>(levels[ordinal + 1].size()));
                if (inserted) {
                  if (++rawStateCount > recordLimit ||
                      levels[ordinal + 1].size() >= UINT32_MAX)
                    return TALOS_RT_OUT_OF_RESOURCES;
                  levels[ordinal + 1].push_back({{}, {}, frame.root});
                }
                successor = position->second;
              }
              const uint64_t limit =
                  std::min<uint64_t>(byLabel.size(), frame.first + span);
              for (uint64_t code = frame.first; code != limit; ++code) {
                if (++rawEdgeCount > recordLimit)
                  return TALOS_RT_OUT_OF_RESOURCES;
                state.edges.push_back({byLabel[code], successor, finalTarget});
              }
            } else {
              const uint32_t bit = axis.binFirst + frame.depth;
              if (span == 1 || variable < bit)
                return TALOS_RT_INVALID_DESIGN;
              pending.push_back(
                  {variable == bit ? graph.child(frame.root, true) : frame.root,
                   frame.depth + 1, frame.first + span / 2});
              pending.push_back({variable == bit
                                     ? graph.child(frame.root, false)
                                     : frame.root,
                                 frame.depth + 1, frame.first});
            }
          }
          sortByKey(state.edges.begin(), state.edges.end(),
                    [&](const RawEdge &edge) {
                      return nameOrder.find(edge.bin->id)->second;
                    });
        }
      }
      if (!symbolic->check())
        return symbolic->status;
    } else {
      RectangleState initial(selectorRectangles.size());
      std::iota(initial.begin(), initial.end(), uint32_t{0});
      levels.front().push_back({std::move(initial), {}});
      uint64_t rawStateCount = 1;
      uint64_t rawEdgeCount = 0;
      for (uint32_t ordinal = 0; ordinal != staticPlan->targetCount;
           ++ordinal) {
        std::map<RectangleState, uint32_t> successorIndices;
        for (RawState &state : levels[ordinal]) {
          for (const ResolvedFunctionalBin *bin : allTargetBins[ordinal]) {
            RectangleState next;
            for (uint32_t rectangle : state.active)
              if (std::binary_search(
                      selectorRectangles[rectangle]
                          .allowedBins[ordinal]
                          .begin(),
                      selectorRectangles[rectangle].allowedBins[ordinal].end(),
                      bin->id))
                next.push_back(rectangle);
            const bool finalTarget = ordinal + 1 == staticPlan->targetCount;
            if (finalTarget && !next.empty())
              continue;
            if (++rawEdgeCount > recordLimit)
              return TALOS_RT_OUT_OF_RESOURCES;
            RawEdge edge;
            edge.bin = bin;
            edge.accepts = finalTarget;
            if (!finalTarget) {
              auto [position, inserted] = successorIndices.emplace(
                  next, static_cast<uint32_t>(levels[ordinal + 1].size()));
              if (inserted) {
                if (++rawStateCount > recordLimit ||
                    levels[ordinal + 1].size() >= UINT32_MAX)
                  return TALOS_RT_OUT_OF_RESOURCES;
                levels[ordinal + 1].push_back({next, {}});
              }
              edge.successor = position->second;
            }
            state.edges.push_back(edge);
          }
        }
      }
    }

    using NodeSignature = std::vector<std::pair<uint64_t, uint64_t>>;
    struct CanonicalNode {
      uint64_t id = 0;
      FunctionalMagnitude count;
    };
    std::vector<std::vector<uint64_t>> stateNodes(levels.size());
    std::vector<std::vector<FunctionalMagnitude>> stateCounts(levels.size());
    auto stableNodeID = [&](uint32_t ordinal, const NodeSignature &signature) {
      uint64_t hash = TALOS_STABLE_HASH_OFFSET_BASIS;
      static constexpr char nameSpace[] =
          "functional.resolved.cross-automatic-node";
      hash = talos_stable_hash_append(hash, nameSpace, sizeof(nameSpace) - 1);
      hash = talos_stable_hash_append_byte(hash, 0);
      hash = talos_stable_hash_append_uint_le(hash, typeID, 8);
      hash = talos_stable_hash_append_uint_le(hash, cross->templateItem, 8);
      hash = talos_stable_hash_append_uint_le(hash, ordinal, 4);
      for (const auto &[bin, child] : signature) {
        hash = talos_stable_hash_append_uint_le(hash, bin, 8);
        hash = talos_stable_hash_append_uint_le(hash, child, 8);
      }
      return hash && !crossNodeIDs.count(hash) ? hash : uint64_t{0};
    };
    uint64_t pendingEdgeCount = 0;
    for (uint32_t reverseOrdinal = staticPlan->targetCount; reverseOrdinal != 0;
         --reverseOrdinal) {
      const uint32_t ordinal = reverseOrdinal - 1;
      stateNodes[ordinal].resize(levels[ordinal].size());
      stateCounts[ordinal].resize(levels[ordinal].size());
      IndexMap<NodeSignature, CanonicalNode> canonical;
      for (size_t stateIndex = 0; stateIndex != levels[ordinal].size();
           ++stateIndex) {
        NodeSignature signature;
        FunctionalMagnitude count;
        for (const RawEdge &raw : levels[ordinal][stateIndex].edges) {
          uint64_t child = 0;
          FunctionalMagnitude contribution{1};
          if (!raw.accepts) {
            child = stateNodes[ordinal + 1][raw.successor];
            if (!child)
              continue;
            contribution = stateCounts[ordinal + 1][raw.successor];
          }
          signature.emplace_back(raw.bin->id, child);
          count = addFunctionalMagnitudes(count, contribution);
        }
        if (signature.empty())
          continue;
        auto found = canonical.find(signature);
        if (found != canonical.end()) {
          stateNodes[ordinal][stateIndex] = found->second.id;
          stateCounts[ordinal][stateIndex] = found->second.count;
          continue;
        }
        if (!recordsFit(fingerprintInput->resolvedCrossAutomaticNodes.size(),
                        generatedCrossNodeCount, pending.nodes.size() + 1))
          return TALOS_RT_OUT_OF_RESOURCES;
        if (!recordsFit(fingerprintInput->resolvedCrossAutomaticEdges.size(),
                        generatedCrossEdgeCount, pendingEdgeCount) ||
            !recordsFit(fingerprintInput->resolvedCrossAutomaticEdges.size(),
                        generatedCrossEdgeCount + pendingEdgeCount,
                        signature.size()))
          return TALOS_RT_OUT_OF_RESOURCES;
        uint64_t nodeID = stableNodeID(ordinal, signature);
        if (!nodeID)
          return TALOS_RT_INVALID_DESIGN;
        crossNodeIDs.insert(nodeID);
        PendingCrossNode node;
        node.node = {typeID,
                     {},
                     cross->id,
                     nodeID,
                     ordinal,
                     0,
                     static_cast<uint32_t>(signature.size()),
                     0};
        node.edges.reserve(signature.size());
        for (uint32_t edgeOrdinal = 0; edgeOrdinal != signature.size();
             ++edgeOrdinal)
          node.edges.push_back({nodeID, signature[edgeOrdinal].first,
                                signature[edgeOrdinal].second, edgeOrdinal, 0});
        pendingEdgeCount += signature.size();
        pending.nodes.push_back(std::move(node));
        canonical.emplace(signature, CanonicalNode{nodeID, count});
        stateNodes[ordinal][stateIndex] = nodeID;
        stateCounts[ordinal][stateIndex] = std::move(count);
      }
    }
    pending.plan.rootNode = stateNodes.front().front();
    pending.automaticBinCount = stateCounts.front().front();
    if (!appendPendingCross(std::move(pending)))
      return TALOS_RT_OUT_OF_RESOURCES;
  }

  std::vector<PendingCrossNode> pendingCrossNodes;
  for (PendingCross &pending : pendingCrosses) {
    if (resolvedCrossCountLimbs.size() > UINT32_MAX ||
        pending.automaticBinCount.size() >
            UINT32_MAX - resolvedCrossCountLimbs.size())
      return TALOS_RT_OUT_OF_RESOURCES;
    pending.plan.firstAutomaticBinCountLimb =
        static_cast<uint32_t>(resolvedCrossCountLimbs.size());
    pending.plan.automaticBinCountLimbCount =
        static_cast<uint32_t>(pending.automaticBinCount.size());
    resolvedCrossCountLimbs.insert(resolvedCrossCountLimbs.end(),
                                   pending.automaticBinCount.begin(),
                                   pending.automaticBinCount.end());
    resolvedCrossPlanRows.push_back(pending.plan);
    pendingCrossNodes.insert(pendingCrossNodes.end(),
                             std::make_move_iterator(pending.nodes.begin()),
                             std::make_move_iterator(pending.nodes.end()));
  }
  sortByKey(
      pendingCrossNodes.begin(), pendingCrossNodes.end(),
      [](const auto &node) { return std::tie(node.node.cross, node.node.id); });
  for (PendingCrossNode &pending : pendingCrossNodes) {
    if (resolvedCrossEdgeRows.size() > UINT32_MAX ||
        pending.edges.size() > UINT32_MAX - resolvedCrossEdgeRows.size())
      return TALOS_RT_OUT_OF_RESOURCES;
    pending.node.firstEdge =
        static_cast<uint32_t>(resolvedCrossEdgeRows.size());
    resolvedCrossNodeRows.push_back(pending.node);
    resolvedCrossEdgeRows.insert(resolvedCrossEdgeRows.end(),
                                 pending.edges.begin(), pending.edges.end());
  }

  crossCountBase = fingerprintInput->resolvedCrossAutomaticBinCountLimbs.size();
  crossEdgeBase = fingerprintInput->resolvedCrossAutomaticEdges.size();
  for (auto &plan : resolvedCrossPlanRows)
    plan.firstAutomaticBinCountLimb += crossCountBase;
  for (auto &node : resolvedCrossNodeRows)
    node.firstEdge += crossEdgeBase;
  fingerprintInput->resolvedCrossPlans.insert(
      fingerprintInput->resolvedCrossPlans.end(), resolvedCrossPlanRows.begin(),
      resolvedCrossPlanRows.end());
  fingerprintInput->resolvedCrossAutomaticBinCountLimbs.insert(
      fingerprintInput->resolvedCrossAutomaticBinCountLimbs.end(),
      resolvedCrossCountLimbs.begin(), resolvedCrossCountLimbs.end());
  fingerprintInput->resolvedCrossAutomaticNodes.insert(
      fingerprintInput->resolvedCrossAutomaticNodes.end(),
      resolvedCrossNodeRows.begin(), resolvedCrossNodeRows.end());
  fingerprintInput->resolvedCrossAutomaticEdges.insert(
      fingerprintInput->resolvedCrossAutomaticEdges.end(),
      resolvedCrossEdgeRows.begin(), resolvedCrossEdgeRows.end());
  return TALOS_RT_OK;
}
