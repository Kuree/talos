//===- CoverageFunctionalQueries.cpp - Functional coverage queries --------===//
//
// Functional coverage queries: instance, type, item and merged results, and
// their C entry points.
//
//===----------------------------------------------------------------------===//

#include "CoverageShared.h"

using namespace talos::runtime::coverage;

namespace {

const FunctionalCoverageCrossState *
findFunctionalCross(const FunctionalCoverageTypeState &type, uint64_t item) {
  if (type.queryMetadata) {
    auto found = type.queryMetadata->crossPositions.find(item);
    return found == type.queryMetadata->crossPositions.end()
               ? nullptr
               : &type.crosses[found->second];
  }
  auto found =
      std::find_if(type.crosses.begin(), type.crosses.end(),
                   [&](const auto &cross) { return cross.id == item; });
  return found == type.crosses.end() ? nullptr : &*found;
}

const talos::coverage::ResolvedFunctionalItem *
queryItemMetadata(const FunctionalCoverageTypeState &type, size_t itemIndex) {
  const size_t index =
      type.projectedItemIndex == SIZE_MAX ? itemIndex : type.projectedItemIndex;
  if (!type.queryMetadata || index >= type.queryMetadata->items.size() ||
      itemIndex >= type.items.size() ||
      type.queryMetadata->items[index].id != type.items[itemIndex])
    return nullptr;
  return &type.queryMetadata->items[index];
}

const std::vector<size_t> &
queryItemBinOrdinals(const FunctionalCoverageTypeState &type, uint64_t item) {
  static const std::vector<size_t> empty;
  if (!type.queryMetadata)
    return empty;
  auto position = type.queryMetadata->itemPositions.find(item);
  return position == type.queryMetadata->itemPositions.end()
             ? empty
             : type.queryMetadata->itemBins[position->second];
}

CoverageResult
queryInstanceItem(const FunctionalCoverageInstanceState &instance,
                  const FunctionalCoverageTypeState &type, size_t itemIndex,
                  bool typeProfile = false,
                  size_t instanceProfileIndex = SIZE_MAX,
                  std::optional<uint64_t> cumulativeAtLeast = std::nullopt) {
  CoverageResult result;
  if (itemIndex >= type.items.size() || itemIndex >= type.itemGoals.size() ||
      itemIndex >= type.itemWeights.size() ||
      itemIndex >= type.typeItemGoals.size() ||
      itemIndex >= type.typeItemWeights.size())
    return result;
  const uint64_t item = type.items[itemIndex];
  if (instanceProfileIndex == SIZE_MAX)
    instanceProfileIndex = itemIndex;
  const uint32_t weight = typeProfile ? type.typeItemWeights[itemIndex]
                          : instanceProfileIndex < instance.itemWeights.size()
                              ? instance.itemWeights[instanceProfileIndex]
                              : type.itemWeights[itemIndex];
  const FunctionalCoverageCrossState *cross = findFunctionalCross(type, item);
  if (cross) {
    if (cross->excluded)
      return result;
    result.total = saturatingFunctionalMagnitude(cross->automaticBinCount);
    uint64_t crossAtLeast = cross->atLeast;
    if (auto found = instance.crossAtLeast.find(item);
        found != instance.crossAtLeast.end())
      crossAtLeast = found->second;
    if (cumulativeAtLeast)
      crossAtLeast = std::max(crossAtLeast, *cumulativeAtLeast);
    if (!crossAtLeast)
      result.covered = result.total;
    else {
      auto tuples = instance.crossTuples.find(item);
      if (tuples != instance.crossTuples.end())
        for (const auto &[components, state] : tuples->second) {
          (void)components;
          result.covered = saturatingAdd(result.covered,
                                         state.count >= crossAtLeast ? 1 : 0);
        }
    }
    constexpr uint32_t omitted = talos::coverage::FunctionalBinIgnore |
                                 talos::coverage::FunctionalBinIllegal |
                                 talos::coverage::FunctionalBinEmpty;
    uint64_t explicitTotal = 0;
    for (size_t ordinal : queryItemBinOrdinals(type, item)) {
      const auto &bin = instance.bins[ordinal];
      if (bin.item != item || (bin.flags & omitted) || bin.excluded)
        continue;
      explicitTotal = saturatingAdd(explicitTotal, 1);
      const uint64_t atLeast = cumulativeAtLeast
                                   ? std::max(bin.atLeast, *cumulativeAtLeast)
                                   : bin.atLeast;
      if (bin.count >= atLeast)
        result.covered = saturatingAdd(result.covered, 1);
    }
    result.total = saturatingAdd(result.total, explicitTotal);
    const long double denominator =
        floatingFunctionalMagnitude(cross->automaticBinCount) +
        static_cast<long double>(explicitTotal);
    if (denominator != 0.0L) {
      const long double raw =
          100.0L * static_cast<long double>(result.covered) / denominator;
      result.percentage = static_cast<double>(raw);
      result.contributes = true;
    } else {
      result.percentage = weight ? 0.0 : 100.0;
    }
    return result;
  }
  if (instance.bins.size() != type.bins.size())
    return result;
  constexpr uint32_t omitted = talos::coverage::FunctionalBinIgnore |
                               talos::coverage::FunctionalBinIllegal |
                               talos::coverage::FunctionalBinEmpty |
                               talos::coverage::FunctionalBinDefault |
                               talos::coverage::FunctionalBinDefaultSequence;
  for (size_t ordinal : queryItemBinOrdinals(type, item)) {
    const auto &bin = instance.bins[ordinal];
    if (bin.item != item || (bin.flags & omitted) || bin.excluded)
      continue;
    const uint64_t atLeast = cumulativeAtLeast
                                 ? std::max(bin.atLeast, *cumulativeAtLeast)
                                 : bin.atLeast;
    result.covered =
        saturatingAdd(result.covered, bin.count >= atLeast ? 1 : 0);
    result.total = saturatingAdd(result.total, 1);
  }
  if (result.total) {
    double raw = 100.0 * static_cast<double>(result.covered) /
                 static_cast<double>(result.total);
    result.percentage = raw;
    result.contributes = true;
  } else {
    result.percentage = weight ? 0.0 : 100.0;
  }
  return result;
}

CoverageResult queryInstance(
    const FunctionalCoverageInstanceState &instance,
    const FunctionalCoverageTypeState &type,
    const std::vector<std::optional<uint64_t>> *cumulativeAtLeast = nullptr) {
  CoverageResult result;
  if (instance.bins.size() != type.bins.size() ||
      type.items.size() != type.itemAggregating.size())
    return result;
  double weighted = 0.0;
  uint64_t totalWeight = 0;
  for (size_t itemIndex = 0; itemIndex != type.items.size(); ++itemIndex) {
    const std::optional<uint64_t> atLeast =
        cumulativeAtLeast && itemIndex < cumulativeAtLeast->size()
            ? (*cumulativeAtLeast)[itemIndex]
            : std::nullopt;
    CoverageResult item =
        queryInstanceItem(instance, type, itemIndex, false, SIZE_MAX, atLeast);
    if (type.itemAggregating[itemIndex]) {
      result.covered = saturatingAdd(result.covered, item.covered);
      result.total = saturatingAdd(result.total, item.total);
    }
    uint64_t weight = itemIndex < instance.itemWeights.size()
                          ? instance.itemWeights[itemIndex]
                          : type.itemWeights[itemIndex];
    if (item.contributes && weight) {
      weighted += item.percentage * static_cast<double>(weight);
      totalWeight = saturatingAdd(totalWeight, weight);
    }
  }
  if (totalWeight) {
    result.percentage = weighted / static_cast<double>(totalWeight);
    result.contributes = true;
  } else {
    result.percentage = instance.instanceWeight ? 0.0 : 100.0;
    result.covered = 0;
    result.total = 0;
  }
  return result;
}

using LoadedFunctionalInstance = FunctionalCoverageLoadedData::Instance;

void initializeFunctionalInstanceProfile(
    FunctionalCoverageInstanceState &instance,
    const FunctionalCoverageTypeState &type) {
  instance.instanceGoal = type.instanceGoal;
  instance.instanceWeight = type.instanceWeight;
  instance.itemGoals = type.itemGoals;
  instance.itemWeights = type.itemWeights;
  instance.itemAtLeast = type.itemAtLeast;
  instance.groupCrossNumPrintMissing = type.groupCrossNumPrintMissing;
  instance.crossNumPrintMissing = type.crossNumPrintMissing;
  instance.explicitCrossNumPrintMissingItems =
      type.explicitCrossNumPrintMissingItems;
  for (const FunctionalCoverageCrossState &cross : type.crosses)
    instance.crossAtLeast.emplace(cross.id, cross.atLeast);
}

const std::vector<LoadedFunctionalInstance> &
collectLoadedFunctionalInstances(const CoverageState &coverage, uint64_t typeID,
                                 const FunctionalCoverageTypeState &type) {
  using namespace talos::coverage;
  static const std::vector<LoadedFunctionalInstance> empty;
  if (!coverage.schema)
    return empty;
  if (!coverage.loadedData ||
      coverage.loadedData->source != coverage.schema.get()) {
    auto prepared = std::make_shared<FunctionalCoverageLoadedData>();
    prepared->source = coverage.schema.get();
    struct Location {
      FunctionalCoverageTypeKey configuration;
      size_t ordinal;
    };
    IndexMap<std::pair<UUID, uint64_t>, Location> instances;
    IndexMap<std::tuple<uint64_t, Digest, std::string>, size_t> named;
    // Generated/anonymous instances remain separate; explicit names merge only
    // within one configuration. Publish the cache after every row is indexed.
    for (const auto &instance : coverage.schema->resolvedInstances) {
      FunctionalCoverageTypeKey key{instance.type, instance.configuration};
      auto &groups = prepared->configurations[key];
      size_t ordinal = groups.size();
      if (!instance.name.empty() &&
          !(instance.flags & ResolvedInstanceGeneratedName)) {
        auto insertion =
            named.emplace(std::make_tuple(instance.type, instance.configuration,
                                          instance.name),
                          ordinal);
        ordinal = insertion.first->second;
      }
      if (ordinal == groups.size()) {
        groups.emplace_back();
        groups.back().typeID = instance.type;
        groups.back().configuration = instance.configuration;
      }
      instances.emplace(std::make_pair(instance.run, instance.id),
                        Location{key, ordinal});
    }
    auto groupFor = [&](const UUID &run,
                        uint64_t instance) -> LoadedFunctionalInstance * {
      auto found = instances.find({run, instance});
      if (found == instances.end())
        return nullptr;
      return &prepared->configurations.at(
          found->second.configuration)[found->second.ordinal];
    };
    for (const auto &option : coverage.schema->resolvedInstanceOptions)
      if (auto *group = groupFor(option.run, option.instance))
        group->options.push_back(option);
    for (const auto &counter : coverage.schema->counters) {
      if (counter.metric != MetricKind::Functional)
        continue;
      if (auto *group = groupFor(counter.run, counter.instance)) {
        uint64_t &count = group->counts[counter.entity];
        count = saturatingAdd(count, counter.value);
      }
    }
    for (const auto &tuple : coverage.schema->sparseCrossTuples) {
      auto *group = groupFor(tuple.run, tuple.instance);
      if (!group || uint64_t{tuple.firstComponent} + tuple.componentCount >
                        coverage.schema->sparseCrossTupleComponents.size())
        continue;
      std::vector<uint64_t> components(
          coverage.schema->sparseCrossTupleComponents.begin() +
              tuple.firstComponent,
          coverage.schema->sparseCrossTupleComponents.begin() +
              tuple.firstComponent + tuple.componentCount);
      auto &state = group->crossTuples[tuple.cross][components];
      const uint64_t previous = state.count;
      state.count = saturatingAdd(state.count, tuple.hits);
      state.overflow = state.overflow ||
                       (tuple.flags & SparseCrossTupleOverflow) ||
                       UINT64_MAX - previous < tuple.hits;
    }
    coverage.loadedData = std::move(prepared);
  }
  auto found =
      coverage.loadedData->configurations.find({typeID, type.configuration});
  return found == coverage.loadedData->configurations.end() ? empty
                                                            : found->second;
}

talos_rt_status
buildLoadedFunctionalInstance(const CoverageState &coverage,
                              const LoadedFunctionalInstance &loaded,
                              const FunctionalCoverageTypeState &type,
                              FunctionalCoverageInstanceState &instance) {
  using Owner = talos::coverage::FunctionalConfigurationOptionOwnerKind;
  using Option = talos::coverage::FunctionalConfigurationOptionKind;
  if (!coverage.schema || !type.queryMetadata ||
      type.projectedItemIndex != SIZE_MAX)
    return TALOS_RT_INVALID_DESIGN;
  const auto &metadata = *type.queryMetadata;
  initializeFunctionalInstanceProfile(instance, type);
  instance.bins = type.bins;
  for (auto &bin : instance.bins) {
    auto count = loaded.counts.find(bin.id);
    bin.count = count == loaded.counts.end() ? 0 : count->second;
  }
  for (const auto &[templateItem, tuples] : loaded.crossTuples) {
    auto position = metadata.templateItemPositions.find(templateItem);
    if (position == metadata.templateItemPositions.end() ||
        metadata.items[position->second].kind !=
            talos::coverage::FunctionalItemKind::Cross)
      continue;
    auto &destination =
        instance.crossTuples[metadata.items[position->second].id];
    // Both the persisted profile and live counters use bounded-depth indexes.
    for (const auto &[components, state] : tuples)
      destination.emplace(components, state);
  }
  bool hasGroupGoal = false;
  bool hasGroupWeight = false;
  IndexSet<uint64_t> itemGoals, itemWeights;
  std::optional<uint64_t> groupAtLeast;
  IndexMap<uint64_t, uint64_t> itemAtLeast;
  std::optional<uint64_t> groupCrossNumPrintMissing;
  IndexMap<uint64_t, uint64_t> itemCrossNumPrintMissing;
  for (const auto &option : loaded.options) {
    if (option.ownerKind == Owner::Group) {
      if (option.option == Option::Goal) {
        instance.instanceGoal =
            hasGroupGoal ? std::max(instance.instanceGoal,
                                    static_cast<uint32_t>(option.value))
                         : static_cast<uint32_t>(option.value);
        hasGroupGoal = true;
      } else if (option.option == Option::Weight) {
        instance.instanceWeight =
            hasGroupWeight ? std::max(instance.instanceWeight,
                                      static_cast<uint32_t>(option.value))
                           : static_cast<uint32_t>(option.value);
        hasGroupWeight = true;
      } else if (option.option == Option::AtLeast) {
        groupAtLeast =
            groupAtLeast ? std::max(*groupAtLeast, option.value) : option.value;
      } else if (option.option == Option::CrossNumPrintMissing) {
        groupCrossNumPrintMissing =
            groupCrossNumPrintMissing
                ? std::max(*groupCrossNumPrintMissing, option.value)
                : option.value;
      }
      continue;
    }
    auto position = metadata.templateItemPositions.find(option.owner);
    if (position == metadata.templateItemPositions.end())
      return TALOS_RT_INVALID_DESIGN;
    const size_t index = position->second;
    if (index >= type.items.size())
      return TALOS_RT_INVALID_DESIGN;
    const auto &resolved = metadata.items[position->second];
    if (option.option == Option::Goal) {
      const bool seen = !itemGoals.insert(resolved.templateItem).second;
      instance.itemGoals[index] =
          seen ? std::max(instance.itemGoals[index],
                          static_cast<uint32_t>(option.value))
               : static_cast<uint32_t>(option.value);
    } else if (option.option == Option::Weight) {
      const bool seen = !itemWeights.insert(resolved.templateItem).second;
      instance.itemWeights[index] =
          seen ? std::max(instance.itemWeights[index],
                          static_cast<uint32_t>(option.value))
               : static_cast<uint32_t>(option.value);
    } else if (option.option == Option::AtLeast) {
      itemAtLeast[resolved.templateItem] =
          std::max(itemAtLeast[resolved.templateItem], option.value);
    } else if (option.option == Option::CrossNumPrintMissing) {
      if (resolved.kind != talos::coverage::FunctionalItemKind::Cross)
        return TALOS_RT_INVALID_DESIGN;
      itemCrossNumPrintMissing[resolved.templateItem] = std::max(
          itemCrossNumPrintMissing[resolved.templateItem], option.value);
    }
  }
  if (groupAtLeast)
    instance.groupAtLeast = *groupAtLeast;
  if (groupCrossNumPrintMissing)
    instance.groupCrossNumPrintMissing = *groupCrossNumPrintMissing;
  for (const auto &[item, value] : itemCrossNumPrintMissing) {
    instance.crossNumPrintMissing[item] = value;
    instance.explicitCrossNumPrintMissingItems.insert(item);
  }
  IndexMap<uint64_t, uint64_t> effectiveAtLeast;
  for (size_t index = 0; index != type.items.size(); ++index) {
    if (index >= metadata.items.size())
      return TALOS_RT_INVALID_DESIGN;
    const auto &resolved = metadata.items[index];
    auto threshold = itemAtLeast.find(resolved.templateItem);
    if (threshold != itemAtLeast.end()) {
      effectiveAtLeast.emplace(resolved.id, threshold->second);
    } else if (groupAtLeast &&
               !metadata.explicitAtLeastItems.count(resolved.id)) {
      effectiveAtLeast.emplace(resolved.id, *groupAtLeast);
    } else {
      continue;
    }
    instance.itemAtLeast[index] = effectiveAtLeast.at(resolved.id);
  }
  for (auto &bin : instance.bins)
    if (auto threshold = effectiveAtLeast.find(bin.item);
        threshold != effectiveAtLeast.end())
      bin.atLeast = threshold->second;
  for (auto &[cross, value] : instance.crossAtLeast)
    if (auto threshold = effectiveAtLeast.find(cross);
        threshold != effectiveAtLeast.end())
      value = threshold->second;
  return TALOS_RT_OK;
}

talos_rt_status materializeLoadedFunctionalInstance(
    const CoverageState &coverage, const LoadedFunctionalInstance &loaded,
    const FunctionalCoverageTypeState &type,
    const FunctionalCoverageInstanceState *&result) {
  if (!loaded.profile) {
    auto fullType = coverage.types.find({loaded.typeID, loaded.configuration});
    if (fullType == coverage.types.end() ||
        fullType->second.queryMetadata != type.queryMetadata)
      return TALOS_RT_INVALID_DESIGN;
    auto prepared = std::make_shared<FunctionalCoverageInstanceState>();
    talos_rt_status status = buildLoadedFunctionalInstance(
        coverage, loaded, fullType->second, *prepared);
    if (status != TALOS_RT_OK)
      return status;
    loaded.profile = std::move(prepared);
  }
  result = loaded.profile.get();
  return TALOS_RT_OK;
}

talos_rt_status collectCumulativeAtLeast(
    const CoverageState &coverage, uint64_t typeID,
    const std::vector<const FunctionalCoverageTypeState *> &types,
    IndexMap<uint64_t, uint64_t> &thresholds) {
  if (!coverage.schema)
    return TALOS_RT_INVALID_DESIGN;
  thresholds = {};
  for (const FunctionalCoverageTypeState *type : types) {
    if (!type)
      return TALOS_RT_INVALID_DESIGN;
    std::vector<uint64_t> templateItems;
    templateItems.reserve(type->items.size());
    for (size_t index = 0; index != type->items.size(); ++index) {
      const auto *resolved = queryItemMetadata(*type, index);
      if (!resolved)
        return TALOS_RT_INVALID_DESIGN;
      templateItems.push_back(resolved->templateItem);
    }
    auto accumulate = [&](const FunctionalCoverageInstanceState &instance,
                          bool projectedLiveInstance) {
      const bool projected =
          projectedLiveInstance && type->projectedItemIndex != SIZE_MAX;
      if ((!projected && instance.itemAtLeast.size() != type->items.size()) ||
          (projected &&
           type->projectedItemIndex >= instance.itemAtLeast.size()))
        return false;
      for (size_t itemIndex = 0; itemIndex != type->items.size(); ++itemIndex) {
        const size_t profileIndex =
            projected ? type->projectedItemIndex : itemIndex;
        thresholds[templateItems[itemIndex]] =
            std::max(thresholds[templateItems[itemIndex]],
                     instance.itemAtLeast[profileIndex]);
      }
      return true;
    };
    for (uint64_t handle : type->instances) {
      auto instance = coverage.instances.find(handle);
      if (instance != coverage.instances.end() &&
          !accumulate(instance->second, true))
        return TALOS_RT_INVALID_DESIGN;
    }
    for (const LoadedFunctionalInstance &loaded :
         collectLoadedFunctionalInstances(coverage, typeID, *type)) {
      const FunctionalCoverageInstanceState *instance = nullptr;
      talos_rt_status status = materializeLoadedFunctionalInstance(
          coverage, loaded, *type, instance);
      if (status != TALOS_RT_OK)
        return status;
      if (!accumulate(*instance, true))
        return TALOS_RT_INVALID_DESIGN;
    }
  }
  return TALOS_RT_OK;
}

talos_rt_status queryMergedType(
    const CoverageState &coverage, uint64_t typeID,
    const std::vector<const FunctionalCoverageTypeState *> &configurations,
    CoverageResult &result, uint64_t &instanceCount) {
  using namespace talos::coverage;
  if (!coverage.schema || configurations.empty())
    return TALOS_RT_INVALID_DESIGN;

  struct MergedBin {
    uint64_t count = 0;
  };
  struct MergedItem {
    uint32_t goal = 100;
    uint32_t weight = 1;
    uint64_t atLeast = 0;
    bool hasProfile = false;
    bool cross = false;
    std::vector<FunctionalCrossProfile> automaticProfiles;
    IndexMap<std::string, MergedBin> bins;
    IndexMap<std::vector<std::string>, uint64_t> tuples;
    IndexSet<
        std::tuple<uint64_t, uint64_t, Digest, uint64_t, uint64_t, uint32_t>>
        profileKeys;
  };
  IndexMap<uint64_t, MergedItem> items;
  IndexMap<uint64_t, uint64_t> cumulativeAtLeast;
  result = {};
  instanceCount = 0;
  talos_rt_status thresholdStatus = collectCumulativeAtLeast(
      coverage, typeID, configurations, cumulativeAtLeast);
  if (thresholdStatus != TALOS_RT_OK)
    return thresholdStatus;

  for (const FunctionalCoverageTypeState *type : configurations) {
    if (!type || type->items.size() != type->typeItemGoals.size() ||
        type->items.size() != type->typeItemWeights.size() ||
        type->items.size() != type->itemAggregating.size())
      return TALOS_RT_INVALID_DESIGN;
    auto accumulate = [&](const FunctionalCoverageInstanceState &instance)
        -> talos_rt_status {
      for (size_t itemIndex = 0; itemIndex != type->items.size(); ++itemIndex) {
        if (!type->itemAggregating[itemIndex])
          continue;
        const uint64_t resolvedItemID = type->items[itemIndex];
        const auto *resolvedItem = queryItemMetadata(*type, itemIndex);
        if (!resolvedItem || !type->queryMetadata)
          return TALOS_RT_INVALID_DESIGN;
        MergedItem &item = items[resolvedItem->templateItem];
        auto threshold = cumulativeAtLeast.find(resolvedItem->templateItem);
        if (threshold == cumulativeAtLeast.end())
          return TALOS_RT_INVALID_DESIGN;
        item.atLeast = threshold->second;
        if (!item.hasProfile) {
          item.goal = type->typeItemGoals[itemIndex];
          item.weight = type->typeItemWeights[itemIndex];
          item.hasProfile = true;
        } else if (item.goal != type->typeItemGoals[itemIndex] ||
                   item.weight != type->typeItemWeights[itemIndex]) {
          return TALOS_RT_INVALID_DESIGN;
        }
        const FunctionalCoverageCrossState *cross =
            findFunctionalCross(*type, resolvedItemID);
        if (cross) {
          if (!item.cross)
            item.cross = true;
          if (cross->automaticBinCount.empty() != (cross->automaticRoot == 0))
            return TALOS_RT_INVALID_DESIGN;
          if (cross->automaticRoot) {
            if (cross->targets.size() > UINT32_MAX)
              return TALOS_RT_OUT_OF_RESOURCES;
            FunctionalCrossProfile profile{
                item.atLeast,
                typeID,
                type->configuration,
                cross->id,
                cross->automaticRoot,
                static_cast<uint32_t>(cross->targets.size())};
            if (item.profileKeys
                    .insert(std::make_tuple(
                        profile.atLeast, profile.type, profile.configuration,
                        profile.cross, profile.root, profile.targetCount))
                    .second)
              item.automaticProfiles.push_back(std::move(profile));
          }
          auto tuples = instance.crossTuples.find(resolvedItemID);
          if (tuples != instance.crossTuples.end()) {
            for (const auto &[components, state] : tuples->second) {
              if (components.size() != cross->targets.size())
                return TALOS_RT_INVALID_DESIGN;
              std::vector<std::string> names;
              names.reserve(components.size());
              for (uint64_t binID : components) {
                auto bin = type->queryMetadata->binPositions.find(binID);
                if (bin == type->queryMetadata->binPositions.end())
                  return TALOS_RT_INVALID_DESIGN;
                names.push_back(type->queryMetadata->bins[bin->second].name);
              }
              item.tuples[names] =
                  saturatingAdd(item.tuples[names], state.count);
            }
          }
          for (size_t ordinal : queryItemBinOrdinals(*type, resolvedItemID)) {
            const auto &bin = instance.bins[ordinal];
            constexpr uint32_t omitted =
                FunctionalBinIgnore | FunctionalBinIllegal | FunctionalBinEmpty;
            if (bin.item != resolvedItemID || (bin.flags & omitted) ||
                bin.excluded)
              continue;
            const auto &resolvedBin = type->queryMetadata->bins[ordinal];
            if (resolvedBin.kind != FunctionalBinKind::Cross)
              return TALOS_RT_INVALID_DESIGN;
            MergedBin &merged = item.bins[resolvedBin.name];
            merged.count = saturatingAdd(merged.count, bin.count);
          }
          continue;
        }
        if (item.cross)
          return TALOS_RT_INVALID_DESIGN;
        for (size_t ordinal : queryItemBinOrdinals(*type, resolvedItemID)) {
          const auto &bin = instance.bins[ordinal];
          constexpr uint32_t omitted =
              FunctionalBinIgnore | FunctionalBinIllegal | FunctionalBinEmpty |
              FunctionalBinDefault | FunctionalBinDefaultSequence;
          if (bin.item != resolvedItemID || (bin.flags & omitted) ||
              bin.excluded)
            continue;
          MergedBin &merged =
              item.bins[type->queryMetadata->bins[ordinal].name];
          merged.count = saturatingAdd(merged.count, bin.count);
        }
      }
      return TALOS_RT_OK;
    };

    for (uint64_t handle : type->instances) {
      auto instance = coverage.instances.find(handle);
      if (instance == coverage.instances.end())
        continue;
      talos_rt_status status = accumulate(instance->second);
      if (status != TALOS_RT_OK)
        return status;
      ++instanceCount;
    }
    for (const LoadedFunctionalInstance &instance :
         collectLoadedFunctionalInstances(coverage, typeID, *type)) {
      const FunctionalCoverageInstanceState *materialized = nullptr;
      talos_rt_status materialize = materializeLoadedFunctionalInstance(
          coverage, instance, *type, materialized);
      if (materialize != TALOS_RT_OK)
        return materialize;
      talos_rt_status status = accumulate(*materialized);
      if (status != TALOS_RT_OK)
        return status;
      ++instanceCount;
    }
  }

  double weighted = 0.0;
  uint64_t totalWeight = 0;
  for (const auto &[templateItem, item] : items) {
    (void)templateItem;
    FunctionalMagnitude totalMagnitude;
    FunctionalMagnitude positiveThresholdMagnitude;
    FunctionalMagnitude coveredMagnitude;
    if (item.cross) {
      if (!countFunctionalCrossProfileUnion(
              *coverage.schema, item.automaticProfiles, totalMagnitude))
        return TALOS_RT_INVALID_DESIGN;
      std::vector<FunctionalCrossProfile> positiveProfiles;
      if (item.atLeast)
        positiveProfiles = item.automaticProfiles;
      if (!countFunctionalCrossProfileUnion(*coverage.schema, positiveProfiles,
                                            positiveThresholdMagnitude))
        return TALOS_RT_INVALID_DESIGN;
    }
    const uint64_t total =
        item.cross
            ? saturatingAdd(saturatingFunctionalMagnitude(totalMagnitude),
                            item.bins.size())
            : item.bins.size();
    uint64_t covered = 0;
    if (item.cross) {
      coveredMagnitude = subtractFunctionalMagnitudes(
          totalMagnitude, positiveThresholdMagnitude);
      uint64_t sparseCovered = 0;
      for (const auto &[components, hits] : item.tuples) {
        bool contained = false;
        for (const auto &profile : item.automaticProfiles)
          if (functionalCrossProfileContains(*coverage.schema, profile,
                                             components)) {
            contained = true;
          }
        if (!contained)
          return TALOS_RT_INVALID_DESIGN;
        if (item.atLeast && hits >= item.atLeast)
          sparseCovered = saturatingAdd(sparseCovered, 1);
      }
      coveredMagnitude = addFunctionalMagnitudes(
          coveredMagnitude, FunctionalMagnitude{sparseCovered});
      covered = saturatingFunctionalMagnitude(coveredMagnitude);
      for (const auto &[name, bin] : item.bins) {
        (void)name;
        covered = saturatingAdd(covered, bin.count >= item.atLeast ? 1 : 0);
      }
    } else
      for (const auto &[name, bin] : item.bins) {
        (void)name;
        covered += bin.count >= item.atLeast;
      }
    result.covered = saturatingAdd(result.covered, covered);
    result.total = saturatingAdd(result.total, total);
    if (!total || !item.weight)
      continue;
    const long double denominator =
        item.cross ? floatingFunctionalMagnitude(totalMagnitude) +
                         static_cast<long double>(item.bins.size())
                   : static_cast<long double>(total);
    long double numerator = item.cross
                                ? floatingFunctionalMagnitude(coveredMagnitude)
                                : static_cast<long double>(covered);
    if (item.cross)
      for (const auto &[name, bin] : item.bins) {
        (void)name;
        numerator += bin.count >= item.atLeast ? 1.0L : 0.0L;
      }
    double percentage = static_cast<double>(100.0L * numerator / denominator);
    weighted += percentage * static_cast<double>(item.weight);
    totalWeight = saturatingAdd(totalWeight, item.weight);
  }
  const FunctionalCoverageTypeState &profile = *configurations.front();
  if (totalWeight) {
    result.percentage = weighted / static_cast<double>(totalWeight);
    result.contributes = true;
  } else {
    result.percentage = profile.typeWeight ? 0.0 : 100.0;
    result.covered = 0;
    result.total = 0;
  }
  return TALOS_RT_OK;
}

CoverageResult
queryType(const CoverageState &coverage, uint64_t typeID,
          const FunctionalCoverageTypeState &type,
          uint64_t *outInstanceCount = nullptr,
          uint64_t *outTotalWeight = nullptr,
          const IndexMap<uint64_t, uint64_t> *cumulativeAtLeast = nullptr) {
  CoverageResult result;
  uint64_t instanceCount = 0;
  uint64_t totalWeight = 0;
  double weightedPercentage = 0.0;
  std::vector<std::optional<uint64_t>> itemThresholds(type.items.size());
  if (cumulativeAtLeast)
    for (size_t itemIndex = 0; itemIndex != type.items.size(); ++itemIndex)
      if (const auto *resolved = queryItemMetadata(type, itemIndex))
        if (auto threshold = cumulativeAtLeast->find(resolved->templateItem);
            threshold != cumulativeAtLeast->end())
          itemThresholds[itemIndex] = threshold->second;
  for (uint64_t handle : type.instances) {
    auto instance = coverage.instances.find(handle);
    if (instance == coverage.instances.end())
      continue;
    CoverageResult current = queryInstance(
        instance->second, type, cumulativeAtLeast ? &itemThresholds : nullptr);
    if (current.contributes && instance->second.instanceWeight) {
      weightedPercentage +=
          current.percentage *
          static_cast<double>(instance->second.instanceWeight);
      totalWeight = saturatingAdd(totalWeight, instance->second.instanceWeight);
    }
    result.covered = saturatingAdd(result.covered, current.covered);
    result.total = saturatingAdd(result.total, current.total);
    ++instanceCount;
  }
  for (const auto &instance :
       collectLoadedFunctionalInstances(coverage, typeID, type)) {
    const FunctionalCoverageInstanceState *materialized = nullptr;
    if (materializeLoadedFunctionalInstance(coverage, instance, type,
                                            materialized) != TALOS_RT_OK)
      continue;
    CoverageResult current = queryInstance(
        *materialized, type, cumulativeAtLeast ? &itemThresholds : nullptr);
    if (current.contributes && materialized->instanceWeight) {
      weightedPercentage += current.percentage *
                            static_cast<double>(materialized->instanceWeight);
      totalWeight = saturatingAdd(totalWeight, materialized->instanceWeight);
    }
    result.covered = saturatingAdd(result.covered, current.covered);
    result.total = saturatingAdd(result.total, current.total);
    ++instanceCount;
  }
  if (totalWeight) {
    result.percentage = weightedPercentage / static_cast<double>(totalWeight);
    result.contributes = true;
  } else {
    result.percentage = type.typeWeight ? 0.0 : 100.0;
    result.covered = 0;
    result.total = 0;
  }
  if (outInstanceCount)
    *outInstanceCount = instanceCount;
  if (outTotalWeight)
    *outTotalWeight = totalWeight;
  return result;
}

talos_rt_status queryAllTypeConfigurations(CoverageState &coverage,
                                           uint64_t typeID,
                                           CoverageResult &result,
                                           uint64_t &instanceCount,
                                           uint64_t *outTypeWeight = nullptr) {
  if (!coverage.schema)
    return TALOS_RT_INVALID_DESIGN;
  indexFunctionalConfigurations(coverage);
  auto configurationRows = coverage.configurationsByType.find(typeID);
  if (configurationRows == coverage.configurationsByType.end() ||
      configurationRows->second.empty()) {
    talos_rt_status status = ensureFunctionalConstructionSchemas(coverage);
    if (status != TALOS_RT_OK)
      return status;
    if (!coverage.constructionSchemas->types.count(typeID))
      return TALOS_RT_INVALID_DESIGN;

    // A type query aggregates constructed instances.  Before the first
    // construction there is no constructor-resolved configuration to bind and
    // no bins contributing to the type result.  In particular, do not attempt
    // to evaluate constructor-dependent options or bin expressions without
    // their constructor values. IEEE 1800-2023 19.11 makes an empty aggregate
    // 0 percent with positive type weight and 100 percent with zero weight;
    // both optional counts are zero and it never contributes globally.
    result = {};
    auto options = coverage.typeOptions.find(typeID);
    const uint32_t weight = options != coverage.typeOptions.end()
                                ? options->second.weight.value_or(1)
                                : 1;
    result.percentage = weight ? 0.0 : 100.0;
    instanceCount = 0;
    if (outTypeWeight)
      *outTypeWeight = 0;
    return TALOS_RT_OK;
  }

  const auto &configurations = configurationRows->second;
  std::vector<const FunctionalCoverageTypeState *> types;
  types.reserve(configurations.size());
  for (const auto &configuration : configurations) {
    FunctionalCoverageTypeState *type = nullptr;
    talos_rt_status status =
        bindResolvedFunctionalType(coverage, typeID, configuration, type);
    if (status != TALOS_RT_OK)
      return status;
    types.push_back(type);
  }
  const bool mergeInstances = types.front()->mergeInstances;
  for (const FunctionalCoverageTypeState *type : types)
    if (type->mergeInstances != mergeInstances ||
        type->typeGoal != types.front()->typeGoal ||
        type->typeWeight != types.front()->typeWeight)
      return TALOS_RT_INVALID_DESIGN;
  if (outTypeWeight)
    *outTypeWeight = types.front()->typeWeight;

  result = {};
  instanceCount = 0;
  if (mergeInstances) {
    talos_rt_status status =
        queryMergedType(coverage, typeID, types, result, instanceCount);
    if (status != TALOS_RT_OK)
      return status;
  } else {
    IndexMap<uint64_t, uint64_t> cumulativeAtLeast;
    talos_rt_status thresholdStatus =
        collectCumulativeAtLeast(coverage, typeID, types, cumulativeAtLeast);
    if (thresholdStatus != TALOS_RT_OK)
      return thresholdStatus;
    double weightedPercentage = 0.0;
    uint64_t totalWeight = 0;
    for (const FunctionalCoverageTypeState *type : types) {
      uint64_t configurationInstances = 0;
      uint64_t configurationWeight = 0;
      CoverageResult current =
          queryType(coverage, typeID, *type, &configurationInstances,
                    &configurationWeight, &cumulativeAtLeast);
      if (current.contributes && configurationWeight) {
        weightedPercentage +=
            current.percentage * static_cast<double>(configurationWeight);
        totalWeight = saturatingAdd(totalWeight, configurationWeight);
      }
      result.covered = saturatingAdd(result.covered, current.covered);
      result.total = saturatingAdd(result.total, current.total);
      instanceCount = saturatingAdd(instanceCount, configurationInstances);
    }
    if (totalWeight) {
      result.percentage = weightedPercentage / static_cast<double>(totalWeight);
      result.contributes = true;
    } else {
      result.percentage = types.front()->typeWeight ? 0.0 : 100.0;
      result.covered = 0;
      result.total = 0;
    }
  }
  const double rawPercentage =
      result.total ? 100.0 * static_cast<double>(result.covered) /
                         static_cast<double>(result.total)
                   : 0.0;
  if (result.total && std::fabs(rawPercentage - result.percentage) > 1.0e-9) {
    // Constructor-resolved configurations can have unequal bin counts, so
    // their raw sum is not a numerator/denominator for the equally weighted
    // instance average required by IEEE 1800-2017 19.11.3. Return a bounded
    // reduced rational for that weighted type result.
    constexpr uint64_t denominator = 1000000000;
    result.covered = static_cast<uint64_t>(std::llround(
        result.percentage * static_cast<double>(denominator) / 100.0));
    result.total = denominator;
    uint64_t left = result.covered;
    uint64_t right = result.total;
    while (right) {
      uint64_t remainder = left % right;
      left = right;
      right = remainder;
    }
    if (left) {
      result.covered /= left;
      result.total /= left;
    }
  }
  return TALOS_RT_OK;
}

} // namespace

const talos::coverage::ResolvedFunctionalItem *
coverage::findResolvedFunctionalItem(
    const CoverageState &coverage, uint64_t typeID,
    const talos::coverage::Digest &configuration, uint64_t templateItem) {
  if (!coverage.schema || !templateItem)
    return nullptr;
  auto bound = coverage.types.find({typeID, configuration});
  if (bound == coverage.types.end() || !bound->second.queryMetadata)
    return nullptr;
  const auto &metadata = *bound->second.queryMetadata;
  auto exact = metadata.templateItemPositions.find(templateItem);
  if (exact != metadata.templateItemPositions.end())
    return &metadata.items[exact->second];

  if (!metadata.templates)
    return nullptr;
  auto source = metadata.templates->items.find(templateItem);
  if (source == metadata.templates->items.end())
    return nullptr;
  auto alias = metadata.inheritedItemPositions.find(std::make_pair(
      source->second.name, static_cast<uint32_t>(source->second.kind)));
  return alias == metadata.inheritedItemPositions.end() ||
                 alias->second >= metadata.items.size()
             ? nullptr
             : &metadata.items[alias->second];
}

namespace {

bool selectFunctionalItem(const CoverageState &coverage, uint64_t typeID,
                          uint64_t templateItem,
                          const FunctionalCoverageTypeState &type,
                          FunctionalCoverageTypeState &selected,
                          uint64_t *effectiveTemplateItem = nullptr) {
  const talos::coverage::ResolvedFunctionalItem *resolved =
      findResolvedFunctionalItem(coverage, typeID, type.configuration,
                                 templateItem);
  if (!resolved)
    return false;
  auto item = type.queryMetadata->itemPositions.find(resolved->id);
  if (item == type.queryMetadata->itemPositions.end())
    return false;
  const size_t index = item->second;
  if (index >= type.itemAggregating.size() || index >= type.itemGoals.size() ||
      index >= type.itemWeights.size() || index >= type.itemAtLeast.size() ||
      index >= type.typeItemGoals.size() ||
      index >= type.typeItemWeights.size())
    return false;

  selected = type;
  selected.items.assign(1, type.items[index]);
  selected.itemAggregating.assign(1, type.itemAggregating[index]);
  selected.itemGoals.assign(1, type.itemGoals[index]);
  selected.itemWeights.assign(1, type.itemWeights[index]);
  selected.itemAtLeast.assign(1, type.itemAtLeast[index]);
  selected.typeItemGoals.assign(1, type.typeItemGoals[index]);
  selected.typeItemWeights.assign(1, type.typeItemWeights[index]);
  selected.projectedItemIndex = index;
  // queryInstance applies the enclosing group goal after its item aggregate.
  // A point query has no enclosing-group normalization, so use the identity
  // goal and the point's own weight for its zero-denominator behavior.
  selected.instanceGoal = 100;
  selected.instanceWeight = type.itemWeights[index];
  // queryMergedType applies both item and group type goals. The selected point
  // already carries its type goal as the sole item; suppress the group layer.
  selected.typeGoal = 100;
  selected.typeWeight = type.typeItemWeights[index];
  if (effectiveTemplateItem)
    *effectiveTemplateItem = resolved->templateItem;
  return true;
}

CoverageResult queryFunctionalItemInstance(
    const FunctionalCoverageInstanceState &instance,
    const FunctionalCoverageTypeState &type,
    std::optional<uint64_t> cumulativeAtLeast = std::nullopt) {
  if (type.items.size() != 1 || type.itemGoals.size() != 1 ||
      type.itemWeights.size() != 1 || instance.bins.size() != type.bins.size())
    return {};
  return queryInstanceItem(instance, type, 0, false, type.projectedItemIndex,
                           cumulativeAtLeast);
}

talos_rt_status queryFunctionalItemType(
    const CoverageState &coverage, uint64_t typeID,
    const FunctionalCoverageTypeState &type, CoverageResult &result,
    uint64_t *outTotalWeight,
    std::optional<uint64_t> cumulativeAtLeast = std::nullopt) {
  result = {};
  uint64_t totalWeight = 0;
  double weightedPercentage = 0.0;
  auto accumulate =
      [&](const FunctionalCoverageInstanceState &instance) -> talos_rt_status {
    if (type.projectedItemIndex >= instance.itemWeights.size())
      return TALOS_RT_INVALID_DESIGN;
    // IEEE 19.11.3 weights each point/cross instance by its own option.weight,
    // including procedural changes. The enclosing group and the constructor's
    // default item profile do not determine this item's averaging weight.
    const uint32_t weight = instance.itemWeights[type.projectedItemIndex];
    CoverageResult current =
        queryFunctionalItemInstance(instance, type, cumulativeAtLeast);
    if (current.contributes && weight) {
      weightedPercentage += current.percentage * static_cast<double>(weight);
      totalWeight = saturatingAdd(totalWeight, weight);
    }
    result.covered = saturatingAdd(result.covered, current.covered);
    result.total = saturatingAdd(result.total, current.total);
    return TALOS_RT_OK;
  };
  for (uint64_t handle : type.instances) {
    auto instance = coverage.instances.find(handle);
    if (instance != coverage.instances.end()) {
      talos_rt_status status = accumulate(instance->second);
      if (status != TALOS_RT_OK)
        return status;
    }
  }
  for (const auto &loaded :
       collectLoadedFunctionalInstances(coverage, typeID, type)) {
    const FunctionalCoverageInstanceState *instance = nullptr;
    talos_rt_status materialize =
        materializeLoadedFunctionalInstance(coverage, loaded, type, instance);
    if (materialize != TALOS_RT_OK)
      return materialize;
    talos_rt_status status = accumulate(*instance);
    if (status != TALOS_RT_OK)
      return status;
  }
  if (totalWeight) {
    result.percentage = weightedPercentage / static_cast<double>(totalWeight);
    result.contributes = true;
  }
  if (outTotalWeight)
    *outTotalWeight = totalWeight;
  return TALOS_RT_OK;
}

talos_rt_status
queryMergedFunctionalItem(const CoverageState &coverage, uint64_t typeID,
                          const std::vector<FunctionalCoverageTypeState> &types,
                          CoverageResult &result) {
  if (!coverage.schema || types.empty())
    return TALOS_RT_INVALID_DESIGN;
  std::vector<const FunctionalCoverageTypeState *> selected;
  selected.reserve(types.size());
  for (const auto &type : types) {
    if (type.items.size() != 1 || type.typeItemGoals.size() != 1 ||
        type.typeItemWeights.size() != 1)
      return TALOS_RT_INVALID_DESIGN;
    selected.push_back(&type);
  }
  uint64_t ignoredInstanceCount = 0;
  return queryMergedType(coverage, typeID, selected, result,
                         ignoredInstanceCount);
}

void makeFunctionalCountsConsistent(CoverageResult &result) {
  const double rawPercentage =
      result.total ? 100.0 * static_cast<double>(result.covered) /
                         static_cast<double>(result.total)
                   : 0.0;
  if (!result.total || std::fabs(rawPercentage - result.percentage) <= 1.0e-9)
    return;
  constexpr uint64_t denominator = 1000000000;
  result.covered = static_cast<uint64_t>(std::llround(
      result.percentage * static_cast<double>(denominator) / 100.0));
  result.total = denominator;
  uint64_t left = result.covered;
  uint64_t right = result.total;
  while (right) {
    uint64_t remainder = left % right;
    left = right;
    right = remainder;
  }
  if (left) {
    result.covered /= left;
    result.total /= left;
  }
}

talos_rt_status queryAllItemConfigurations(CoverageState &coverage,
                                           uint64_t typeID,
                                           uint64_t templateItem,
                                           CoverageResult &result) {
  if (!coverage.schema || !templateItem)
    return TALOS_RT_INVALID_DESIGN;
  talos_rt_status templateStatus =
      ensureFunctionalConstructionSchemas(coverage);
  if (templateStatus != TALOS_RT_OK)
    return templateStatus;
  auto templateSchema = coverage.constructionSchemas->items.find(templateItem);
  if (templateSchema == coverage.constructionSchemas->items.end() ||
      templateSchema->second.type != typeID)
    return TALOS_RT_INVALID_DESIGN;

  std::vector<FunctionalCoverageTypeState> selectedTypes;
  indexFunctionalConfigurations(coverage);
  auto configurations = coverage.configurationsByType.find(typeID);
  if (configurations != coverage.configurationsByType.end()) {
    for (const auto &configuration : configurations->second) {
      FunctionalCoverageTypeState *type = nullptr;
      talos_rt_status status =
          bindResolvedFunctionalType(coverage, typeID, configuration, type);
      if (status != TALOS_RT_OK)
        return status;
      selectedTypes.emplace_back();
      if (!selectFunctionalItem(coverage, typeID, templateItem, *type,
                                selectedTypes.back()))
        return TALOS_RT_INVALID_DESIGN;
    }
  }
  if (selectedTypes.empty()) {
    // Like the enclosing type query, a static item query has no contributing
    // bins until an instance establishes a constructor-resolved
    // configuration.  Return the empty aggregate without speculatively
    // resolving constructor-time expressions.
    result = {};
    auto options = coverage.typeOptions.find(typeID);
    if (options != coverage.typeOptions.end()) {
      auto weight = options->second.itemWeights.find(templateItem);
      if (weight != options->second.itemWeights.end() && !weight->second)
        result.percentage = 100.0;
    }
    return TALOS_RT_OK;
  }

  const bool mergeInstances = selectedTypes.front().mergeInstances;
  const uint32_t typeGoal = selectedTypes.front().typeItemGoals.front();
  const uint32_t typeWeight = selectedTypes.front().typeItemWeights.front();
  for (const auto &type : selectedTypes)
    if (type.mergeInstances != mergeInstances ||
        type.typeItemGoals.front() != typeGoal ||
        type.typeItemWeights.front() != typeWeight)
      return TALOS_RT_INVALID_DESIGN;

  result = {};
  if (mergeInstances) {
    talos_rt_status status =
        queryMergedFunctionalItem(coverage, typeID, selectedTypes, result);
    if (status != TALOS_RT_OK)
      return status;
  } else {
    std::vector<const FunctionalCoverageTypeState *> projectedTypes;
    projectedTypes.reserve(selectedTypes.size());
    for (const auto &type : selectedTypes)
      projectedTypes.push_back(&type);
    IndexMap<uint64_t, uint64_t> cumulativeAtLeast;
    talos_rt_status thresholdStatus = collectCumulativeAtLeast(
        coverage, typeID, projectedTypes, cumulativeAtLeast);
    if (thresholdStatus != TALOS_RT_OK)
      return thresholdStatus;
    const std::optional<uint64_t> itemAtLeast =
        cumulativeAtLeast.count(templateItem)
            ? std::optional<uint64_t>(cumulativeAtLeast.at(templateItem))
            : std::nullopt;
    double weightedPercentage = 0.0;
    uint64_t totalWeight = 0;
    for (const auto &type : selectedTypes) {
      uint64_t instanceWeight = 0;
      CoverageResult current;
      talos_rt_status status = queryFunctionalItemType(
          coverage, typeID, type, current, &instanceWeight, itemAtLeast);
      if (status != TALOS_RT_OK)
        return status;
      if (current.contributes && instanceWeight) {
        weightedPercentage +=
            current.percentage * static_cast<double>(instanceWeight);
        totalWeight = saturatingAdd(totalWeight, instanceWeight);
      }
      result.covered = saturatingAdd(result.covered, current.covered);
      result.total = saturatingAdd(result.total, current.total);
    }
    if (totalWeight) {
      result.percentage = weightedPercentage / static_cast<double>(totalWeight);
      result.contributes = true;
    } else {
      result.percentage = typeWeight ? 0.0 : 100.0;
      result.covered = 0;
      result.total = 0;
    }
  }
  makeFunctionalCountsConsistent(result);
  return TALOS_RT_OK;
}

talos_rt_status writeResult(const CoverageResult &result, double *outPercentage,
                            int32_t *outCovered, int32_t *outTotal) {
  if (!outPercentage || !outCovered || !outTotal)
    return TALOS_RT_INVALID_ARGUMENT;
  *outPercentage = std::max(0.0, std::min(100.0, result.percentage));
  *outCovered = saturateI32(result.covered);
  *outTotal = saturateI32(result.total);
  return TALOS_RT_OK;
}

} // namespace

extern "C" talos_rt_status talos_rt_v1_covergroup_instance_query(
    talos_rt_context *context, talos_rt_covergroup_v1 handle, uint64_t itemID,
    double *outPercentage, int32_t *outCovered, int32_t *outTotal) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, false);
    if (!handle)
      return TALOS_RT_NULL_HANDLE;
    if (!coverage)
      return TALOS_RT_INVALID_HANDLE;
    auto found = coverage->instances.find(handle);
    if (found == coverage->instances.end())
      return TALOS_RT_INVALID_HANDLE;
    auto type = coverage->types.find(
        {found->second.typeID, found->second.configuration});
    if (type == coverage->types.end())
      return TALOS_RT_INVALID_DESIGN;
    auto &instance = found->second;
    const auto &profile = type->second;
    bool merged = profile.mergeInstances && !profile.getInstCoverage;
    if (itemID) {
      const auto *resolved = findResolvedFunctionalItem(
          *coverage, instance.typeID, instance.configuration, itemID);
      if (!resolved)
        return TALOS_RT_INVALID_DESIGN;
      if (merged) {
        CoverageResult result;
        talos_rt_status status = queryAllItemConfigurations(
            *coverage, instance.typeID, resolved->templateItem, result);
        if (status != TALOS_RT_OK)
          return status;
        return writeResult(result, outPercentage, outCovered, outTotal);
      }
      const auto &positions = profile.queryMetadata->itemPositions;
      auto position = positions.find(resolved->id);
      if (position == positions.end())
        return TALOS_RT_INVALID_DESIGN;
      size_t index = position->second;
      // IEEE 1800-2023 19.11 (LRM 40366–40376) computes this instance's
      // coverage. Use the existing profile directly, avoiding a copy of all
      // its bins, and recompute the result after the instance changes.
      auto result = instance.itemCoverageQueries.find(index);
      if (result == instance.itemCoverageQueries.end()) {
        CoverageResult computed = queryInstanceItem(instance, profile, index);
        result = instance.itemCoverageQueries.emplace(index, computed).first;
      }
      return writeResult(result->second, outPercentage, outCovered, outTotal);
    }
    // IEEE 1800-2017 Table 19-1: get_inst_coverage only changes behavior when
    // merge_instances is enabled. Without per-instance tracking, the instance
    // method returns the same cumulative union as get_coverage().
    if (merged) {
      CoverageResult result;
      uint64_t instanceCount = 0;
      talos_rt_status status = queryAllTypeConfigurations(
          *coverage, found->second.typeID, result, instanceCount);
      if (status != TALOS_RT_OK)
        return status;
      return writeResult(result, outPercentage, outCovered, outTotal);
    }
    if (!instance.groupCoverageQuery)
      instance.groupCoverageQuery = queryInstance(instance, profile);
    return writeResult(*instance.groupCoverageQuery, outPercentage, outCovered,
                       outTotal);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status
talos_rt_v1_covergroup_type_query(talos_rt_context *context, uint64_t typeID,
                                  uint64_t itemID, double *outPercentage,
                                  int32_t *outCovered, int32_t *outTotal) {
  if (!context || !typeID || !outPercentage || !outCovered || !outTotal)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, true);
    CoverageResult result;
    if (itemID) {
      talos_rt_status status =
          queryAllItemConfigurations(*coverage, typeID, itemID, result);
      return status == TALOS_RT_OK
                 ? writeResult(result, outPercentage, outCovered, outTotal)
                 : status;
    }
    uint64_t instanceCount = 0;
    talos_rt_status status =
        queryAllTypeConfigurations(*coverage, typeID, result, instanceCount);
    if (status != TALOS_RT_OK)
      return status;
    return writeResult(result, outPercentage, outCovered, outTotal);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status
talos_rt_v1_functional_coverage_get(talos_rt_context *context,
                                    double *outPercentage) {
  if (!context || !outPercentage)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    CoverageState *coverage = coverageState(context, true);
    std::set<uint64_t> typeIDs;
    for (const auto &[key, type] : coverage->types) {
      (void)type;
      typeIDs.insert(key.typeID);
    }
    if (coverage->schema)
      for (const auto &instance : coverage->schema->resolvedInstances)
        typeIDs.insert(instance.type);

    double weighted = 0.0;
    uint64_t totalWeight = 0;
    for (uint64_t typeID : typeIDs) {
      uint64_t instanceCount = 0;
      uint64_t typeWeight = 0;
      CoverageResult result;
      talos_rt_status status = queryAllTypeConfigurations(
          *coverage, typeID, result, instanceCount, &typeWeight);
      if (status != TALOS_RT_OK)
        return status;
      if (!instanceCount || !result.contributes || !typeWeight)
        continue;
      weighted += result.percentage * static_cast<double>(typeWeight);
      totalWeight = saturatingAdd(totalWeight, typeWeight);
    }
    // IEEE 1800-2017 Tables 19-3 and 19-11: each covergroup type contributes
    // with type_option.weight. The global query is 100 when there are no
    // contributing nonzero-weight types.
    *outPercentage =
        totalWeight ? weighted / static_cast<double>(totalWeight) : 100.0;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}
