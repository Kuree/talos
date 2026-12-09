//===- CoverageFunctionalTypes.cpp - Resolved functional types ------------===//
//
// Resolved functional coverage types: creation, binding to a covergroup
// instance and type configurations.
//
//===----------------------------------------------------------------------===//

#include "CoverageShared.h"

using namespace talos::runtime::coverage;

talos_rt_status
coverage::validateFunctionalTypeOptionOwner(CoverageState &coverage,
                                            uint64_t typeID, uint64_t itemID) {
  talos_rt_status status = ensureFunctionalConstructionSchemas(coverage);
  if (status != TALOS_RT_OK)
    return status;
  if (!coverage.constructionSchemas->types.count(typeID))
    return TALOS_RT_INVALID_DESIGN;
  if (itemID) {
    auto item = coverage.constructionSchemas->items.find(itemID);
    if (item == coverage.constructionSchemas->items.end() ||
        item->second.type != typeID)
      return TALOS_RT_INVALID_DESIGN;
  }
  return TALOS_RT_OK;
}

namespace {

talos_rt_status applyFunctionalTypeOptions(CoverageState &coverage,
                                           uint64_t typeID,
                                           FunctionalCoverageTypeState &type) {
  auto overrides = coverage.typeOptions.find(typeID);
  if (overrides == coverage.typeOptions.end())
    return TALOS_RT_OK;
  const FunctionalCoverageTypeOptions &options = overrides->second;
  if (options.goal)
    type.typeGoal = *options.goal;
  if (options.weight)
    type.typeWeight = *options.weight;
  if (options.mergeInstances)
    type.mergeInstances = *options.mergeInstances;
  if (type.items.size() != type.typeItemGoals.size() ||
      type.items.size() != type.typeItemWeights.size() || !type.queryMetadata ||
      type.queryMetadata->items.size() != type.items.size())
    return TALOS_RT_INVALID_DESIGN;
  for (size_t index = 0; index != type.items.size(); ++index) {
    const auto *resolved = &type.queryMetadata->items[index];
    if (auto goal = options.itemGoals.find(resolved->templateItem);
        goal != options.itemGoals.end())
      type.typeItemGoals[index] = goal->second;
    if (auto weight = options.itemWeights.find(resolved->templateItem);
        weight != options.itemWeights.end())
      type.typeItemWeights[index] = weight->second;
  }
  return TALOS_RT_OK;
}

talos_rt_status
prepareFunctionalSampleMetadata(const talos::coverage::Database &schema,
                                uint64_t typeID,
                                const FunctionalCoverageTypeState &type,
                                FunctionalCoverageQueryMetadata &metadata);

talos_rt_status createResolvedFunctionalType(
    CoverageState &coverage, const talos::coverage::Database &schema,
    uint64_t typeID, const talos::coverage::Digest &configuration,
    FunctionalCoverageTypeState &result) {
  FunctionalCoverageTypeState type;
  type.configuration = configuration;
  auto metadata = std::make_shared<FunctionalCoverageQueryMetadata>();
  FunctionalCoverageSetQueryIndex setQueries(schema, typeID, configuration);
  metadata->templates = coverage.constructionSchemas;
  using namespace talos::coverage;
  const auto optionsByOwner = detail::groupRecords(
      schema.functionalConfigurationOptions, [](const auto &option) {
        return std::make_tuple(option.type, option.configuration,
                               option.ownerKind, option.owner);
      });
  auto optionsFor = [&](FunctionalConfigurationOptionOwnerKind ownerKind,
                        uint64_t owner) -> const auto & {
    return detail::lookupRows(
        optionsByOwner,
        std::make_tuple(typeID, configuration, ownerKind, owner));
  };
  const auto &groupOptions =
      optionsFor(FunctionalConfigurationOptionOwnerKind::Group, typeID);
  IndexMap<uint64_t, const ResolvedFunctionalBinPlan *> binPlans;
  for (const auto &plan : schema.resolvedFunctionalBinPlans)
    if (plan.type == typeID && plan.configuration == configuration)
      binPlans.emplace(plan.bin, &plan);
  IndexSet<uint64_t> excludedEntities;
  for (const auto &entry : schema.exclusions)
    if (entry.metric == MetricKind::Functional)
      excludedEntities.insert(entry.entity);
  std::unordered_set<uint64_t> emptyTransitionBins;
  talos_rt_status transitionExclusionStatus = deriveTransitionExclusions(
      schema, typeID, configuration, type.suppressedTransitionAlternatives,
      emptyTransitionBins, setQueries);
  if (transitionExclusionStatus != TALOS_RT_OK)
    return transitionExclusionStatus;
  std::unordered_set<uint64_t> transitionBinsWithAlternatives;
  for (const auto &alternative : schema.resolvedTransitionAlternatives)
    if (alternative.type == typeID &&
        alternative.configuration == configuration)
      transitionBinsWithAlternatives.insert(alternative.bin);
  size_t verifiedEmptyTransitionBins = 0;
  for (const auto &bin : schema.resolvedFunctionalBins) {
    if (bin.type != typeID || bin.configuration != configuration ||
        bin.kind != talos::coverage::FunctionalBinKind::Transition ||
        (bin.flags & (talos::coverage::FunctionalBinIgnore |
                      talos::coverage::FunctionalBinIllegal)) ||
        !transitionBinsWithAlternatives.count(bin.id))
      continue;
    bool empty = emptyTransitionBins.count(bin.id);
    if (bool(bin.flags & talos::coverage::FunctionalBinEmpty) != empty)
      return TALOS_RT_INVALID_DESIGN;
    verifiedEmptyTransitionBins += empty;
  }
  if (verifiedEmptyTransitionBins != emptyTransitionBins.size())
    return TALOS_RT_INVALID_DESIGN;
  for (const auto &option : groupOptions) {
    if (option.type != typeID || option.configuration != configuration ||
        option.owner != typeID ||
        option.ownerKind !=
            talos::coverage::FunctionalConfigurationOptionOwnerKind::Group)
      continue;
    using Option = talos::coverage::FunctionalConfigurationOptionKind;
    using Scope = talos::coverage::FunctionalOptionScopeKind;
    if (option.scope == Scope::Instance && option.option == Option::Goal) {
      if (option.value > 100)
        return TALOS_RT_INVALID_DESIGN;
      type.instanceGoal = static_cast<uint32_t>(option.value);
    } else if (option.scope == Scope::Instance &&
               option.option == Option::Weight) {
      if (option.value > UINT32_MAX)
        return TALOS_RT_INVALID_DESIGN;
      type.instanceWeight = static_cast<uint32_t>(option.value);
    } else if (option.scope == Scope::Instance &&
               option.option == Option::GetInstCoverage) {
      if (option.value > 1)
        return TALOS_RT_INVALID_DESIGN;
      type.getInstCoverage = option.value != 0;
    } else if (option.scope == Scope::Instance &&
               option.option == Option::PerInstance) {
      metadata->groupOptions.perInstance = option.value != 0;
    } else if (option.scope == Scope::Instance &&
               option.option == Option::AutoBinMax) {
      metadata->groupOptions.autoBinMax = option.value;
    } else if (option.scope == Scope::Instance &&
               option.option == Option::DetectOverlap) {
      metadata->groupOptions.detectOverlap = option.value != 0;
    } else if (option.scope == Scope::Instance &&
               option.option == Option::CrossRetainAutoBins) {
      metadata->groupOptions.crossRetainAutoBins = option.value != 0;
    } else if (option.scope == Scope::Instance &&
               option.option == Option::CrossNumPrintMissing) {
      type.groupCrossNumPrintMissing = option.value;
    } else if (option.scope == Scope::Type && option.option == Option::Goal) {
      if (option.value > 100)
        return TALOS_RT_INVALID_DESIGN;
      type.typeGoal = static_cast<uint32_t>(option.value);
    } else if (option.scope == Scope::Type && option.option == Option::Weight) {
      if (option.value > UINT32_MAX)
        return TALOS_RT_INVALID_DESIGN;
      type.typeWeight = static_cast<uint32_t>(option.value);
    } else if (option.scope == Scope::Type &&
               option.option == Option::MergeInstances) {
      if (option.value > 1)
        return TALOS_RT_INVALID_DESIGN;
      type.mergeInstances = option.value != 0;
    } else if (option.scope == Scope::Type &&
               option.option == Option::DistributeFirst) {
      if (option.value > 1)
        return TALOS_RT_INVALID_DESIGN;
      type.distributeFirst = option.value != 0;
    } else if (option.scope == Scope::Type && option.option == Option::Strobe) {
      if (option.value > 1)
        return TALOS_RT_INVALID_DESIGN;
      type.strobe = option.value != 0;
    }
  }
  std::vector<const talos::coverage::ResolvedFunctionalItem *> items;
  for (const auto &item : schema.resolvedFunctionalItems)
    if (item.type == typeID && item.configuration == type.configuration)
      items.push_back(&item);
  sortByKey(items.begin(), items.end(),
            [](const auto *item) { return item->ordinal; });
  metadata->itemBins.resize(items.size());
  uint64_t groupAtLeast = 1;
  for (const auto &option : groupOptions)
    if (option.type == typeID && option.configuration == configuration &&
        option.owner == typeID &&
        option.ownerKind ==
            talos::coverage::FunctionalConfigurationOptionOwnerKind::Group &&
        option.scope == talos::coverage::FunctionalOptionScopeKind::Instance &&
        option.option ==
            talos::coverage::FunctionalConfigurationOptionKind::AtLeast)
      groupAtLeast = option.value;
  for (const auto *item : items) {
    const auto &itemOptions =
        optionsFor(FunctionalConfigurationOptionOwnerKind::Item, item->id);
    const bool nonAggregating =
        (item->flags & talos::coverage::FunctionalItemNonAggregating) != 0;
    auto constructionOptions = metadata->groupOptions;
    for (const auto &option : itemOptions) {
      if (option.scope != FunctionalOptionScopeKind::Instance)
        continue;
      using Option = FunctionalConfigurationOptionKind;
      if (option.option == Option::AutoBinMax)
        constructionOptions.autoBinMax = option.value;
      else if (option.option == Option::DetectOverlap)
        constructionOptions.detectOverlap = option.value != 0;
      else if (option.option == Option::CrossRetainAutoBins)
        constructionOptions.crossRetainAutoBins = option.value != 0;
    }
    metadata->itemOptions.push_back(constructionOptions);
    if (!nonAggregating) {
      auto alias = metadata->inheritedItemPositions.emplace(
          std::make_pair(item->name, static_cast<uint32_t>(item->kind)),
          type.items.size());
      if (!alias.second)
        alias.first->second = SIZE_MAX;
    }
    metadata->itemPositions.emplace(item->id, type.items.size());
    metadata->templateItemPositions.emplace(item->templateItem,
                                            type.items.size());
    metadata->items.push_back(*item);
    type.items.push_back(item->id);
    type.itemAggregating.push_back(nonAggregating ? 0 : 1);
    type.itemGoals.push_back(item->goal);
    type.itemWeights.push_back(nonAggregating ? 0 : item->weight);
    uint64_t itemAtLeast = groupAtLeast;
    for (const auto &option : itemOptions)
      if (option.type == typeID && option.configuration == configuration &&
          option.owner == item->id &&
          option.ownerKind ==
              talos::coverage::FunctionalConfigurationOptionOwnerKind::Item &&
          option.scope ==
              talos::coverage::FunctionalOptionScopeKind::Instance &&
          option.option ==
              talos::coverage::FunctionalConfigurationOptionKind::AtLeast)
        itemAtLeast = option.value;
    for (const auto &option : itemOptions)
      if (option.type == typeID && option.configuration == configuration &&
          option.owner == item->id &&
          option.ownerKind ==
              talos::coverage::FunctionalConfigurationOptionOwnerKind::Item &&
          option.scope ==
              talos::coverage::FunctionalOptionScopeKind::Instance &&
          option.option == talos::coverage::FunctionalConfigurationOptionKind::
                               CrossNumPrintMissing) {
        if (item->kind != talos::coverage::FunctionalItemKind::Cross)
          return TALOS_RT_INVALID_DESIGN;
        type.crossNumPrintMissing[item->templateItem] = option.value;
        type.explicitCrossNumPrintMissingItems.insert(item->templateItem);
      }
    type.itemAtLeast.push_back(itemAtLeast);
    uint32_t typeGoal = 100;
    uint32_t typeWeight = 1;
    for (const auto &option : itemOptions) {
      if (option.type != typeID || option.configuration != configuration ||
          option.owner != item->id ||
          option.ownerKind !=
              talos::coverage::FunctionalConfigurationOptionOwnerKind::Item ||
          option.scope != talos::coverage::FunctionalOptionScopeKind::Type)
        continue;
      if (option.option ==
          talos::coverage::FunctionalConfigurationOptionKind::Goal) {
        if (option.value > 100)
          return TALOS_RT_INVALID_DESIGN;
        typeGoal = static_cast<uint32_t>(option.value);
      } else if (option.option ==
                 talos::coverage::FunctionalConfigurationOptionKind::Weight) {
        if (option.value > UINT32_MAX)
          return TALOS_RT_INVALID_DESIGN;
        typeWeight = static_cast<uint32_t>(option.value);
      }
    }
    type.typeItemGoals.push_back(typeGoal);
    type.typeItemWeights.push_back(nonAggregating ? 0 : typeWeight);
  }
  for (const auto &bin : schema.resolvedFunctionalBins) {
    if (bin.type != typeID || bin.configuration != type.configuration)
      continue;
    auto plan = binPlans.find(bin.id);
    uint32_t flags = bin.flags;
    bool excluded = excludedEntities.count(bin.id) ||
                    excludedEntities.count(bin.templateBin);
    type.bins.push_back(
        {bin.id, bin.templateBin, bin.item,
         plan == binPlans.end() ? uint64_t{0} : plan->second->valueSet,
         bin.atLeast, bin.kind, flags, 0, false, excluded});
    auto position = metadata->itemPositions.find(bin.item);
    if (position == metadata->itemPositions.end())
      return TALOS_RT_INVALID_DESIGN;
    metadata->itemBins[position->second].push_back(metadata->bins.size());
    metadata->binPositions.emplace(bin.id, metadata->bins.size());
    metadata->bins.push_back(bin);
  }
  PreparedFunctionalConstruction selectionIndex;
  initializeSelectionIndex(selectionIndex, schema, setQueries, typeID,
                           configuration,
                           type.suppressedTransitionAlternatives);
  const uint64_t selectorResolutionLimit =
      talos::coverage::ParseLimits{}.maxRecords;
  uint64_t explicitRectangleCount = 0;
  uint64_t explicitRectangleBinEntryCount = 0;
  IndexMap<uint64_t, const talos::coverage::CrossPlan *> staticCrossPlans;
  for (const auto &plan : schema.crossPlans)
    staticCrossPlans.emplace(plan.item, &plan);
  IndexMap<uint64_t, const talos::coverage::CrossSelectorNode *> selectors;
  for (const auto &selector : schema.crossSelectorNodes)
    selectors.emplace(selector.id, &selector);
  IndexMap<std::pair<uint64_t, uint64_t>, size_t> crossBins;
  for (size_t index = 0; index != metadata->bins.size(); ++index) {
    const auto &bin = metadata->bins[index];
    if (bin.kind == talos::coverage::FunctionalBinKind::Cross)
      crossBins.emplace(std::make_pair(bin.item, bin.templateBin), index);
  }
  IndexMap<std::pair<uint64_t, uint64_t>,
           const talos::coverage::ResolvedCrossSelectorBinding *>
      bindings;
  for (const auto &binding : schema.resolvedCrossSelectorBindings)
    if (binding.type == typeID && binding.configuration == configuration)
      bindings.emplace(std::make_pair(binding.cross, binding.node), &binding);
  for (const auto &set : schema.resolvedFunctionalValueSets)
    if (set.type == typeID && set.configuration == configuration)
      metadata->valueSets.emplace(set.id, &set);
  for (const auto &plan : schema.resolvedCrossPlans) {
    if (plan.type != typeID || plan.configuration != type.configuration)
      continue;
    auto itemPosition = metadata->itemPositions.find(plan.cross);
    if (itemPosition == metadata->itemPositions.end())
      return TALOS_RT_INVALID_DESIGN;
    const auto *item = &metadata->items[itemPosition->second];
    auto staticPlanPosition = staticCrossPlans.find(item->templateItem);
    if (item->kind != talos::coverage::FunctionalItemKind::Cross ||
        staticPlanPosition == staticCrossPlans.end())
      return TALOS_RT_INVALID_DESIGN;
    const auto *staticPlan = staticPlanPosition->second;
    if ((plan.retainAutoPolicy !=
             talos::coverage::CrossRetainAutoPolicy::Retain &&
         plan.retainAutoPolicy !=
             talos::coverage::CrossRetainAutoPolicy::Discard) ||
        uint64_t{staticPlan->firstTarget} + staticPlan->targetCount >
            schema.crossTargets.size() ||
        uint64_t{staticPlan->firstBin} + staticPlan->binCount >
            schema.crossBins.size() ||
        uint64_t{plan.firstAutomaticBinCountLimb} +
                plan.automaticBinCountLimbCount >
            schema.resolvedCrossAutomaticBinCountLimbs.size())
      return TALOS_RT_INVALID_DESIGN;
    FunctionalCoverageCrossState cross;
    cross.id = item->id;
    cross.templateItem = item->templateItem;
    cross.automaticBinCount.insert(
        cross.automaticBinCount.end(),
        schema.resolvedCrossAutomaticBinCountLimbs.begin() +
            plan.firstAutomaticBinCountLimb,
        schema.resolvedCrossAutomaticBinCountLimbs.begin() +
            plan.firstAutomaticBinCountLimb + plan.automaticBinCountLimbCount);
    cross.automaticRoot = plan.rootNode;
    cross.atLeast = type.itemAtLeast[itemPosition->second];
    cross.excluded = excludedEntities.count(item->id) ||
                     excludedEntities.count(item->templateItem);
    IndexMap<uint64_t, uint32_t> targetOrdinals;
    for (uint32_t ordinal = 0; ordinal != staticPlan->targetCount; ++ordinal) {
      const auto &target =
          schema.crossTargets[staticPlan->firstTarget + ordinal];
      auto resolvedTarget = metadata->templateItemPositions.find(target.target);
      if (target.cross != item->templateItem || target.ordinal != ordinal ||
          resolvedTarget == metadata->templateItemPositions.end() ||
          metadata->items[resolvedTarget->second].kind !=
              talos::coverage::FunctionalItemKind::Coverpoint)
        return TALOS_RT_INVALID_DESIGN;
      cross.targets.push_back(metadata->items[resolvedTarget->second].id);
      targetOrdinals.emplace(target.target, ordinal);
    }
    for (uint32_t binOrdinal = 0; binOrdinal != staticPlan->binCount;
         ++binOrdinal) {
      const auto &crossBin =
          schema.crossBins[staticPlan->firstBin + binOrdinal];
      auto selectorPosition = selectors.find(crossBin.rootSelector);
      auto resolvedBinPosition = crossBins.find({cross.id, crossBin.bin});
      CrossSelectorDNF alternatives;
      if (crossBin.cross != item->templateItem ||
          selectorPosition == selectors.end() ||
          selectorPosition->second->cross != item->templateItem ||
          resolvedBinPosition == crossBins.end())
        return TALOS_RT_INVALID_DESIGN;
      const auto *selector = selectorPosition->second;
      const auto *resolvedBin = &metadata->bins[resolvedBinPosition->second];
      FunctionalCoverageCrossState::ExplicitBin explicitBin;
      explicitBin.bin = resolvedBin->id;
      if (crossSelectorUsesWith(schema, *selector, setQueries)) {
        auto kernel = selectionKernel(selectionIndex, *staticPlan);
        if (!kernel->check())
          return kernel->status;
        auto selected = kernel->select(*selector, cross.id, 0);
        selected = kernel->relation->intersect(
            selected, kernel->binImage->project(kernel->universe));
        if (!kernel->check())
          return kernel->status;
        explicitBin.selectionRoot = kernel->sampleRoot(selected);
        if (!kernel->check())
          return kernel->status;
        explicitBin.selection = kernel->sampleSelection;
      } else {
        const bool usesSet =
            crossSelectorUsesSet(schema, *selector, setQueries);
        talos_rt_status selectorStatus = decodeCrossSelectorDNF(
            schema, *selector, talos::coverage::ParseLimits{}.maxRecords,
            alternatives, usesSet);
        if (selectorStatus != TALOS_RT_OK)
          return selectorStatus;
        for (const CrossSelectorConjunction &terms : alternatives) {
          FunctionalCoverageCrossState::Rectangle rectangle;
          IndexMap<uint32_t, std::vector<uint64_t>> constraints;
          uint64_t rectangleBinEntryCount = 0;
          for (const CrossSelectorTerm &term : terms) {
            const auto *condition = term.condition;
            auto targetOrdinal = targetOrdinals.find(condition->target);
            if (targetOrdinal == targetOrdinals.end())
              return TALOS_RT_INVALID_DESIGN;
            const auto *staticTarget =
                &schema.crossTargets[staticPlan->firstTarget +
                                     targetOrdinal->second];

            const talos::coverage::ResolvedFunctionalValueSet *selectedSet =
                nullptr;
            if (condition->valueSet) {
              auto binding = bindings.find({cross.id, condition->id});
              if (binding == bindings.end())
                return TALOS_RT_INVALID_DESIGN;
              auto set = metadata->valueSets.find(binding->second->valueSet);
              if (set == metadata->valueSets.end())
                return TALOS_RT_INVALID_DESIGN;
              selectedSet = set->second;
            }

            std::vector<uint64_t> selectedBins;
            const uint64_t targetItem = cross.targets[staticTarget->ordinal];
            auto targetPosition = metadata->itemPositions.find(targetItem);
            for (size_t binIndex : metadata->itemBins[targetPosition->second]) {
              const auto &candidate = type.bins[binIndex];
              constexpr uint32_t omitted =
                  talos::coverage::FunctionalBinDefault |
                  talos::coverage::FunctionalBinDefaultSequence |
                  talos::coverage::FunctionalBinIgnore |
                  talos::coverage::FunctionalBinIllegal |
                  talos::coverage::FunctionalBinEmpty;
              if (candidate.flags & omitted)
                continue;
              bool selected =
                  !condition->bin || candidate.templateBin == condition->bin;
              if (selected && selectedSet) {
                bool intersects = false;
                talos_rt_status status =
                    resolvedFunctionalBinIntersectsValueSet(
                        schema, typeID, configuration, candidate.id,
                        *selectedSet, type.suppressedTransitionAlternatives,
                        setQueries, intersects);
                if (status != TALOS_RT_OK)
                  return status;
                selected = intersects;
              }
              if (term.negated)
                selected = !selected;
              if (selected) {
                if (explicitRectangleBinEntryCount > selectorResolutionLimit ||
                    rectangleBinEntryCount >
                        selectorResolutionLimit -
                            explicitRectangleBinEntryCount ||
                    selectedBins.size() >= selectorResolutionLimit -
                                               explicitRectangleBinEntryCount -
                                               rectangleBinEntryCount)
                  return TALOS_RT_OUT_OF_RESOURCES;
                selectedBins.push_back(candidate.id);
              }
            }
            sortByKey(selectedBins.begin(), selectedBins.end(),
                      [](uint64_t bin) { return bin; });
            auto position = constraints.find(staticTarget->ordinal);
            if (position != constraints.end()) {
              // Intersect in place so a third vector cannot evade the aggregate
              // payload budget while the existing and candidate vectors live.
              auto &existing = position->second;
              const size_t oldSize = existing.size();
              size_t left = 0;
              size_t right = 0;
              size_t output = 0;
              while (left != existing.size() && right != selectedBins.size()) {
                if (existing[left] < selectedBins[right]) {
                  ++left;
                } else if (selectedBins[right] < existing[left]) {
                  ++right;
                } else {
                  existing[output++] = existing[left++];
                  ++right;
                }
              }
              existing.resize(output);
              rectangleBinEntryCount -= oldSize - output;
            } else {
              rectangleBinEntryCount += selectedBins.size();
              constraints.emplace(staticTarget->ordinal,
                                  std::move(selectedBins));
            }
          }
          const bool significant = std::all_of(
              constraints.begin(), constraints.end(),
              [](const auto &entry) { return !entry.second.empty(); });
          if (!significant)
            continue;
          if (explicitRectangleCount >= selectorResolutionLimit ||
              rectangleBinEntryCount >
                  selectorResolutionLimit - explicitRectangleBinEntryCount)
            return TALOS_RT_OUT_OF_RESOURCES;
          for (auto &[targetOrdinal, selectedBins] : constraints)
            rectangle.constraints.push_back(
                {targetOrdinal, std::move(selectedBins)});
          ++explicitRectangleCount;
          explicitRectangleBinEntryCount += rectangleBinEntryCount;
          explicitBin.alternatives.push_back(std::move(rectangle));
        }
        if (usesSet) {
          std::vector<std::vector<uint64_t>> targetBins(cross.targets.size());
          for (size_t targetOrdinal = 0; targetOrdinal != cross.targets.size();
               ++targetOrdinal) {
            auto targetPosition =
                metadata->itemPositions.find(cross.targets[targetOrdinal]);
            for (size_t binIndex : metadata->itemBins[targetPosition->second]) {
              const auto &candidate = type.bins[binIndex];
              constexpr uint32_t omitted =
                  talos::coverage::FunctionalBinDefault |
                  talos::coverage::FunctionalBinDefaultSequence |
                  talos::coverage::FunctionalBinIgnore |
                  talos::coverage::FunctionalBinIllegal |
                  talos::coverage::FunctionalBinEmpty;
              if (!(candidate.flags & omitted))
                targetBins[targetOrdinal].push_back(candidate.id);
            }
            sortByKey(targetBins[targetOrdinal].begin(),
                      targetBins[targetOrdinal].end(),
                      [](uint64_t bin) { return bin; });
          }
          std::vector<std::vector<uint64_t>> candidates;
          selectorStatus = resolvedCrossSelectorSetCandidates(
              schema, typeID, configuration, cross.id, *selector, targetBins,
              type.suppressedTransitionAlternatives, setQueries, candidates);
          if (selectorStatus != TALOS_RT_OK)
            return selectorStatus;
          for (const auto &tuple : candidates) {
            if (explicitRectangleCount >= selectorResolutionLimit ||
                tuple.size() >
                    selectorResolutionLimit - explicitRectangleBinEntryCount)
              return TALOS_RT_OUT_OF_RESOURCES;
            FunctionalCoverageCrossState::Rectangle rectangle;
            for (size_t ordinal = 0; ordinal != tuple.size(); ++ordinal)
              rectangle.constraints.push_back(
                  {static_cast<uint32_t>(ordinal), {tuple[ordinal]}});
            ++explicitRectangleCount;
            explicitRectangleBinEntryCount += tuple.size();
            explicitBin.alternatives.push_back(std::move(rectangle));
          }
        }
      }
      cross.explicitBins.push_back(std::move(explicitBin));
    }
    metadata->crossPositions.emplace(cross.id, type.crosses.size());
    type.crosses.push_back(std::move(cross));
  }
  for (const auto &option : schema.functionalConfigurationOptions)
    if (option.type == typeID && option.configuration == configuration &&
        option.ownerKind ==
            talos::coverage::FunctionalConfigurationOptionOwnerKind::Item &&
        option.scope == talos::coverage::FunctionalOptionScopeKind::Instance &&
        option.option ==
            talos::coverage::FunctionalConfigurationOptionKind::AtLeast)
      metadata->explicitAtLeastItems.insert(option.owner);
  talos_rt_status sampleStatus =
      prepareFunctionalSampleMetadata(schema, typeID, type, *metadata);
  if (sampleStatus != TALOS_RT_OK)
    return sampleStatus;
  type.queryMetadata = std::move(metadata);
  talos_rt_status typeOptionStatus =
      applyFunctionalTypeOptions(coverage, typeID, type);
  if (typeOptionStatus != TALOS_RT_OK)
    return typeOptionStatus;
  talos_rt_status overlapStatus =
      emitFunctionalOverlapWarnings(schema, typeID, configuration);
  if (overlapStatus != TALOS_RT_OK)
    return overlapStatus;
  result = std::move(type);
  return TALOS_RT_OK;
}

talos_rt_status ensureFunctionalConfigurationSchemas(CoverageState &coverage);

} // namespace

talos_rt_status coverage::bindResolvedFunctionalType(
    CoverageState &coverage, uint64_t typeID,
    const talos::coverage::Digest &configuration,
    FunctionalCoverageTypeState *&result) {
  FunctionalCoverageTypeKey key{typeID, configuration};
  auto found = coverage.types.find(key);
  if (found != coverage.types.end()) {
    result = &found->second;
    return TALOS_RT_OK;
  }
  if (!coverage.schema)
    return TALOS_RT_INVALID_DESIGN;
  indexFunctionalConfigurations(coverage);
  if (!coverage.configurationKeys.count(key))
    return TALOS_RT_INVALID_DESIGN;
  talos_rt_status status = ensureFunctionalConfigurationSchemas(coverage);
  if (status != TALOS_RT_OK)
    return status;
  auto bundle = coverage.loadedConfigurationSchemas->configurations.find(key);
  if (bundle == coverage.loadedConfigurationSchemas->configurations.end())
    return TALOS_RT_INVALID_DESIGN;
  FunctionalCoverageTypeState type;
  status = createResolvedFunctionalType(coverage, *bundle->second, typeID,
                                        configuration, type);
  if (status != TALOS_RT_OK)
    return status;
  type.configurationSchema = bundle->second;
  auto insertion = coverage.types.emplace(key, std::move(type));
  result = &insertion.first->second;
  return TALOS_RT_OK;
}

namespace {

// Prepare all allocation and rebasing before publishing either metadata or
// runtime cache state. Growing global columns geometrically gives amortized
// linear work across all constructors, including vector relocations.
template <typename T>
bool prepareConfigurationColumn(std::vector<T> &destination,
                                const std::vector<T> &bundle,
                                std::vector<T> &prepared) {
  const size_t limit =
      std::min<uint64_t>(UINT32_MAX, talos::coverage::ParseLimits{}.maxRecords);
  if (destination.size() > limit || bundle.size() > limit - destination.size())
    return false;
  prepared = bundle;
  const size_t required = destination.size() + bundle.size();
  if (required > destination.capacity())
    destination.reserve(
        std::max(required, std::min(limit, destination.capacity() * 2)));
  return true;
}

talos_rt_status
prepareConfigurationAppend(talos::coverage::Database &destination,
                           const talos::coverage::Database &bundle,
                           talos::coverage::Database &prepared) {
  if (!prepareConfigurationColumn(destination.functionalConfigurations,
                                  bundle.functionalConfigurations,
                                  prepared.functionalConfigurations) ||
      !prepareConfigurationColumn(destination.functionalConfigurationOptions,
                                  bundle.functionalConfigurationOptions,
                                  prepared.functionalConfigurationOptions) ||
      !prepareConfigurationColumn(destination.resolvedFunctionalItems,
                                  bundle.resolvedFunctionalItems,
                                  prepared.resolvedFunctionalItems) ||
      !prepareConfigurationColumn(destination.resolvedFunctionalBins,
                                  bundle.resolvedFunctionalBins,
                                  prepared.resolvedFunctionalBins) ||
      !prepareConfigurationColumn(destination.resolvedTransitionAlternatives,
                                  bundle.resolvedTransitionAlternatives,
                                  prepared.resolvedTransitionAlternatives) ||
      !prepareConfigurationColumn(destination.resolvedTransitionExpansionGroups,
                                  bundle.resolvedTransitionExpansionGroups,
                                  prepared.resolvedTransitionExpansionGroups) ||
      !prepareConfigurationColumn(destination.resolvedTransitionSteps,
                                  bundle.resolvedTransitionSteps,
                                  prepared.resolvedTransitionSteps) ||
      !prepareConfigurationColumn(destination.resolvedCrossPlans,
                                  bundle.resolvedCrossPlans,
                                  prepared.resolvedCrossPlans) ||
      !prepareConfigurationColumn(
          destination.resolvedCrossAutomaticBinCountLimbs,
          bundle.resolvedCrossAutomaticBinCountLimbs,
          prepared.resolvedCrossAutomaticBinCountLimbs) ||
      !prepareConfigurationColumn(destination.resolvedCrossAutomaticNodes,
                                  bundle.resolvedCrossAutomaticNodes,
                                  prepared.resolvedCrossAutomaticNodes) ||
      !prepareConfigurationColumn(destination.resolvedCrossAutomaticEdges,
                                  bundle.resolvedCrossAutomaticEdges,
                                  prepared.resolvedCrossAutomaticEdges) ||
      !prepareConfigurationColumn(destination.resolvedCrossSelectorBindings,
                                  bundle.resolvedCrossSelectorBindings,
                                  prepared.resolvedCrossSelectorBindings) ||
      !prepareConfigurationColumn(destination.resolvedFunctionalValueSets,
                                  bundle.resolvedFunctionalValueSets,
                                  prepared.resolvedFunctionalValueSets) ||
      !prepareConfigurationColumn(destination.resolvedFunctionalValueAtoms,
                                  bundle.resolvedFunctionalValueAtoms,
                                  prepared.resolvedFunctionalValueAtoms) ||
      !prepareConfigurationColumn(destination.resolvedFunctionalValueLimbs,
                                  bundle.resolvedFunctionalValueLimbs,
                                  prepared.resolvedFunctionalValueLimbs) ||
      !prepareConfigurationColumn(destination.resolvedFunctionalBinPlans,
                                  bundle.resolvedFunctionalBinPlans,
                                  prepared.resolvedFunctionalBinPlans) ||
      !prepareConfigurationColumn(destination.resolvedFunctionalBinGroups,
                                  bundle.resolvedFunctionalBinGroups,
                                  prepared.resolvedFunctionalBinGroups) ||
      !prepareConfigurationColumn(destination.resolvedFunctionalTupleSets,
                                  bundle.resolvedFunctionalTupleSets,
                                  prepared.resolvedFunctionalTupleSets) ||
      !prepareConfigurationColumn(destination.resolvedFunctionalTupleSetTuples,
                                  bundle.resolvedFunctionalTupleSetTuples,
                                  prepared.resolvedFunctionalTupleSetTuples) ||
      !prepareConfigurationColumn(
          destination.resolvedFunctionalTupleSetComponents,
          bundle.resolvedFunctionalTupleSetComponents,
          prepared.resolvedFunctionalTupleSetComponents))
    return TALOS_RT_OUT_OF_RESOURCES;
  for (auto &row : prepared.resolvedFunctionalBinGroups)
    row.firstBin += destination.resolvedFunctionalBins.size();
  for (auto &row : prepared.resolvedFunctionalValueSets)
    row.firstAtom += destination.resolvedFunctionalValueAtoms.size();
  for (auto &row : prepared.resolvedFunctionalValueAtoms)
    row.firstLimb += destination.resolvedFunctionalValueLimbs.size();
  for (auto &row : prepared.resolvedTransitionAlternatives)
    row.firstStep += destination.resolvedTransitionSteps.size();
  for (auto &row : prepared.resolvedTransitionExpansionGroups)
    row.firstAlternative += destination.resolvedTransitionAlternatives.size();
  for (auto &row : prepared.resolvedCrossPlans)
    row.firstAutomaticBinCountLimb +=
        destination.resolvedCrossAutomaticBinCountLimbs.size();
  for (auto &row : prepared.resolvedCrossAutomaticNodes)
    row.firstEdge += destination.resolvedCrossAutomaticEdges.size();
  for (auto &row : prepared.resolvedFunctionalTupleSets)
    row.firstTuple += destination.resolvedFunctionalTupleSetTuples.size();
  for (auto &row : prepared.resolvedFunctionalTupleSetTuples)
    row.firstComponent +=
        destination.resolvedFunctionalTupleSetComponents.size();
  return TALOS_RT_OK;
}

void appendPreparedConfiguration(talos::coverage::Database &destination,
                                 talos::coverage::Database &prepared) {
  auto append = [](auto &to, auto &from) {
    using Row = typename std::decay_t<decltype(to)>::value_type;
    static_assert(std::is_nothrow_move_constructible_v<Row>);
    if (to.empty()) {
      to.swap(from);
      return;
    }
    assert(to.capacity() - to.size() >= from.size());
    to.insert(to.end(), std::make_move_iterator(from.begin()),
              std::make_move_iterator(from.end()));
  };
  append(destination.functionalConfigurations,
         prepared.functionalConfigurations);
  append(destination.functionalConfigurationOptions,
         prepared.functionalConfigurationOptions);
  append(destination.resolvedFunctionalItems, prepared.resolvedFunctionalItems);
  append(destination.resolvedFunctionalBins, prepared.resolvedFunctionalBins);
  append(destination.resolvedTransitionAlternatives,
         prepared.resolvedTransitionAlternatives);
  append(destination.resolvedTransitionExpansionGroups,
         prepared.resolvedTransitionExpansionGroups);
  append(destination.resolvedTransitionSteps, prepared.resolvedTransitionSteps);
  append(destination.resolvedCrossPlans, prepared.resolvedCrossPlans);
  append(destination.resolvedCrossAutomaticBinCountLimbs,
         prepared.resolvedCrossAutomaticBinCountLimbs);
  append(destination.resolvedCrossAutomaticNodes,
         prepared.resolvedCrossAutomaticNodes);
  append(destination.resolvedCrossAutomaticEdges,
         prepared.resolvedCrossAutomaticEdges);
  append(destination.resolvedCrossSelectorBindings,
         prepared.resolvedCrossSelectorBindings);
  append(destination.resolvedFunctionalValueSets,
         prepared.resolvedFunctionalValueSets);
  append(destination.resolvedFunctionalValueAtoms,
         prepared.resolvedFunctionalValueAtoms);
  append(destination.resolvedFunctionalValueLimbs,
         prepared.resolvedFunctionalValueLimbs);
  append(destination.resolvedFunctionalBinPlans,
         prepared.resolvedFunctionalBinPlans);
  append(destination.resolvedFunctionalBinGroups,
         prepared.resolvedFunctionalBinGroups);
  append(destination.resolvedFunctionalTupleSets,
         prepared.resolvedFunctionalTupleSets);
  append(destination.resolvedFunctionalTupleSetTuples,
         prepared.resolvedFunctionalTupleSetTuples);
  append(destination.resolvedFunctionalTupleSetComponents,
         prepared.resolvedFunctionalTupleSetComponents);
}

talos_rt_status ensureFunctionalConfigurationSchemas(CoverageState &coverage) {
  if (!coverage.schema)
    return TALOS_RT_INVALID_DESIGN;
  if (coverage.loadedConfigurationSchemas &&
      coverage.loadedConfigurationSchemas->source == coverage.schema.get())
    return TALOS_RT_OK;
  talos_rt_status status = ensureFunctionalConstructionSchemas(coverage);
  if (status != TALOS_RT_OK)
    return status;
  std::vector<talos::coverage::Database> bundles;
  auto partitionStatus = talos::coverage::partitionFunctionalConfigurations(
      *coverage.schema, bundles);
  if (partitionStatus != talos::coverage::Status::Ok)
    return mapCoverageStatus(partitionStatus);
  auto prepared = std::make_shared<FunctionalCoverageConfigurationSchemas>();
  prepared->source = coverage.schema.get();
  for (auto &bundle : bundles) {
    const auto &row = bundle.functionalConfigurations.front();
    const FunctionalCoverageTypeKey key{row.type, row.configuration};
    auto source = coverage.constructionSchemas->types.find(row.type);
    if (source == coverage.constructionSchemas->types.end() ||
        !talos::coverage::isSchemaOnly(*source->second))
      return TALOS_RT_INVALID_DESIGN;
    auto schema = std::make_shared<talos::coverage::Database>(*source->second);
    // Partitioning has already checked/rebased each owned payload. The static
    // projection has no resolved rows, so adopt its bundle without another
    // allocation, copy, or rebase of the twenty resolved columns.
    appendPreparedConfiguration(*schema, bundle);
    prepared->configurations.emplace(key, std::move(schema));
  }
  coverage.loadedConfigurationSchemas = std::move(prepared);
  return TALOS_RT_OK;
}

} // namespace

talos_rt_status coverage::bindFunctionalType(
    talos_rt_context *context, CoverageState &coverage, uint64_t typeID,
    FunctionalCoverageTypeState *&result,
    const talos_rt_functional_value_v1 *expressions, uint64_t expressionCount) {
  if (!coverage.schema)
    return TALOS_RT_INVALID_DESIGN;
  indexFunctionalConfigurations(coverage);
  const bool payloadless = !expressionCount;
  auto overrides = coverage.typeOptions.find(typeID);
  const std::optional<bool> distributeFirst =
      overrides == coverage.typeOptions.end()
          ? std::nullopt
          : overrides->second.distributeFirst;
  const std::pair<uint64_t, uint32_t> payloadlessKey{
      typeID, distributeFirst ? (*distributeFirst ? 1u : 0u) : 2u};
  auto cachePayloadless = [&](const talos::coverage::Digest &configuration) {
    if (payloadless)
      coverage.payloadlessConfigurations[payloadlessKey] = configuration;
  };
  if (payloadless) {
    auto cached = coverage.payloadlessConfigurations.find(payloadlessKey);
    if (cached != coverage.payloadlessConfigurations.end())
      return bindResolvedFunctionalType(coverage, typeID, cached->second,
                                        result);
    auto configurations = coverage.configurationsByType.find(typeID);
    if (configurations != coverage.configurationsByType.end() &&
        configurations->second.size() == 1) {
      auto status = bindResolvedFunctionalType(
          coverage, typeID, configurations->second.front(), result);
      if (status != TALOS_RT_OK)
        return status;
      if (!distributeFirst || result->distributeFirst == *distributeFirst) {
        cachePayloadless(result->configuration);
        return TALOS_RT_OK;
      }
    }
  }

  talos_rt_status status = ensureFunctionalConstructionSchemas(coverage);
  if (status != TALOS_RT_OK)
    return status;
  auto templateSchema = coverage.constructionSchemas->types.find(typeID);
  if (templateSchema == coverage.constructionSchemas->types.end())
    return TALOS_RT_INVALID_DESIGN;
  // Resolution and validation touch only this type and this configuration.
  auto resolved =
      std::make_shared<talos::coverage::Database>(*templateSchema->second);
  talos::coverage::Digest exact{};
  status = resolveStaticFunctionalType(context, *resolved, typeID, expressions,
                                       expressionCount, exact,
                                       *coverage.constructionSchemas);
  if (status != TALOS_RT_OK)
    return status;
  FunctionalCoverageTypeKey key{typeID, exact};
  auto existing = coverage.types.find(key);
  if (existing != coverage.types.end()) {
    cachePayloadless(exact);
    result = &existing->second;
    return TALOS_RT_OK;
  }
  talos::coverage::Diagnostic diagnostic;
  if (talos::coverage::validate(*resolved, &diagnostic) !=
      talos::coverage::Status::Ok) {
    std::fprintf(stderr,
                 "error: resolved functional coverage schema is "
                 "invalid%s%s%s%s\n",
                 diagnostic.field ? " in " : "",
                 diagnostic.field ? diagnostic.field : "",
                 diagnostic.detail.empty() ? "" : ": ",
                 diagnostic.detail.empty() ? "" : diagnostic.detail.c_str());
    return TALOS_RT_INVALID_DESIGN;
  }
  const auto newProfiles = staticFunctionalTypeProfiles(*resolved);
  const auto &profile = newProfiles.at(typeID);
  auto loadedProfile =
      coverage.constructionSchemas->loadedTypeProfiles.find(typeID);
  if (loadedProfile != coverage.constructionSchemas->loadedTypeProfiles.end()) {
    if (loadedProfile->second != profile)
      return TALOS_RT_INVALID_DESIGN;
  } else {
    auto configurations = coverage.configurationsByType.find(typeID);
    if (configurations != coverage.configurationsByType.end() &&
        !configurations->second.empty()) {
      auto previous =
          coverage.types.find({typeID, configurations->second.front()});
      if (previous == coverage.types.end() ||
          !previous->second.configurationSchema)
        return TALOS_RT_INVALID_DESIGN;
      const auto previousProfiles =
          staticFunctionalTypeProfiles(*previous->second.configurationSchema);
      if (previousProfiles.at(typeID) != profile)
        return TALOS_RT_INVALID_DESIGN;
    }
  }
  FunctionalCoverageTypeState type;
  status =
      createResolvedFunctionalType(coverage, *resolved, typeID, exact, type);
  if (status != TALOS_RT_OK)
    return status;
  type.configurationSchema = resolved;
  talos::coverage::Database prepared;
  const bool append = !coverage.configurationKeys.count(key);
  if (append) {
    status = prepareConfigurationAppend(*coverage.schema, *resolved, prepared);
    if (status != TALOS_RT_OK)
      return status;
  }
  // Index insertion has the strong exception guarantee. After it succeeds,
  // publishing the preallocated columns cannot fail.
  auto insertion = coverage.types.emplace(key, std::move(type));
  if (append)
    appendPreparedConfiguration(*coverage.schema, prepared);
  result = &insertion.first->second;
  cachePayloadless(exact);
  return TALOS_RT_OK;
}

namespace {

talos_rt_status
prepareFunctionalSampleMetadata(const talos::coverage::Database &schema,
                                uint64_t typeID,
                                const FunctionalCoverageTypeState &type,
                                FunctionalCoverageQueryMetadata &metadata) {
  using namespace talos::coverage;
  metadata.sampleExpressions =
      schemaOrdered(schema.functionalExpressions, typeID, false);
  metadata.sampleItems.resize(metadata.items.size());
  metadata.binIffs.assign(metadata.bins.size(), SIZE_MAX);
  metadata.binValueSets.resize(metadata.bins.size());
  IndexMap<uint64_t, size_t> binIffs;
  for (size_t index = 0; index != metadata.sampleExpressions.size(); ++index) {
    const auto &expression = *metadata.sampleExpressions[index];
    if (expression.role == FunctionalExpressionRole::BinIff) {
      binIffs.emplace(expression.owner, index);
      continue;
    }
    if (expression.role != FunctionalExpressionRole::CoverpointSample &&
        expression.role != FunctionalExpressionRole::CoverpointIff &&
        expression.role != FunctionalExpressionRole::CrossIff)
      continue;
    auto item = metadata.templateItemPositions.find(expression.owner);
    if (item == metadata.templateItemPositions.end())
      return TALOS_RT_INVALID_DESIGN;
    auto &sample = metadata.sampleItems[item->second];
    if (expression.role == FunctionalExpressionRole::CoverpointSample)
      sample.value = index;
    else
      sample.iff = index;
  }
  // Separate immutable state value membership from the per-sample guards.
  // A matching state bin still excludes default sampling even when its iff
  // is false (IEEE 1800-2023 19.5, LRM 38311–38321, 38626–38627).
  auto exactKeys = [&](const ResolvedFunctionalValueSet &set,
                       std::vector<FunctionalExactValueKey> &keys) {
    if (set.kind != FunctionalValueSetKind::Integral || !set.atomCount)
      return false;
    for (uint32_t offset = 0; offset != set.atomCount; ++offset) {
      const auto &atom =
          schema.resolvedFunctionalValueAtoms[set.firstAtom + offset];
      bool range = atom.kind == FunctionalValueAtomKind::IntegralRange;
      if ((atom.kind != FunctionalValueAtomKind::IntegralValue && !range) ||
          atom.limbCount != functionalLimbCount(set.bitWidth))
        return false;
      if (range &&
          (!(atom.flags & FunctionalValueAtomLowerInclusive) ||
           !(atom.flags & FunctionalValueAtomUpperInclusive)))
        return false;
      FunctionalExactValueKey key(set.bitWidth);
      for (uint32_t index = 0; index != atom.limbCount; ++index) {
        const auto &limb =
            schema.resolvedFunctionalValueLimbs[atom.firstLimb + index];
        if (limb.wildcardMask ||
            (range && (limb.lowAval != limb.highAval || limb.lowBval ||
                       limb.highBval)))
          return false;
        key.setLimb(index, limb.lowAval, limb.lowBval);
      }
      keys.push_back(std::move(key));
    }
    return true;
  };
  for (size_t index = 0; index != type.bins.size(); ++index) {
    const auto &bin = type.bins[index];
    if (auto iff = binIffs.find(bin.templateBin); iff != binIffs.end())
      metadata.binIffs[index] = iff->second;
    if (bin.valueSet) {
      auto set = metadata.valueSets.find(bin.valueSet);
      if (set == metadata.valueSets.end())
        return TALOS_RT_INVALID_DESIGN;
      metadata.binValueSets[index] = set->second;
    }
    auto position = metadata.itemPositions.find(bin.item);
    if (position == metadata.itemPositions.end())
      return TALOS_RT_INVALID_DESIGN;
    if (metadata.items[position->second].kind !=
            FunctionalItemKind::Coverpoint ||
        (bin.flags & FunctionalBinEmpty))
      continue;
    auto &sampleItem = metadata.sampleItems[position->second];
    if (bin.kind == FunctionalBinKind::Transition) {
      if (bin.flags & FunctionalBinDefaultSequence)
        sampleItem.defaultTransitionBins.push_back(index);
      continue;
    }
    // A few direct comparisons cost less than constructing a lookup key.
    // Keep the existing matcher for coverpoints with at most four bins.
    constexpr size_t maxLinearBins = 4;
    std::vector<FunctionalExactValueKey> keys;
    const auto *values = metadata.binValueSets[index];
    if (metadata.itemBins[position->second].size() > maxLinearBins &&
        !(bin.flags & FunctionalBinDefault) && values &&
        exactKeys(*values, keys)) {
      for (auto &key : keys) {
        auto &bins =
            sampleItem.exactStateBins.try_emplace(std::move(key)).first->second;
        if (bins.empty() || bins.back() != index)
          bins.push_back(index);
      }
    } else {
      sampleItem.otherStateBins.push_back(index);
    }
  }
  IndexMap<uint64_t, const TransitionProgram *> programs;
  for (const auto &program : schema.transitionPrograms)
    programs.emplace(program.bin, &program);
  for (const auto &alternative : schema.resolvedTransitionAlternatives) {
    if (alternative.type != typeID ||
        alternative.configuration != type.configuration)
      continue;
    auto position = metadata.binPositions.find(alternative.bin);
    if (position == metadata.binPositions.end())
      return TALOS_RT_INVALID_DESIGN;
    const auto &bin = type.bins[position->second];
    auto item = metadata.itemPositions.find(bin.item);
    auto program = programs.find(bin.templateBin);
    if (item == metadata.itemPositions.end() || program == programs.end() ||
        bin.kind != FunctionalBinKind::Transition || !alternative.stepCount ||
        uint64_t{alternative.firstStep} + alternative.stepCount >
            schema.resolvedTransitionSteps.size() ||
        alternative.templateAlternativeOrdinal >=
            program->second->alternativeCount ||
        uint64_t{program->second->firstAlternative} +
                program->second->alternativeCount >
            schema.transitionAlternatives.size())
      return TALOS_RT_INVALID_DESIGN;
    const auto &definition =
        schema.transitionAlternatives[program->second->firstAlternative +
                                      alternative.templateAlternativeOrdinal];
    if (definition.stepCount != alternative.stepCount ||
        uint64_t{definition.firstStep} + definition.stepCount >
            schema.transitionSteps.size())
      return TALOS_RT_INVALID_DESIGN;
    for (uint32_t ordinal = 0; ordinal != alternative.stepCount; ++ordinal) {
      const auto &step =
          schema.resolvedTransitionSteps[alternative.firstStep + ordinal];
      if (step.alternative != alternative.id || step.ordinal != ordinal ||
          !metadata.valueSets.count(step.valueSet))
        return TALOS_RT_INVALID_DESIGN;
    }
    auto &sampleItem = metadata.sampleItems[item->second];
    if (bin.flags & (FunctionalBinIgnore | FunctionalBinIllegal)) {
      uint64_t maximumLength = 0;
      for (uint32_t ordinal = 0; ordinal != alternative.stepCount; ++ordinal)
        maximumLength = saturatingAdd(
            maximumLength,
            schema.resolvedTransitionSteps[alternative.firstStep + ordinal]
                .upperBound);
      sampleItem.transitionLengthLimit =
          std::max(sampleItem.transitionLengthLimit, maximumLength);
    }
    sampleItem.transitions.push_back({&alternative, &definition,
                                      position->second,
                                      metadata.transitionSlotCount++});
  }
  return TALOS_RT_OK;
}

} // namespace
