//===- CoverageFunctionalAnalysis.cpp - Functional type analysis ----------===//
//
// Static analysis of resolved functional types: integral value shapes of bins
// and value sets and their intersection tests, bin overlap warnings,
// transition exclusions, statically empty bins, and cross selector evaluation
// and candidates.
//
//===----------------------------------------------------------------------===//

#include "CoverageShared.h"

using namespace talos::runtime::coverage;

namespace {

talos_rt_status resolvedCrossSelectorSelectsBinTuple(
    const talos::coverage::Database &schema, uint64_t type,
    const talos::coverage::Digest &configuration, uint64_t resolvedCross,
    const talos::coverage::CrossSelectorNode &root,
    const std::vector<uint64_t> &binTuple,
    const std::unordered_set<uint64_t> &suppressedTransitionAlternatives,
    FunctionalCoverageSetQueryIndex &setQueries, bool &result);

} // namespace

bool coverage::makeIntegralCoverageShape(
    const talos::coverage::Database &schema,
    const talos::coverage::ResolvedFunctionalValueAtom &atom, uint32_t bitWidth,
    talos::coverage::CoverageSignedness signedness,
    IntegralCoverageShape &shape) {
  using AtomKind = talos::coverage::FunctionalValueAtomKind;
  if (atom.kind == AtomKind::RealInterval)
    return false;
  uint32_t count = functionalLimbCount(bitWidth);
  if (atom.limbCount != count)
    return false;
  shape = {};
  shape.interval = atom.kind == AtomKind::IntegralRange;
  if (shape.interval) {
    shape.low.resize(count);
    shape.high.resize(count);
  } else {
    shape.value.resize(count);
    shape.wildcard.resize(count);
  }
  for (uint32_t ordinal = 0; ordinal != count; ++ordinal) {
    const auto &limb =
        schema.resolvedFunctionalValueLimbs[atom.firstLimb + ordinal];
    uint64_t valid = ordinal + 1 == count && bitWidth % 64
                         ? lowBitsMask(bitWidth % 64)
                         : UINT64_MAX;
    if (shape.interval) {
      if ((limb.lowBval | limb.highBval | limb.wildcardMask) & valid)
        return false;
      shape.low[ordinal] = limb.lowAval & valid;
      shape.high[ordinal] = limb.highAval & valid;
    } else {
      if (limb.lowBval & ~limb.wildcardMask & valid)
        return false;
      shape.wildcard[ordinal] = limb.wildcardMask & valid;
      shape.value[ordinal] = limb.lowAval & ~limb.wildcardMask & valid;
    }
  }
  // Flipping the sign bit maps two's-complement signed order to ordinary
  // unsigned lexicographic order. This lets one prefix algorithm cover both
  // signed and unsigned values without target-sized arithmetic.
  if (signedness == talos::coverage::CoverageSignedness::Signed) {
    uint32_t signBit = bitWidth - 1;
    uint64_t signMask = uint64_t{1} << (signBit % 64);
    uint32_t signLimb = signBit / 64;
    if (shape.interval) {
      shape.low[signLimb] ^= signMask;
      shape.high[signLimb] ^= signMask;
    } else {
      shape.value[signLimb] ^= signMask;
      shape.value[signLimb] &= ~shape.wildcard[signLimb];
    }
  }
  return true;
}

/// Apply IEEE 1800-2023 19.6.1.1 value-set selection to one resolved
/// coverpoint bin. State bins subtract the union of ignore/illegal sets.
/// Transition bins use the
/// last step of every surviving transition alternative; the cross selects the
/// bin when any such terminal value set intersects the requested set.
talos_rt_status coverage::resolvedFunctionalBinIntersectsValueSet(
    const talos::coverage::Database &schema, uint64_t type,
    const talos::coverage::Digest &configuration, uint64_t binID,
    const talos::coverage::ResolvedFunctionalValueSet &selection,
    const std::unordered_set<uint64_t> &suppressedTransitionAlternatives,
    FunctionalCoverageSetQueryIndex &setQueries, bool &result) {
  result = false;
  if (&schema != &setQueries.schema || type != setQueries.type ||
      configuration != setQueries.configuration || selection.type != type ||
      selection.configuration != configuration)
    return TALOS_RT_INVALID_DESIGN;
  result = setQueries.intersects(binID, selection.id,
                                 suppressedTransitionAlternatives);
  return setQueries.status;
}

bool coverage::crossSelectorUsesWith(
    const talos::coverage::Database &schema,
    const talos::coverage::CrossSelectorNode &root,
    FunctionalCoverageSetQueryIndex &setQueries) {
  std::vector<const talos::coverage::CrossSelectorNode *> worklist{&root};
  IndexSet<uint64_t> visited;
  while (!worklist.empty()) {
    const auto *node = worklist.back();
    worklist.pop_back();
    if (!visited.insert(node->id).second)
      continue;
    if (node->withExpression || node->predicateRoot)
      return true;
    for (uint32_t ordinal = 0; ordinal != node->operandCount; ++ordinal) {
      if (uint64_t{node->firstOperand} + ordinal >=
          schema.crossSelectorOperands.size())
        return false;
      uint64_t childID =
          schema.crossSelectorOperands[node->firstOperand + ordinal].operand;
      const auto *child = setQueries.lookup(setQueries.selectors,
                                            schema.crossSelectorNodes, childID);
      if (!child || child->cross != root.cross)
        return false;
      worklist.push_back(child);
    }
  }
  return false;
}

bool coverage::crossSelectorUsesSet(
    const talos::coverage::Database &schema,
    const talos::coverage::CrossSelectorNode &root,
    FunctionalCoverageSetQueryIndex &setQueries) {
  std::vector<const talos::coverage::CrossSelectorNode *> worklist{&root};
  IndexSet<uint64_t> visited;
  while (!worklist.empty()) {
    const auto *node = worklist.back();
    worklist.pop_back();
    if (!visited.insert(node->id).second)
      continue;
    if (node->kind == talos::coverage::CrossSelectorKind::Set)
      return true;
    for (uint32_t ordinal = 0; ordinal != node->operandCount; ++ordinal) {
      if (uint64_t{node->firstOperand} + ordinal >=
          schema.crossSelectorOperands.size())
        return false;
      uint64_t childID =
          schema.crossSelectorOperands[node->firstOperand + ordinal].operand;
      const auto *child = setQueries.lookup(setQueries.selectors,
                                            schema.crossSelectorNodes, childID);
      if (!child || child->cross != root.cross)
        return false;
      worklist.push_back(child);
    }
  }
  return false;
}

namespace {

talos_rt_status resolvedFunctionalBinCardinalityCapped(
    const talos::coverage::Database &schema, uint64_t type,
    const talos::coverage::Digest &configuration, uint64_t binID, uint64_t cap,
    const std::unordered_set<uint64_t> &suppressedTransitionAlternatives,
    FunctionalCoverageSetQueryIndex &setQueries, uint64_t &result) {
  result = 0;
  if (&schema != &setQueries.schema || type != setQueries.type ||
      configuration != setQueries.configuration)
    return TALOS_RT_INVALID_DESIGN;
  result = setQueries.cardinality(binID, cap, suppressedTransitionAlternatives);
  return setQueries.status;
}

talos_rt_status resolvedCrossSelectorSelectsBinTuple(
    const talos::coverage::Database &schema, uint64_t type,
    const talos::coverage::Digest &configuration, uint64_t resolvedCross,
    const talos::coverage::CrossSelectorNode &root,
    const std::vector<uint64_t> &binTuple,
    const std::unordered_set<uint64_t> &suppressedTransitionAlternatives,
    FunctionalCoverageSetQueryIndex &setQueries, bool &result) {
  using namespace talos::coverage;
  result = false;
  const auto *cross = setQueries.lookup(
      setQueries.items, schema.resolvedFunctionalItems, resolvedCross);
  if (!cross || cross->kind != FunctionalItemKind::Cross ||
      root.cross != cross->templateItem)
    return TALOS_RT_INVALID_DESIGN;
  const auto *plan = setQueries.lookup(setQueries.crossPlans, schema.crossPlans,
                                       cross->templateItem);
  if (!plan || binTuple.size() != plan->targetCount ||
      uint64_t{plan->firstTarget} + plan->targetCount >
          schema.crossTargets.size())
    return TALOS_RT_INVALID_DESIGN;

  std::vector<uint64_t> resolvedTargets;
  resolvedTargets.reserve(plan->targetCount);
  for (uint32_t ordinal = 0; ordinal != plan->targetCount; ++ordinal) {
    const CrossTarget &target =
        schema.crossTargets[plan->firstTarget + ordinal];
    const auto *resolvedTarget =
        setQueries.lookup(setQueries.templateItems,
                          schema.resolvedFunctionalItems, target.target);
    const auto *bin = setQueries.bin(binTuple[ordinal]);
    if (target.cross != root.cross || target.ordinal != ordinal ||
        !resolvedTarget ||
        resolvedTarget->kind != FunctionalItemKind::Coverpoint || !bin ||
        bin->item != resolvedTarget->id)
      return TALOS_RT_INVALID_DESIGN;
    resolvedTargets.push_back(resolvedTarget->id);
  }

  auto bindingFor = [&](uint64_t node) {
    return setQueries.binding(resolvedCross, node);
  };
  IndexMap<uint64_t, bool> memo;
  IndexMap<uint64_t, bool> evaluating;
  std::function<talos_rt_status(const CrossSelectorNode &, bool &)> evaluate =
      [&](const CrossSelectorNode &node, bool &selected) -> talos_rt_status {
    auto memoized = memo.find(node.id);
    if (memoized != memo.end()) {
      selected = memoized->second;
      return TALOS_RT_OK;
    }
    bool &active = evaluating[node.id];
    if (active)
      return TALOS_RT_INVALID_DESIGN;
    active = true;
    auto finish = [&](bool value) {
      active = false;
      memo.emplace(node.id, value);
      selected = value;
      return TALOS_RT_OK;
    };
    bool base = false;
    if (node.kind == CrossSelectorKind::Binsof) {
      auto target = setQueries.targetOrdinals.find({root.cross, node.target});
      if (target == setQueries.targetOrdinals.end() ||
          target->second >= binTuple.size())
        return TALOS_RT_INVALID_DESIGN;
      const auto *bin = setQueries.bin(binTuple[target->second]);
      if (!bin)
        return TALOS_RT_INVALID_DESIGN;
      base = !node.bin || bin->templateBin == node.bin;
      if (base && node.valueSet) {
        auto binding = bindingFor(node.id);
        if (!binding || !binding->valueSet)
          return TALOS_RT_INVALID_DESIGN;
        const auto *set = setQueries.valueSet(binding->valueSet);
        if (!set)
          return TALOS_RT_INVALID_DESIGN;
        talos_rt_status status = resolvedFunctionalBinIntersectsValueSet(
            schema, type, configuration, bin->id, *set,
            suppressedTransitionAlternatives, setQueries, base);
        if (status != TALOS_RT_OK)
          return status;
      }
    } else if (node.kind == CrossSelectorKind::Set ||
               node.kind == CrossSelectorKind::AllTuples) {
      base = true;
    } else if (node.kind == CrossSelectorKind::Not ||
               node.kind == CrossSelectorKind::With ||
               node.kind == CrossSelectorKind::And ||
               node.kind == CrossSelectorKind::Or) {
      const uint32_t expected = (node.kind == CrossSelectorKind::Not ||
                                 node.kind == CrossSelectorKind::With)
                                    ? 1
                                    : 2;
      if (node.operandCount != expected ||
          uint64_t{node.firstOperand} + expected >
              schema.crossSelectorOperands.size())
        return TALOS_RT_INVALID_DESIGN;
      std::array<bool, 2> operands{};
      for (uint32_t ordinal = 0; ordinal != expected; ++ordinal) {
        const auto &operand =
            schema.crossSelectorOperands[node.firstOperand + ordinal];
        const auto *child = setQueries.lookup(
            setQueries.selectors, schema.crossSelectorNodes, operand.operand);
        if (operand.node != node.id || operand.ordinal != ordinal ||
            (!child || child->cross != root.cross))
          return TALOS_RT_INVALID_DESIGN;
        talos_rt_status status = evaluate(*child, operands[ordinal]);
        if (status != TALOS_RT_OK)
          return status;
      }
      base = node.kind == CrossSelectorKind::Not    ? !operands[0]
             : node.kind == CrossSelectorKind::With ? operands[0]
             : node.kind == CrossSelectorKind::And ? operands[0] && operands[1]
                                                   : operands[0] || operands[1];
    } else {
      return TALOS_RT_INVALID_DESIGN;
    }
    if (!base || (!node.withExpression && !node.predicateRoot &&
                  !node.constructionExpression))
      return finish(base);

    auto binding = bindingFor(node.id);
    if (!binding || binding->withExpression != node.withExpression)
      return TALOS_RT_INVALID_DESIGN;
    if ((binding->flags & ResolvedCrossSelectorSymbolicWith) ||
        ((binding->flags & ResolvedCrossSelectorScalarWith) &&
         (binding->flags & ResolvedCrossSelectorWideMatches))) {
      PreparedFunctionalConstruction index;
      initializeSelectionIndex(index, schema, setQueries, type, configuration,
                               suppressedTransitionAlternatives);
      auto kernel = selectionKernel(index, *plan);
      if (!kernel->check())
        return kernel->status;
      auto selected = kernel->select(node, resolvedCross, 0);
      auto root = kernel->sampleRoot(selected);
      if (!kernel->check())
        return kernel->status;
      return finish(kernel->sampleSelection->matches(root, binTuple));
    }
    if (binding->flags & ResolvedCrossSelectorScalarWith) {
      if (!(binding->flags & ResolvedCrossSelectorScalarTrue))
        return finish(false);
      if (binding->matchesPolicy == CrossMatchesPolicy::All)
        return finish(true);
      if (binding->matchesPolicy != CrossMatchesPolicy::Count ||
          !binding->matchesCount)
        return TALOS_RT_INVALID_DESIGN;
      uint64_t volume = 1, threshold = binding->matchesCount;
      for (uint64_t bin : binTuple) {
        uint64_t count = setQueries.cardinality(
            bin, threshold, suppressedTransitionAlternatives);
        if (setQueries.status != TALOS_RT_OK)
          return setQueries.status;
        if (!count)
          return finish(false);
        volume = volume >= threshold || count > (threshold - 1) / volume
                     ? threshold
                     : volume * count;
      }
      return finish(volume >= threshold);
    }
    if (!binding->tupleSet)
      return TALOS_RT_INVALID_DESIGN;
    const auto *tupleSet = setQueries.lookup(setQueries.tupleSets,
                                             schema.resolvedFunctionalTupleSets,
                                             binding->tupleSet);
    if (!tupleSet || tupleSet->selector != node.id ||
        tupleSet->elementMode != FunctionalTupleElementMode::ValueTuple ||
        uint64_t{tupleSet->firstTuple} + tupleSet->tupleCount >
            schema.resolvedFunctionalTupleSetTuples.size())
      return TALOS_RT_INVALID_DESIGN;
    uint64_t satisfying = 0;
    for (uint32_t tupleOrdinal = 0; tupleOrdinal != tupleSet->tupleCount;
         ++tupleOrdinal) {
      const auto &tuple =
          schema.resolvedFunctionalTupleSetTuples[tupleSet->firstTuple +
                                                  tupleOrdinal];
      if (tuple.componentCount != plan->targetCount ||
          uint64_t{tuple.firstComponent} + tuple.componentCount >
              schema.resolvedFunctionalTupleSetComponents.size())
        return TALOS_RT_INVALID_DESIGN;
      bool contained = true;
      for (uint32_t componentOrdinal = 0;
           componentOrdinal != tuple.componentCount; ++componentOrdinal) {
        const auto &component =
            schema.resolvedFunctionalTupleSetComponents[tuple.firstComponent +
                                                        componentOrdinal];
        const auto *set = setQueries.valueSet(component.valueSet);
        if (component.ordinal != componentOrdinal ||
            component.target != resolvedTargets[componentOrdinal] || !set)
          return TALOS_RT_INVALID_DESIGN;
        bool intersects = false;
        talos_rt_status status = resolvedFunctionalBinIntersectsValueSet(
            schema, type, configuration, binTuple[componentOrdinal], *set,
            suppressedTransitionAlternatives, setQueries, intersects);
        if (status != TALOS_RT_OK)
          return status;
        if (!intersects) {
          contained = false;
          break;
        }
      }
      if (contained)
        ++satisfying;
    }
    if (binding->matchesPolicy == CrossMatchesPolicy::Count)
      return finish(!(binding->flags & ResolvedCrossSelectorWideMatches) &&
                    satisfying >= binding->matchesCount);
    if (binding->matchesPolicy != CrossMatchesPolicy::All ||
        binding->matchesCount)
      return TALOS_RT_INVALID_DESIGN;

    const uint64_t cap = uint64_t{tupleSet->tupleCount} + 1;
    uint64_t total = 1;
    for (uint32_t ordinal = 0; ordinal != plan->targetCount; ++ordinal) {
      uint64_t containedValues = 0;
      talos_rt_status status = resolvedFunctionalBinCardinalityCapped(
          schema, type, configuration, binTuple[ordinal], cap,
          suppressedTransitionAlternatives, setQueries, containedValues);
      if (status != TALOS_RT_OK)
        return status;
      if (!containedValues)
        return finish(false);
      total = containedValues >= cap || total > (cap - 1) / containedValues
                  ? cap
                  : total * containedValues;
    }
    return finish(satisfying == total);
  };
  return evaluate(root, result);
}

} // namespace

talos_rt_status coverage::resolvedCrossSelectorSetCandidates(
    const talos::coverage::Database &schema, uint64_t type,
    const talos::coverage::Digest &configuration, uint64_t resolvedCross,
    const talos::coverage::CrossSelectorNode &root,
    const std::vector<std::vector<uint64_t>> &targetBins,
    const std::unordered_set<uint64_t> &suppressedTransitionAlternatives,
    FunctionalCoverageSetQueryIndex &setQueries,
    std::vector<std::vector<uint64_t>> &result) {
  using namespace talos::coverage;
  result.clear();
  const uint64_t limit = ParseLimits{}.maxRecords;
  IndexSet<std::vector<uint64_t>> unique;
  std::vector<const CrossSelectorNode *> worklist{&root};
  IndexSet<uint64_t> visited;
  while (!worklist.empty()) {
    const CrossSelectorNode *node = worklist.back();
    worklist.pop_back();
    if (!visited.insert(node->id).second)
      continue;
    if (node->kind != CrossSelectorKind::Set) {
      for (uint32_t ordinal = 0; ordinal != node->operandCount; ++ordinal) {
        if (uint64_t{node->firstOperand} + ordinal >=
            schema.crossSelectorOperands.size())
          return TALOS_RT_INVALID_DESIGN;
        uint64_t childID =
            schema.crossSelectorOperands[node->firstOperand + ordinal].operand;
        const auto *child = setQueries.lookup(
            setQueries.selectors, schema.crossSelectorNodes, childID);
        if (!child || child->cross != root.cross)
          return TALOS_RT_INVALID_DESIGN;
        worklist.push_back(child);
      }
      continue;
    }
    const auto *binding = setQueries.binding(resolvedCross, node->id);
    const auto *tupleSet =
        binding ? setQueries.lookup(setQueries.tupleSets,
                                    schema.resolvedFunctionalTupleSets,
                                    binding->tupleSet)
                : nullptr;
    if (!tupleSet || tupleSet->selector != node->id || targetBins.empty() ||
        uint64_t{tupleSet->firstTuple} + tupleSet->tupleCount >
            schema.resolvedFunctionalTupleSetTuples.size())
      return TALOS_RT_INVALID_DESIGN;
    for (uint32_t tupleOrdinal = 0; tupleOrdinal != tupleSet->tupleCount;
         ++tupleOrdinal) {
      const auto &valueTuple =
          schema.resolvedFunctionalTupleSetTuples[tupleSet->firstTuple +
                                                  tupleOrdinal];
      if (valueTuple.componentCount != targetBins.size() ||
          uint64_t{valueTuple.firstComponent} + valueTuple.componentCount >
              schema.resolvedFunctionalTupleSetComponents.size())
        return TALOS_RT_INVALID_DESIGN;
      std::vector<std::vector<uint64_t>> memberships(targetBins.size());
      uint64_t product = 1;
      for (uint32_t targetOrdinal = 0;
           targetOrdinal != valueTuple.componentCount; ++targetOrdinal) {
        const auto &component = schema.resolvedFunctionalTupleSetComponents
                                    [valueTuple.firstComponent + targetOrdinal];
        const auto *selection = setQueries.valueSet(component.valueSet);
        if (!selection || selection->type != type ||
            component.ordinal != targetOrdinal)
          return TALOS_RT_INVALID_DESIGN;
        for (uint64_t bin : targetBins[targetOrdinal]) {
          bool intersects = false;
          talos_rt_status status = resolvedFunctionalBinIntersectsValueSet(
              schema, type, configuration, bin, *selection,
              suppressedTransitionAlternatives, setQueries, intersects);
          if (status != TALOS_RT_OK)
            return status;
          if (intersects)
            memberships[targetOrdinal].push_back(bin);
        }
        if (memberships[targetOrdinal].empty()) {
          product = 0;
          break;
        }
        if (product > limit / memberships[targetOrdinal].size())
          return TALOS_RT_OUT_OF_RESOURCES;
        product *= memberships[targetOrdinal].size();
      }
      std::vector<uint64_t> candidate(targetBins.size());
      for (uint64_t encoded = 0; encoded != product; ++encoded) {
        uint64_t remainder = encoded;
        for (size_t reverse = memberships.size(); reverse != 0; --reverse) {
          const size_t ordinal = reverse - 1;
          candidate[ordinal] =
              memberships[ordinal][remainder % memberships[ordinal].size()];
          remainder /= memberships[ordinal].size();
        }
        bool selected = false;
        talos_rt_status status = resolvedCrossSelectorSelectsBinTuple(
            schema, type, configuration, resolvedCross, root, candidate,
            suppressedTransitionAlternatives, setQueries, selected);
        if (status != TALOS_RT_OK)
          return status;
        if (selected && unique.insert(candidate).second) {
          if (unique.size() > limit)
            return TALOS_RT_OUT_OF_RESOURCES;
          result.push_back(candidate);
        }
      }
    }
  }
  detail::sortByKey(result.begin(), result.end(),
                    [](const auto &tuple) -> const auto & { return tuple; });
  return TALOS_RT_OK;
}

talos_rt_status coverage::emitFunctionalOverlapWarnings(
    const talos::coverage::Database &schema, uint64_t type,
    const talos::coverage::Digest &configuration) {
  using namespace talos::coverage;
  auto optionValue = [&](uint64_t owner,
                         FunctionalConfigurationOptionOwnerKind ownerKind,
                         bool fallback) {
    for (const auto &option : schema.functionalConfigurationOptions)
      if (option.type == type && option.configuration == configuration &&
          option.owner == owner && option.ownerKind == ownerKind &&
          option.scope == FunctionalOptionScopeKind::Instance &&
          option.option == FunctionalConfigurationOptionKind::DetectOverlap)
        return option.value != 0;
    return fallback;
  };
  const bool groupDefault =
      optionValue(type, FunctionalConfigurationOptionOwnerKind::Group, false);

  std::map<uint64_t, const ResolvedFunctionalBinPlan *> plans;
  for (const auto &plan : schema.resolvedFunctionalBinPlans)
    if (plan.type == type && plan.configuration == configuration)
      plans.emplace(plan.bin, &plan);
  std::map<uint64_t, const ResolvedFunctionalValueSet *> valueSets;
  for (const auto &valueSet : schema.resolvedFunctionalValueSets)
    if (valueSet.type == type && valueSet.configuration == configuration)
      valueSets.emplace(valueSet.id, &valueSet);

  struct ShapeEntry {
    IntegralCoverageShape shape;
    const ResolvedFunctionalBin *bin = nullptr;
  };
  struct RealShapeEntry {
    const ResolvedFunctionalValueAtom *atom = nullptr;
    const ResolvedFunctionalBin *bin = nullptr;
    uint64_t valueSet = 0;
    uint32_t atomOrdinal = 0;
  };
  enum class SearchResult { None, Found, Limit };
  auto findOverlap = [&](const std::vector<ShapeEntry> &shapes,
                         uint32_t bitWidth, const ResolvedFunctionalBin *&left,
                         const ResolvedFunctionalBin *&right) {
    struct Frame {
      std::vector<uint64_t> prefix;
      int64_t remainingBit = -1;
      std::vector<size_t> candidates;
    };
    Frame root;
    root.prefix.resize((uint64_t{bitWidth} + 63) / 64);
    root.remainingBit = static_cast<int64_t>(bitWidth) - 1;
    root.candidates.resize(shapes.size());
    std::iota(root.candidates.begin(), root.candidates.end(), size_t{0});
    std::vector<Frame> worklist;
    worklist.push_back(std::move(root));
    uint64_t visits = 0;
    while (!worklist.empty()) {
      Frame frame = std::move(worklist.back());
      worklist.pop_back();
      std::vector<size_t> intersecting;
      intersecting.reserve(frame.candidates.size());
      const ShapeEntry *containing = nullptr;
      const ResolvedFunctionalBin *firstBin = nullptr;
      bool distinctBins = false;
      for (size_t index : frame.candidates) {
        if (visits == ParseLimits{}.maxRecords)
          return SearchResult::Limit;
        ++visits;
        const ShapeEntry &candidate = shapes[index];
        if (!coverageShapeIntersectsPrefix(candidate.shape, frame.prefix,
                                           frame.remainingBit, bitWidth))
          continue;
        intersecting.push_back(index);
        if (!firstBin)
          firstBin = candidate.bin;
        else if (firstBin->id != candidate.bin->id)
          distinctBins = true;
        if (!containing &&
            coverageShapeContainsPrefix(candidate.shape, frame.prefix,
                                        frame.remainingBit, bitWidth))
          containing = &candidate;
      }
      if (!distinctBins)
        continue;
      if (containing) {
        auto other = std::find_if(
            intersecting.begin(), intersecting.end(), [&](size_t index) {
              return shapes[index].bin->id != containing->bin->id;
            });
        if (other == intersecting.end())
          return SearchResult::Limit;
        left = containing->bin;
        right = shapes[*other].bin;
        return SearchResult::Found;
      }
      if (frame.remainingBit < 0)
        return SearchResult::Limit;
      Frame one{frame.prefix, frame.remainingBit - 1, intersecting};
      const uint32_t decisionBit = static_cast<uint32_t>(frame.remainingBit);
      one.prefix[decisionBit / 64] |= uint64_t{1} << (decisionBit % 64);
      worklist.push_back(std::move(one));
      worklist.push_back({std::move(frame.prefix), frame.remainingBit - 1,
                          std::move(intersecting)});
      if (worklist.size() > ParseLimits{}.maxRecords)
        return SearchResult::Limit;
    }
    return SearchResult::None;
  };
  auto findRealOverlap = [&](std::vector<RealShapeEntry> shapes,
                             const ResolvedFunctionalBin *&left,
                             const ResolvedFunctionalBin *&right) {
    if (shapes.size() > ParseLimits{}.maxRecords)
      return SearchResult::Limit;
    auto realEndpoint = [](uint64_t bits) {
      double value = 0.0;
      std::memcpy(&value, &bits, sizeof(value));
      return value;
    };
    std::sort(shapes.begin(), shapes.end(),
              [&](const RealShapeEntry &lhs, const RealShapeEntry &rhs) {
                const bool lhsUnbounded =
                    lhs.atom->flags & FunctionalValueAtomLowerUnbounded;
                const bool rhsUnbounded =
                    rhs.atom->flags & FunctionalValueAtomLowerUnbounded;
                if (lhsUnbounded != rhsUnbounded)
                  return lhsUnbounded;
                if (!lhsUnbounded) {
                  const double lhsLow = realEndpoint(lhs.atom->realLowBits);
                  const double rhsLow = realEndpoint(rhs.atom->realLowBits);
                  if (lhsLow != rhsLow)
                    return lhsLow < rhsLow;
                }
                return std::tie(lhs.bin->id, lhs.valueSet, lhs.atomOrdinal) <
                       std::tie(rhs.bin->id, rhs.valueSet, rhs.atomOrdinal);
              });
    auto upperLess = [&](size_t lhsIndex, size_t rhsIndex) {
      const RealShapeEntry &lhs = shapes[lhsIndex];
      const RealShapeEntry &rhs = shapes[rhsIndex];
      const bool lhsUnbounded =
          lhs.atom->flags & FunctionalValueAtomUpperUnbounded;
      const bool rhsUnbounded =
          rhs.atom->flags & FunctionalValueAtomUpperUnbounded;
      if (lhsUnbounded != rhsUnbounded)
        return !lhsUnbounded;
      if (!lhsUnbounded) {
        const double lhsHigh = realEndpoint(lhs.atom->realHighBits);
        const double rhsHigh = realEndpoint(rhs.atom->realHighBits);
        if (lhsHigh != rhsHigh)
          return lhsHigh < rhsHigh;
      }
      return std::tie(lhs.bin->id, lhs.valueSet, lhs.atomOrdinal) <
             std::tie(rhs.bin->id, rhs.valueSet, rhs.atomOrdinal);
    };
    std::set<size_t, decltype(upperLess)> active(upperLess);
    std::map<uint64_t, std::pair<const ResolvedFunctionalBin *, uint32_t>>
        activeBins;
    for (size_t index = 0; index != shapes.size(); ++index) {
      const RealShapeEntry &current = shapes[index];
      const bool currentLowerUnbounded =
          current.atom->flags & FunctionalValueAtomLowerUnbounded;
      while (!active.empty() && !currentLowerUnbounded) {
        const size_t candidateIndex = *active.begin();
        const RealShapeEntry &candidate = shapes[candidateIndex];
        if (candidate.atom->flags & FunctionalValueAtomUpperUnbounded)
          break;
        const double candidateHigh = realEndpoint(candidate.atom->realHighBits);
        const double currentLow = realEndpoint(current.atom->realLowBits);
        const bool disjoint =
            candidateHigh < currentLow ||
            (candidateHigh == currentLow &&
             (!(candidate.atom->flags & FunctionalValueAtomUpperInclusive) ||
              !(current.atom->flags & FunctionalValueAtomLowerInclusive)));
        if (!disjoint)
          break;
        active.erase(active.begin());
        auto bin = activeBins.find(candidate.bin->id);
        if (--bin->second.second == 0)
          activeBins.erase(bin);
      }
      auto other = activeBins.begin();
      if (other != activeBins.end() && other->first == current.bin->id)
        ++other;
      if (other != activeBins.end()) {
        left = other->second.first;
        right = current.bin;
        return SearchResult::Found;
      }
      active.insert(index);
      auto bin = activeBins
                     .try_emplace(current.bin->id,
                                  std::make_pair(current.bin, uint32_t{0}))
                     .first;
      ++bin->second.second;
    }
    return SearchResult::None;
  };

  for (const auto &item : schema.resolvedFunctionalItems) {
    if (item.type != type || item.configuration != configuration ||
        item.kind != FunctionalItemKind::Coverpoint ||
        !optionValue(item.id, FunctionalConfigurationOptionOwnerKind::Item,
                     groupDefault))
      continue;
    std::vector<ShapeEntry> shapes;
    std::vector<RealShapeEntry> realShapes;
    uint32_t bitWidth = 0;
    for (const auto &bin : schema.resolvedFunctionalBins) {
      constexpr uint32_t omitted = FunctionalBinDefault |
                                   FunctionalBinDefaultSequence |
                                   FunctionalBinAutomatic | FunctionalBinEmpty;
      if (bin.type != type || bin.configuration != configuration ||
          bin.item != item.id || bin.kind != FunctionalBinKind::State ||
          (bin.flags & omitted))
        continue;
      auto plan = plans.find(bin.id);
      auto valueSet = plan == plans.end()
                          ? valueSets.end()
                          : valueSets.find(plan->second->valueSet);
      if (valueSet == valueSets.end())
        continue;
      if (valueSet->second->kind == FunctionalValueSetKind::Integral)
        bitWidth = valueSet->second->bitWidth;
      for (uint32_t atomIndex = 0; atomIndex != valueSet->second->atomCount;
           ++atomIndex) {
        const auto &atom =
            schema.resolvedFunctionalValueAtoms[valueSet->second->firstAtom +
                                                atomIndex];
        if (valueSet->second->kind == FunctionalValueSetKind::Real) {
          realShapes.push_back({&atom, &bin, valueSet->second->id, atomIndex});
          continue;
        }
        IntegralCoverageShape shape;
        if (makeIntegralCoverageShape(schema, atom, valueSet->second->bitWidth,
                                      valueSet->second->signedness, shape))
          shapes.push_back({std::move(shape), &bin});
      }
    }
    const ResolvedFunctionalBin *left = nullptr;
    const ResolvedFunctionalBin *right = nullptr;
    SearchResult result = shapes.empty()
                              ? SearchResult::None
                              : findOverlap(shapes, bitWidth, left, right);
    if (result == SearchResult::None && !realShapes.empty())
      result = findRealOverlap(std::move(realShapes), left, right);
    if (result == SearchResult::Limit) {
      std::fprintf(stderr,
                   "error: detect_overlap traversal limit exceeded for "
                   "functional coverpoint '%s'\n",
                   item.hierarchy.c_str());
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    if (result == SearchResult::Found)
      std::fprintf(stderr,
                   "warning: functional coverpoint '%s' bins '%s' and '%s' "
                   "overlap\n",
                   item.hierarchy.c_str(), left->name.c_str(),
                   right->name.c_str());
  }
  return TALOS_RT_OK;
}

bool coverage::coverageShapeIntersectsPrefix(
    const IntegralCoverageShape &shape, const std::vector<uint64_t> &prefix,
    int64_t remainingBit, uint32_t bitWidth) {
  if (shape.interval) {
    std::vector<uint64_t> high =
        coveragePrefixHigh(prefix, remainingBit, bitWidth);
    return compareIntegralBitVectors(shape.high, prefix) >= 0 &&
           compareIntegralBitVectors(shape.low, high) <= 0;
  }
  uint32_t freeLimb =
      remainingBit < 0 ? 0 : static_cast<uint32_t>(remainingBit) / 64;
  for (uint32_t ordinal = 0; ordinal != shape.value.size(); ++ordinal) {
    uint64_t assigned = UINT64_MAX;
    if (remainingBit >= 0) {
      if (ordinal < freeLimb)
        assigned = 0;
      else if (ordinal == freeLimb)
        assigned = ~lowBitsMask(static_cast<uint32_t>(remainingBit) % 64 + 1);
    }
    if ((shape.value[ordinal] ^ prefix[ordinal]) & ~shape.wildcard[ordinal] &
        assigned)
      return false;
  }
  return true;
}

/// IEEE 1800-2023 19.5.5-.6 removes complete ordinary sequences containing
/// a finite excluded subsequence. Ordinary goto/nonconsecutive gaps are a
/// regular language, not a finite list of words. Share exclusion prefix and
/// decision graphs per point and prove emptiness by product reachability.
/// Derived graphs are private and do not enter the database identity.
talos_rt_status coverage::deriveTransitionExclusions(
    const talos::coverage::Database &schema, uint64_t typeID,
    const talos::coverage::Digest &configuration,
    std::unordered_set<uint64_t> &suppressedAlternatives,
    std::unordered_set<uint64_t> &emptyBins,
    FunctionalCoverageSetQueryIndex &setQueries) {
  using namespace talos::coverage;
  using Graph = detail::DecisionIndex;
  using Language = detail::TransitionIndex;
  constexpr uint64_t maxDerivationWork = uint64_t{1} << 14;
  uint64_t derivationWork = 0;
  auto consumeWork = [&](uint64_t amount) {
    if (amount > maxDerivationWork - derivationWork)
      return false;
    derivationWork += amount;
    return true;
  };
  suppressedAlternatives.clear();
  emptyBins.clear();
  IndexSet<uint64_t> affectedItems, fourStateTemplates, fourStateItems;
  IndexMap<uint64_t, const ResolvedFunctionalBin *> bins;
  for (const auto &bin : schema.resolvedFunctionalBins) {
    if (bin.type != typeID || bin.configuration != configuration)
      continue;
    if (!bins.emplace(bin.id, &bin).second)
      return TALOS_RT_INVALID_DESIGN;
    if (bin.kind == FunctionalBinKind::Transition &&
        (bin.flags & (FunctionalBinIgnore | FunctionalBinIllegal)))
      affectedItems.insert(bin.item);
  }
  if (affectedItems.empty())
    return TALOS_RT_OK;
  for (const auto &expression : schema.functionalExpressions)
    if (expression.role == FunctionalExpressionRole::CoverpointSample &&
        (expression.flags & FunctionalExpressionCoverpointFourState))
      fourStateTemplates.insert(expression.owner);
  for (const auto &item : schema.resolvedFunctionalItems)
    if (item.type == typeID && item.configuration == configuration &&
        fourStateTemplates.count(item.templateItem))
      fourStateItems.insert(item.id);
  IndexMap<uint64_t, const ResolvedFunctionalValueSet *> valueSets;
  for (const auto &set : schema.resolvedFunctionalValueSets)
    if (set.type == typeID && set.configuration == configuration)
      valueSets.emplace(set.id, &set);
  IndexMap<uint64_t, const TransitionProgram *> programs;
  for (const auto &program : schema.transitionPrograms)
    programs.emplace(program.bin, &program);
  struct Ordinary {
    uint64_t alternative, bin;
    std::vector<Language::Step> steps;
  };
  struct Point {
    uint32_t width = 0;
    CoverageSignedness signedness = CoverageSignedness::NotApplicable;
    std::unique_ptr<Graph> values;
    std::unique_ptr<Language> language;
    IndexMap<uint64_t, Graph::Root> sets;
    IndexMap<uint64_t, Graph::Root> binTerminals;
    std::vector<Ordinary> ordinary;
  };
  IndexMap<uint64_t, Point> points;
  IndexMap<uint64_t, uint64_t> ordinaryCounts, suppressedCounts;
  auto labelFor = [&](Point &point, uint64_t item,
                      const ResolvedFunctionalValueSet &set,
                      Graph::Root &label) -> talos_rt_status {
    if (set.kind != FunctionalValueSetKind::Integral || !set.bitWidth ||
        uint64_t{set.firstAtom} + set.atomCount >
            schema.resolvedFunctionalValueAtoms.size())
      return TALOS_RT_INVALID_DESIGN;
    if (!point.values) {
      if (set.bitWidth == UINT32_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
      point.width = set.bitWidth;
      point.signedness = set.signedness;
      // Known transition sets reject every X/Z sample, so one extra decision
      // bit represents the entire unknown class. It is a legal gap only for
      // a four-state coverpoint. This preserves the original sample domain.
      uint32_t width = point.width + 1;
      point.values = std::make_unique<Graph>(width);
      std::vector<uint64_t> zero(functionalLimbCount(width), 0);
      std::vector<uint64_t> knownWildcard = zero;
      for (uint32_t ordinal = 0; ordinal != point.width / 64; ++ordinal)
        knownWildcard[ordinal] = UINT64_MAX;
      if (point.width % 64)
        knownWildcard[point.width / 64] = lowBitsMask(point.width % 64);
      Graph::Root domain = fourStateItems.count(item)
                               ? 1
                               : point.values->cube(zero, knownWildcard);
      point.language = std::make_unique<Language>(*point.values, width, domain);
    } else if (point.width != set.bitWidth ||
               point.signedness != set.signedness)
      return TALOS_RT_INVALID_DESIGN;
    if (auto found = point.sets.find(set.id); found != point.sets.end()) {
      label = found->second;
      return TALOS_RT_OK;
    }
    label = 0;
    const uint32_t limbs = functionalLimbCount(point.width + 1);
    for (uint32_t ordinal = 0; ordinal != set.atomCount; ++ordinal) {
      if (!consumeWork(uint64_t{set.bitWidth} + 2))
        return TALOS_RT_OUT_OF_RESOURCES;
      const auto &atom =
          schema.resolvedFunctionalValueAtoms[set.firstAtom + ordinal];
      if (atom.valueSet != set.id || atom.ordinal != ordinal)
        return TALOS_RT_INVALID_DESIGN;
      StateCoverageInterval interval;
      Graph::Root root;
      if (makeStateCoverageInterval(schema, set, atom, false, interval)) {
        if (interval.empty)
          continue;
        interval.low.insert(interval.low.begin(), limbs - interval.low.size(),
                            0);
        interval.high.insert(interval.high.begin(),
                             limbs - interval.high.size(), 0);
        root = point.values->interval(interval.low, interval.high);
      } else {
        IntegralCoverageShape shape;
        if (!makeIntegralCoverageShape(schema, atom, set.bitWidth,
                                       set.signedness, shape) ||
            shape.interval)
          return TALOS_RT_INVALID_DESIGN;
        shape.value.resize(limbs, 0);
        shape.wildcard.resize(limbs, 0);
        root = point.values->cube(shape.value, shape.wildcard);
      }
      label = point.values->unite(label, root);
      if (point.values->exhausted())
        return TALOS_RT_OUT_OF_RESOURCES;
    }
    point.sets.emplace(set.id, label);
    return TALOS_RT_OK;
  };
  for (const auto &alternative : schema.resolvedTransitionAlternatives) {
    if (alternative.type != typeID ||
        alternative.configuration != configuration)
      continue;
    auto bin = bins.find(alternative.bin);
    if (bin == bins.end() || bin->second->kind != FunctionalBinKind::Transition)
      return TALOS_RT_INVALID_DESIGN;
    if (!affectedItems.count(bin->second->item))
      continue;
    if (!alternative.stepCount ||
        uint64_t{alternative.firstStep} + alternative.stepCount >
            schema.resolvedTransitionSteps.size())
      return TALOS_RT_INVALID_DESIGN;
    if (!consumeWork(alternative.stepCount))
      return TALOS_RT_OUT_OF_RESOURCES;
    auto program = programs.find(bin->second->templateBin);
    if (program == programs.end() ||
        alternative.templateAlternativeOrdinal >=
            program->second->alternativeCount ||
        uint64_t{program->second->firstAlternative} +
                program->second->alternativeCount >
            schema.transitionAlternatives.size())
      return TALOS_RT_INVALID_DESIGN;
    const auto &definition =
        schema.transitionAlternatives[program->second->firstAlternative +
                                      alternative.templateAlternativeOrdinal];
    if (definition.stepCount > alternative.stepCount ||
        uint64_t{definition.firstStep} + definition.stepCount >
            schema.transitionSteps.size())
      return TALOS_RT_INVALID_DESIGN;
    bool exclusion =
        bin->second->flags & (FunctionalBinIgnore | FunctionalBinIllegal);
    auto &point = points.emplace(bin->second->item).first->second;
    std::vector<Language::Step> steps;
    steps.reserve(alternative.stepCount);
    uint64_t maximumLength = 0, wordCount = 1;
    for (uint32_t ordinal = 0; ordinal != alternative.stepCount; ++ordinal) {
      const auto &step =
          schema.resolvedTransitionSteps[alternative.firstStep + ordinal];
      const auto repetition = resolvedTransitionRepetition(
          schema.transitionSteps, definition, alternative, ordinal);
      auto set = valueSets.find(step.valueSet);
      bool bounded = repetition == TransitionRepetitionKind::Once ||
                     repetition == TransitionRepetitionKind::Consecutive;
      if (step.alternative != alternative.id || step.ordinal != ordinal ||
          (!bounded &&
           (exclusion ||
            (repetition != TransitionRepetitionKind::Goto &&
             repetition != TransitionRepetitionKind::Nonconsecutive))) ||
          !step.lowerBound || step.upperBound < step.lowerBound ||
          step.upperBound == TransitionUnbounded ||
          (repetition == TransitionRepetitionKind::Once &&
           (step.lowerBound != 1 || step.upperBound != 1)) ||
          set == valueSets.end())
        return TALOS_RT_INVALID_DESIGN;
      if (step.upperBound > maxDerivationWork - maximumLength)
        return TALOS_RT_OUT_OF_RESOURCES;
      maximumLength += step.upperBound;
      Graph::Root label;
      talos_rt_status status =
          labelFor(point, bin->second->item, *set->second, label);
      if (status != TALOS_RT_OK)
        return status;
      steps.push_back({label, step.lowerBound, step.upperBound, repetition});
      if (exclusion) {
        uint64_t choices = step.upperBound - step.lowerBound + 1;
        if (wordCount > maxDerivationWork / choices)
          return TALOS_RT_OUT_OF_RESOURCES;
        wordCount *= choices;
      }
    }
    if (!exclusion) {
      ++ordinaryCounts[bin->second->id];
      point.ordinary.push_back(
          {alternative.id, alternative.bin, std::move(steps)});
      continue;
    }
    std::vector<uint64_t> repetitions(steps.size());
    for (uint64_t encoded = 0; encoded != wordCount; ++encoded) {
      uint64_t remainder = encoded, length = 0;
      for (size_t reverse = steps.size(); reverse != 0; --reverse) {
        size_t ordinal = reverse - 1;
        const auto &step = steps[ordinal];
        uint64_t choices = step.upper - step.lower + 1;
        repetitions[ordinal] = step.lower + remainder % choices;
        remainder /= choices;
        length += repetitions[ordinal];
      }
      if (!consumeWork(length))
        return TALOS_RT_OUT_OF_RESOURCES;
      std::vector<Graph::Root> word;
      word.reserve(length);
      for (size_t ordinal = 0; ordinal != steps.size(); ++ordinal)
        word.insert(word.end(), repetitions[ordinal], steps[ordinal].values);
      point.language->addExclusion(word);
      if (point.language->exhausted())
        return TALOS_RT_OUT_OF_RESOURCES;
    }
  }
  for (auto &[item, point] : points) {
    bool projectTerminals = setQueries.needsTransitionValues(item);
    Graph *target = nullptr;
    std::unique_ptr<talos::coverage::detail::DecisionProjectionIndex> image;
    if (projectTerminals) {
      FunctionalCoverageSetQueryIndex::DomainKey domain = {
          static_cast<uint32_t>(FunctionalValueSetKind::Integral), point.width,
          static_cast<uint32_t>(point.signedness), false};
      target = &setQueries.graphFor(domain);
      std::vector<uint32_t> variables(uint64_t{point.width} + 1, UINT32_MAX);
      for (uint32_t variable = 1; variable <= point.width; ++variable)
        variables[variable] = variable - 1;
      image =
          std::make_unique<talos::coverage::detail::DecisionProjectionIndex>(
              *point.values, *target, std::move(variables));
    }
    for (const auto &ordinary : point.ordinary) {
      Graph::Root terminals =
          projectTerminals
              ? point.language->terminalValues(ordinary.steps)
              : (point.language->hasAcceptedWord(ordinary.steps) ? 1 : 0);
      if (point.language->exhausted())
        return TALOS_RT_OUT_OF_RESOURCES;
      if (!terminals) {
        suppressedAlternatives.insert(ordinary.alternative);
        ++suppressedCounts[ordinary.bin];
      }
      if (!projectTerminals)
        continue;
      // Cross selectors use the final values of surviving sequences
      // (19.6.1.1), not the untrimmed authored terminal set. Drop the known
      // sample sentinel and import each shared graph node once per point.
      if (terminals) {
        if (point.values->variable(terminals) != 0 ||
            point.values->child(terminals, true) != 0)
          return TALOS_RT_INVALID_DESIGN;
        terminals = point.values->child(terminals, false);
      }
      auto &combined = point.binTerminals[ordinary.bin];
      combined = target->unite(combined, image->project(terminals));
      if (image->exhausted())
        return TALOS_RT_OUT_OF_RESOURCES;
    }
    for (auto [bin, root] : point.binTerminals)
      setQueries.setTransitionValues(bin, point.width, point.signedness, root);
  }
  for (auto [bin, count] : ordinaryCounts)
    if (suppressedCounts[bin] == count)
      emptyBins.insert(bin);
  return TALOS_RT_OK;
}

talos_rt_status coverage::markStaticallyEmptyStateBins(
    talos::coverage::Database &schema, uint64_t typeID,
    const talos::coverage::Digest &configuration,
    FunctionalCoverageSetQueryIndex &setQueries) {
  using namespace talos::coverage;
  IndexMap<uint64_t, const ResolvedFunctionalBinPlan *> plans;
  for (const auto &plan : schema.resolvedFunctionalBinPlans)
    if (plan.type == typeID && plan.configuration == configuration)
      plans.emplace(plan.bin, &plan);
  IndexMap<uint64_t, const ResolvedFunctionalValueSet *> sets;
  for (const auto &set : schema.resolvedFunctionalValueSets)
    if (set.type == typeID && set.configuration == configuration)
      sets.emplace(set.id, &set);
  auto setFor = [&](uint64_t bin) -> const ResolvedFunctionalValueSet * {
    auto plan = plans.find(bin);
    if (plan == plans.end())
      return nullptr;
    auto set = sets.find(plan->second->valueSet);
    return set == sets.end() ? nullptr : set->second;
  };
  IndexSet<uint64_t> shortRealTemplates;
  for (const auto &expression : schema.functionalExpressions)
    if (expression.role == FunctionalExpressionRole::CoverpointSample &&
        expression.resultKind == FunctionalExpressionResultKind::ShortReal)
      shortRealTemplates.insert(expression.owner);
  IndexSet<uint64_t> shortRealItems;
  for (const auto &item : schema.resolvedFunctionalItems)
    if (item.type == typeID && item.configuration == configuration &&
        shortRealTemplates.count(item.templateItem))
      shortRealItems.insert(item.id);
  struct ItemExclusions {
    const ResolvedFunctionalValueSet *type = nullptr;
    bool numeric = true;
    std::vector<const ResolvedFunctionalValueSet *> sets;
    std::vector<StateCoverageInterval> intervals;
    std::vector<StateCoverageInterval> queries;
  };
  IndexMap<uint64_t, ItemExclusions> exclusionsByItem;
  for (const auto &bin : schema.resolvedFunctionalBins) {
    if (bin.type != typeID || bin.configuration != configuration ||
        !(bin.flags & (FunctionalBinIgnore | FunctionalBinIllegal)) ||
        (bin.flags & FunctionalBinEmpty))
      continue;
    const auto *set = setFor(bin.id);
    // iff gates sampling, not the values removed by an exclusion (19.5.1,
    // 19.5.5-.6). Include guarded exclusions in the coverage denominator.
    if (set)
      exclusionsByItem[bin.item].sets.push_back(set);
  }
  auto sameDomain = [](const auto &left, const auto &right) {
    return left.kind == right.kind && left.bitWidth == right.bitWidth &&
           left.signedness == right.signedness;
  };
  for (auto &[item, exclusions] : exclusionsByItem) {
    exclusions.type = exclusions.sets.front();
    for (const auto *set : exclusions.sets) {
      if (!sameDomain(*set, *exclusions.type)) {
        exclusions.numeric = false;
        break;
      }
      for (uint32_t ordinal = 0; ordinal != set->atomCount; ++ordinal) {
        StateCoverageInterval interval;
        if (!makeStateCoverageInterval(
                schema, *set,
                schema.resolvedFunctionalValueAtoms[set->firstAtom + ordinal],
                shortRealItems.count(item), interval)) {
          exclusions.numeric = false;
          break;
        }
        exclusions.intervals.push_back(std::move(interval));
      }
      if (!exclusions.numeric)
        break;
    }
    if (exclusions.numeric)
      mergeStateCoverageIntervals(exclusions.intervals);
    else
      exclusions.intervals.clear();
  }
  std::vector<size_t> remaining(schema.resolvedFunctionalBins.size(), SIZE_MAX);
  for (size_t binIndex = 0; binIndex != schema.resolvedFunctionalBins.size();
       ++binIndex) {
    auto &bin = schema.resolvedFunctionalBins[binIndex];
    constexpr uint32_t nonContributing =
        FunctionalBinDefault | FunctionalBinIgnore | FunctionalBinIllegal |
        FunctionalBinEmpty;
    if (bin.type != typeID || bin.configuration != configuration ||
        bin.kind != FunctionalBinKind::State || (bin.flags & nonContributing))
      continue;
    const auto *subject = setFor(bin.id);
    if (!subject)
      continue;
    if (!subject->atomCount) {
      bin.flags |= FunctionalBinEmpty;
      continue;
    }
    auto exclusions = exclusionsByItem.find(bin.item);
    if (exclusions == exclusionsByItem.end()) {
      // Real array partitions may contain no values in the sample precision,
      // even without an ignore/illegal declaration (19.5.1, 19.11.1). Scan
      // endpoints once, stopping at the first nonempty interval; no value
      // enumeration or persistent query index is needed.
      if (subject->kind == FunctionalValueSetKind::Real) {
        bool empty = true;
        bool shortReal = shortRealItems.count(bin.item);
        for (uint32_t ordinal = 0; ordinal != subject->atomCount; ++ordinal) {
          StateCoverageInterval interval;
          if (!makeStateCoverageInterval(
                  schema, *subject,
                  schema.resolvedFunctionalValueAtoms[subject->firstAtom +
                                                      ordinal],
                  shortReal, interval) ||
              !interval.empty) {
            empty = false;
            break;
          }
        }
        if (empty)
          bin.flags |= FunctionalBinEmpty;
      }
      continue;
    }
    auto &group = exclusions->second;
    if (group.numeric && sameDomain(*subject, *group.type)) {
      remaining[binIndex] = subject->atomCount;
      for (uint32_t ordinal = 0; ordinal != subject->atomCount; ++ordinal) {
        StateCoverageInterval query;
        if (!makeStateCoverageInterval(
                schema, *subject,
                schema
                    .resolvedFunctionalValueAtoms[subject->firstAtom + ordinal],
                shortRealItems.count(bin.item), query)) {
          remaining[binIndex] = SIZE_MAX;
          break;
        }
        if (query.empty)
          --remaining[binIndex];
        else {
          query.bin = binIndex;
          group.queries.push_back(std::move(query));
        }
      }
      if (remaining[binIndex] != SIZE_MAX)
        continue;
    }
    // Reuse frozen symbolic unions for general cubes. Do not rebuild or
    // rescan all exclusion atoms for each ordinary bin.
    uint64_t cardinality = setQueries.cardinality(bin.id, 1, {});
    if (setQueries.status != TALOS_RT_OK)
      return setQueries.status;
    if (!cardinality)
      bin.flags |= FunctionalBinEmpty;
  }
  // Sort all queries once and sweep the canonical union. Each atom and
  // endpoint is visited a bounded number of times, O(total numeric key bytes).
  for (auto &[item, group] : exclusionsByItem) {
    if (!group.numeric)
      continue;
    detail::sortByKey(
        group.queries.begin(), group.queries.end(),
        [](const auto &query) -> const auto & { return query.low; });
    size_t position = 0;
    for (const auto &query : group.queries) {
      while (position != group.intervals.size() &&
             group.intervals[position].high < query.low)
        ++position;
      if (remaining[query.bin] != SIZE_MAX &&
          position != group.intervals.size() &&
          group.intervals[position].low <= query.low &&
          query.high <= group.intervals[position].high)
        --remaining[query.bin];
    }
  }
  for (size_t bin = 0; bin != remaining.size(); ++bin)
    if (remaining[bin] == 0)
      schema.resolvedFunctionalBins[bin].flags |= FunctionalBinEmpty;
  return TALOS_RT_OK;
}
