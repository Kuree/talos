//===- CoverageFunctionalSchemas.cpp - Functional coverage schemas --------===//
//
// Construction schemas of the templates (partitioned once per type), the
// configuration index and the prepared construction's selection index. The
// value-set query and prepared cross-value index types are in
// CoverageShared.h.
//
//===----------------------------------------------------------------------===//

#include "CoverageShared.h"

using namespace talos::runtime::coverage;

std::atomic<uint64_t> coverage::nextCoveragePreparationStamp{1};

// Index each physical bin once; reused crosses share their target geometry.
void coverage::initializeSelectionIndex(
    PreparedFunctionalConstruction &index,
    const talos::coverage::Database &schema,
    FunctionalCoverageSetQueryIndex &queries, uint64_t type,
    const talos::coverage::Digest &configuration,
    const std::unordered_set<uint64_t> &suppressed) {
  using namespace talos::coverage;
  index.borrowedSchema = &schema;
  index.borrowedQueries = &queries;
  index.suppressedTransitions = suppressed;
  constexpr uint32_t omitted =
      FunctionalBinDefault | FunctionalBinDefaultSequence |
      FunctionalBinIgnore | FunctionalBinIllegal | FunctionalBinEmpty;
  for (const auto &bin : schema.resolvedFunctionalBins)
    if (bin.type == type && bin.configuration == configuration &&
        (bin.kind == FunctionalBinKind::State ||
         bin.kind == FunctionalBinKind::Transition) &&
        !(bin.flags & omitted))
      index.binsByItem[bin.item].push_back(bin.id);
  for (auto &[item, bins] : index.binsByItem) {
    (void)item;
    sortByKey(bins.begin(), bins.end(), [](uint64_t id) { return id; });
  }
  for (const auto &binding : schema.resolvedCrossSelectorBindings)
    if (binding.type == type && binding.configuration == configuration) {
      auto count = queries.matchCount(binding);
      if (detail::DecisionCountProjectionIndex::compareMagnitudes(
              count, index.maximumMatchCount) > 0)
        index.maximumMatchCount = std::move(count);
    }
}

std::shared_ptr<PreparedCrossValueIndex>
coverage::selectionKernel(PreparedFunctionalConstruction &index,
                          const talos::coverage::CrossPlan &plan) {
  std::vector<uint64_t> targets;
  targets.reserve(plan.targetCount);
  for (uint32_t ordinal = 0; ordinal != plan.targetCount; ++ordinal)
    targets.push_back(
        index.database().crossTargets[plan.firstTarget + ordinal].target);
  auto cached = index.crosses.find(targets);
  if (cached != index.crosses.end())
    return cached->second;
  auto kernel = std::make_shared<PreparedCrossValueIndex>(index);
  kernel->build(plan);
  index.crosses.emplace(std::move(targets), kernel);
  return kernel;
}

IndexMap<uint64_t, FunctionalCoverageConstructionSchemas::TypeProfile>
coverage::staticFunctionalTypeProfiles(
    const talos::coverage::Database &schema) {
  using namespace talos::coverage;
  IndexMap<uint64_t, FunctionalCoverageConstructionSchemas::TypeProfile>
      profiles;
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>, uint64_t> items;
  for (const auto &row : schema.resolvedFunctionalItems)
    items.emplace(std::make_tuple(row.type, row.configuration, row.id),
                  row.templateItem);
  for (const auto &row : schema.functionalConfigurations)
    profiles[row.type];
  for (const auto &row : schema.functionalConfigurationOptions) {
    if (row.scope != FunctionalOptionScopeKind::Type ||
        row.option == FunctionalConfigurationOptionKind::DistributeFirst)
      continue;
    uint64_t fallback =
        row.option == FunctionalConfigurationOptionKind::Goal     ? 100
        : row.option == FunctionalConfigurationOptionKind::Weight ? 1
                                                                  : 0;
    auto fallbackKind = row.option == FunctionalConfigurationOptionKind::Comment
                            ? FunctionalConfigurationValueKind::String
                            : FunctionalConfigurationValueKind::Unsigned;
    if (row.valueKind == fallbackKind && row.value == fallback &&
        row.stringValue.empty())
      continue;
    uint64_t owner =
        row.ownerKind == FunctionalConfigurationOptionOwnerKind::Group
            ? row.type
            : items.at({row.type, row.configuration, row.owner});
    profiles[row.type].emplace(
        std::make_tuple(row.ownerKind, owner, row.option),
        std::make_tuple(row.valueKind, row.value, row.stringValue));
  }
  return profiles;
}

talos_rt_status
coverage::ensureFunctionalConstructionSchemas(CoverageState &coverage) {
  using namespace talos::coverage;
  if (!coverage.schema)
    return TALOS_RT_INVALID_DESIGN;
  const auto &source = *coverage.schema;
  if (coverage.constructionSchemas &&
      coverage.constructionSchemas->schemaFingerprint ==
          source.schemaFingerprint)
    return TALOS_RT_OK;

  auto prepared = std::make_shared<FunctionalCoverageConstructionSchemas>();
  if (!prepared->hierarchy.build(source.functionalTypes))
    return TALOS_RT_INVALID_DESIGN;
  prepared->schemaFingerprint = source.schemaFingerprint;
  prepared->loadedTypeProfiles = staticFunctionalTypeProfiles(source);
  IndexMap<uint64_t, std::shared_ptr<Database>> types;
  IndexMap<uint64_t, const Scope *> scopes;
  for (const auto &scope : source.scopes)
    scopes.emplace(scope.id, &scope);
  for (const auto &type : source.functionalTypes) {
    auto scope = scopes.find(type.scope);
    if (scope == scopes.end())
      return TALOS_RT_INVALID_DESIGN;
    auto schema = std::make_shared<Database>();
    schema->flags = source.flags;
    schema->producer = source.producer;
    schema->functionalTypes.push_back(type);
    // The shared hierarchy above validates ancestry once. A private
    // construction projection does not clone each type's ancestor closure.
    schema->functionalTypes.back().base = 0;
    schema->scopes.push_back(*scope->second);
    // This is a private validation projection, never a persisted hierarchy.
    schema->scopes.back().parent = 0;
    types.emplace(type.id, std::move(schema));
  }
  auto schemaFor = [&](uint64_t type) -> Database & { return *types.at(type); };
  IndexMap<uint64_t, uint64_t> itemTypes, binTypes;
  IndexMap<std::pair<FunctionalExpressionOwnerKind, uint64_t>, uint64_t> owners;
  using Owner = FunctionalExpressionOwnerKind;
  for (const auto &type : source.functionalTypes)
    owners.emplace(std::make_pair(Owner::Type, type.id), type.id);
  for (const auto &row : source.functionalItems) {
    schemaFor(row.type).functionalItems.push_back(row);
    itemTypes.emplace(row.id, row.type);
    owners.emplace(std::make_pair(Owner::Item, row.id), row.type);
    prepared->itemIDs.insert(row.id);
    prepared->items.emplace(row.id, row);
  }
  for (const auto &row : source.functionalBins) {
    uint64_t type = itemTypes.at(row.item);
    schemaFor(type).functionalBins.push_back(row);
    binTypes.emplace(row.id, type);
    owners.emplace(std::make_pair(Owner::Bin, row.id), type);
    prepared->binIDs.insert(row.id);
  }
  IndexMap<uint64_t, std::vector<uint64_t>> containerTypeUsers;
  IndexSet<std::pair<uint64_t, uint64_t>> containerTypeUses;
  IndexSet<std::pair<uint64_t, uint64_t>> nominalTypeUses;
  for (const auto &row : source.functionalFormals) {
    schemaFor(row.type).functionalFormals.push_back(row);
    owners.emplace(std::make_pair(Owner::Formal, row.id), row.type);
    if (row.valueType) {
      prepared->formalValueTypes.emplace(row.id, row.valueType);
      if (row.resultKind == FunctionalExpressionResultKind::Covergroup) {
        if (row.valueType != row.type &&
            nominalTypeUses.emplace(row.type, row.valueType).second) {
          auto &schema = schemaFor(row.type);
          std::string hierarchy = "type." + std::to_string(row.valueType);
          if (hierarchy == schema.functionalTypes.front().hierarchy)
            hierarchy += "_";
          // Borrow only the target's identity for relational validation.
          // Its plans, scopes, names and inheritance remain shared globally.
          schema.functionalTypes.push_back(
              {row.valueType, schema.scopes.front().id, "reference", 0,
               schemaFor(row.valueType).functionalTypes.front().languageVersion,
               std::move(hierarchy)});
        }
        continue;
      }
      if (containerTypeUses.emplace(row.valueType, row.type).second)
        containerTypeUsers[row.valueType].push_back(row.type);
    }
  }
  for (const auto &row : source.functionalContainerTypes) {
    prepared->containerTypes.emplace(row.id, row);
    for (uint64_t type : containerTypeUsers[row.id])
      schemaFor(type).functionalContainerTypes.push_back(row);
  }
  for (const auto &row : source.functionalAggregateTypes) {
    prepared->aggregateTypes.emplace(row.id, row);
    for (uint64_t type : containerTypeUsers[row.id])
      schemaFor(type).functionalAggregateTypes.push_back(row);
  }
  for (const auto &row : source.functionalClassTypes) {
    prepared->classTypes.emplace(row.id, row);
    for (uint64_t type : containerTypeUsers[row.id])
      schemaFor(type).functionalClassTypes.push_back(row);
  }
  for (const auto &row : source.functionalVirtualInterfaceTypes) {
    prepared->virtualInterfaceTypes.emplace(row.id, row.interfaceType);
    for (uint64_t type : containerTypeUsers[row.id])
      schemaFor(type).functionalVirtualInterfaceTypes.push_back(row);
  }
  for (const auto &row : source.functionalVirtualInterfaceScopes)
    prepared->virtualInterfaceScopes.emplace(row.id, row.interfaceType);
  auto appendSpan = [](auto &destination, const auto &rows, uint32_t first,
                       uint32_t count) {
    destination.insert(destination.end(), rows.begin() + first,
                       rows.begin() + first + count);
  };
  for (const auto &row : source.functionalValueSets) {
    uint64_t type = itemTypes.at(row.item);
    auto &schema = schemaFor(type);
    auto set = row;
    set.firstAtom = schema.functionalValueAtoms.size();
    for (uint32_t i = 0; i != row.atomCount; ++i) {
      auto atom = source.functionalValueAtoms[row.firstAtom + i];
      const uint32_t first = atom.firstLimb;
      atom.firstLimb = schema.functionalValueLimbs.size();
      appendSpan(schema.functionalValueLimbs, source.functionalValueLimbs,
                 first, atom.limbCount);
      schema.functionalValueAtoms.push_back(atom);
    }
    schema.functionalValueSets.push_back(set);
    owners.emplace(std::make_pair(Owner::ValueSet, row.id), type);
    prepared->valueSetIDs.insert(row.id);
  }
  for (const auto &row : source.exclusions)
    if (row.metric == MetricKind::Functional)
      schemaFor(binTypes.at(row.entity)).exclusions.push_back(row);
  for (const auto &row : source.functionalBinPlans)
    schemaFor(binTypes.at(row.bin)).functionalBinPlans.push_back(row);
  for (const auto &row : source.transitionPrograms) {
    auto &schema = schemaFor(itemTypes.at(row.item));
    auto program = row;
    program.firstAlternative = schema.transitionAlternatives.size();
    for (uint32_t i = 0; i != row.alternativeCount; ++i) {
      auto alternative =
          source.transitionAlternatives[row.firstAlternative + i];
      const uint32_t first = alternative.firstStep;
      alternative.firstStep = schema.transitionSteps.size();
      appendSpan(schema.transitionSteps, source.transitionSteps, first,
                 alternative.stepCount);
      schema.transitionAlternatives.push_back(alternative);
    }
    schema.transitionPrograms.push_back(program);
  }
  for (const auto &row : source.crossPlans) {
    auto &schema = schemaFor(itemTypes.at(row.item));
    auto plan = row;
    plan.firstTarget = schema.crossTargets.size();
    plan.firstBin = schema.crossBins.size();
    appendSpan(schema.crossTargets, source.crossTargets, row.firstTarget,
               row.targetCount);
    appendSpan(schema.crossBins, source.crossBins, row.firstBin, row.binCount);
    schema.crossPlans.push_back(plan);
  }
  for (const auto &row : source.crossSelectorNodes) {
    uint64_t type = itemTypes.at(row.cross);
    auto &schema = schemaFor(type);
    auto node = row;
    node.firstOperand = schema.crossSelectorOperands.size();
    appendSpan(schema.crossSelectorOperands, source.crossSelectorOperands,
               row.firstOperand, row.operandCount);
    schema.crossSelectorNodes.push_back(node);
    owners.emplace(std::make_pair(Owner::Selector, row.id), type);
  }
  for (const auto &row : source.crossPredicateNodes) {
    auto &schema =
        schemaFor(owners.at(std::make_pair(Owner::Selector, row.selector)));
    auto node = row;
    node.firstOperand = schema.crossPredicateOperands.size();
    appendSpan(schema.crossPredicateOperands, source.crossPredicateOperands,
               row.firstOperand, row.operandCount);
    schema.crossPredicateNodes.push_back(node);
  }
  for (const auto &row : source.functionalTupleSets) {
    auto &schema = schemaFor(itemTypes.at(row.cross));
    auto set = row;
    set.firstTuple = schema.functionalTupleSetTuples.size();
    for (uint32_t i = 0; i != row.tupleCount; ++i) {
      auto tuple = source.functionalTupleSetTuples[row.firstTuple + i];
      const uint32_t first = tuple.firstComponent;
      tuple.firstComponent = schema.functionalTupleSetComponents.size();
      appendSpan(schema.functionalTupleSetComponents,
                 source.functionalTupleSetComponents, first,
                 tuple.componentCount);
      schema.functionalTupleSetTuples.push_back(tuple);
    }
    schema.functionalTupleSets.push_back(set);
  }
  for (const auto &row : source.functionalExpressions)
    schemaFor(owners.at({row.ownerKind, row.owner}))
        .functionalExpressions.push_back(row);
  for (const auto &row : source.functionalOptionPlans) {
    uint64_t type =
        row.ownerKind == FunctionalConfigurationOptionOwnerKind::Group
            ? row.owner
            : itemTypes.at(row.owner);
    schemaFor(type).functionalOptionPlans.push_back(row);
  }
  for (auto &[id, schema] : types) {
    sortByKey(schema->functionalTypes.begin(), schema->functionalTypes.end(),
              [](const auto &type) { return type.id; });
    schema->schemaFingerprint = computeSchemaFingerprint(*schema);
    prepared->types.emplace(id, std::move(schema));
  }
  coverage.constructionSchemas = std::move(prepared);
  return TALOS_RT_OK;
}

talos_rt_status
coverage::indexFunctionalConfigurations(CoverageState &coverage) {
  if (coverage.configurationIndexSchema != coverage.schema.get()) {
    IndexMap<uint64_t, std::vector<talos::coverage::Digest>> prepared;
    IndexSet<FunctionalCoverageTypeKey> keys;
    for (const auto &row : coverage.schema->functionalConfigurations) {
      prepared[row.type].push_back(row.configuration);
      keys.insert({row.type, row.configuration});
    }
    coverage.configurationsByType = std::move(prepared);
    coverage.configurationKeys = std::move(keys);
    coverage.payloadlessConfigurations = {};
    coverage.configurationIndexSchema = coverage.schema.get();
    coverage.indexedConfigurations =
        coverage.schema->functionalConfigurations.size();
  }
  // Incremental indexing visits each appended configuration exactly once.
  // Advance only after both insertions succeed, so allocation failure is
  // retryable.
  while (coverage.indexedConfigurations <
         coverage.schema->functionalConfigurations.size()) {
    const auto &row =
        coverage.schema
            ->functionalConfigurations[coverage.indexedConfigurations];
    coverage.configurationKeys.insert({row.type, row.configuration});
    auto &configurations = coverage.configurationsByType[row.type];
    if (configurations.empty() || configurations.back() != row.configuration)
      configurations.push_back(row.configuration);
    ++coverage.indexedConfigurations;
  }
  return TALOS_RT_OK;
}
