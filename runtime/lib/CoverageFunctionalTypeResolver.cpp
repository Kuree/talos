//===- CoverageFunctionalTypeResolver.cpp - Static functional types -------===//
//
// FunctionalTypeResolver: resolves one static functional coverage type for an
// instance's construction values (options, value sets, fingerprints,
// publication); its bins and crosses are in CoverageFunctionalBins.cpp and
// CoverageFunctionalCrosses.cpp.
//
//===----------------------------------------------------------------------===//

#include "CoverageFunctionalTypeResolver.h"

using namespace talos::runtime::coverage;

const talos_rt_functional_value_v1 *
FunctionalTypeResolver::expressionValue(uint64_t id) const {
  auto entry = expressionValues.find(id);
  return entry == expressionValues.end() ? nullptr : entry->second;
}

const talos::coverage::FunctionalExpression *
FunctionalTypeResolver::expressionSchema(uint64_t id) const {
  auto entry = expressionSchemas.find(id);
  return entry == expressionSchemas.end() ? nullptr : entry->second;
}

std::optional<double> FunctionalTypeResolver::decodeRealBound(
    const talos_rt_functional_value_v1 &value, uint64_t expressionID,
    bool &hasUnknown) const {
  using namespace talos::coverage;
  if (isFunctionalRealValueKind(value.kind))
    return functionalRealValue(value);
  const auto *expression = expressionSchema(expressionID);
  FunctionalInteger integer;
  bool unknown = false;
  if (!expression ||
      expression->resultKind != FunctionalExpressionResultKind::Integral ||
      !decodeFunctionalInteger(value, expression->signedness, integer, unknown))
    return std::nullopt;
  hasUnknown |= unknown;
  long double magnitude = floatingFunctionalMagnitude(integer.magnitude);
  return static_cast<double>(integer.negative ? -magnitude : magnitude);
}

uint64_t FunctionalTypeResolver::effectiveAtLeast(uint64_t item) const {
  auto found = itemAtLeast.find(item);
  if (found != itemAtLeast.end())
    return found->second;
  return groupAtLeast.value_or(1);
}

uint64_t FunctionalTypeResolver::effectiveAutoBinMax(uint64_t item) const {
  auto found = itemAutoBinMax.find(item);
  if (found != itemAutoBinMax.end())
    return found->second;
  return groupAutoBinMax.value_or(64);
}

bool FunctionalTypeResolver::effectiveCrossRetainAutoBins(uint64_t item) const {
  auto found = itemCrossRetainAutoBins.find(item);
  if (found != itemCrossRetainAutoBins.end())
    return found->second;
  return groupCrossRetainAutoBins.value_or(true);
}

double FunctionalTypeResolver::effectiveRealInterval(uint64_t item) const {
  auto found = itemRealInterval.find(item);
  return found == itemRealInterval.end() ? groupRealInterval : found->second;
}

FunctionalTypeResolver::PendingSet FunctionalTypeResolver::packPendingSet(
    const PendingSet &base, const std::vector<PendingAtom> &atoms,
    uint64_t setID, uint64_t binID, uint32_t expansionOrdinal) {
  PendingSet result;
  result.set = base.set;
  result.set.id = setID;
  result.set.ownerBin = binID;
  result.set.ownerOrdinal = expansionOrdinal;
  result.set.firstAtom = 0;
  result.set.atomCount = static_cast<uint32_t>(atoms.size());
  for (uint32_t atomOrdinal = 0; atomOrdinal != atoms.size(); ++atomOrdinal) {
    PendingAtom unpacked = atoms[atomOrdinal];
    unpacked.atom.valueSet = setID;
    unpacked.atom.ordinal = atomOrdinal;
    unpacked.atom.firstLimb = static_cast<uint32_t>(result.limbs.size());
    for (uint32_t limbOrdinal = 0; limbOrdinal != unpacked.limbs.size();
         ++limbOrdinal) {
      unpacked.limbs[limbOrdinal].valueSet = setID;
      unpacked.limbs[limbOrdinal].atomOrdinal = atomOrdinal;
      unpacked.limbs[limbOrdinal].ordinal = limbOrdinal;
    }
    result.atoms.push_back(unpacked.atom);
    result.limbs.insert(result.limbs.end(), unpacked.limbs.begin(),
                        unpacked.limbs.end());
  }
  return result;
}

talos_rt_status FunctionalTypeResolver::run() {
  if (talos_rt_status status = indexTemplates(); status != TALOS_RT_OK)
    return status;
  if (talos_rt_status status = resolveOptions(); status != TALOS_RT_OK)
    return status;
  if (talos_rt_status status = resolveBins(); status != TALOS_RT_OK)
    return status;
  if (talos_rt_status status = resolveDefaultArrays(); status != TALOS_RT_OK)
    return status;
  if (talos_rt_status status = addAutomaticBins(); status != TALOS_RT_OK)
    return status;
  if (talos_rt_status status = packBinGroups(); status != TALOS_RT_OK)
    return status;
  if (talos_rt_status status = resolveCrossSelectors(); status != TALOS_RT_OK)
    return status;
  if (talos_rt_status status = packValueSets(); status != TALOS_RT_OK)
    return status;
  if (talos_rt_status status = fingerprintRows(); status != TALOS_RT_OK)
    return status;
  if (prepared)
    return recordPreparedConstruction();
  if (talos_rt_status status = resolveCrosses(); status != TALOS_RT_OK)
    return status;
  return publish();
}

talos_rt_status FunctionalTypeResolver::indexTemplates() {
  using namespace talos::coverage;

  std::vector<const FunctionalItem *> templateItems;
  for (const auto &item : schema.functionalItems)
    if (item.type == typeID)
      templateItems.push_back(&item);
  sortByKey(templateItems.begin(), templateItems.end(),
            [](const auto *item) { return std::tie(item->ordinal, item->id); });
  IndexMap<uint64_t, uint32_t> itemOrdinals;
  for (const auto *item : templateItems)
    itemOrdinals.emplace(item->id, item->ordinal);

  for (const FunctionalItem *item : templateItems) {
    uint64_t id = resolvedFunctionalID("functional.resolved.item", typeID,
                                       item->id, 0, itemIDs);
    if (!id)
      return TALOS_RT_INVALID_DESIGN;
    itemIDs.insert(id);
    resolvedItemPositions.emplace(id, resolvedItemRows.size());
    resolvedItemRows.push_back({typeID,
                                {},
                                id,
                                item->id,
                                item->name,
                                item->kind,
                                item->flags,
                                item->goal,
                                item->weight,
                                item->ordinal,
                                item->hierarchy});
    resolvedItems.emplace(item->id, id);
  }

  for (const auto &bin : schema.functionalBins)
    if (resolvedItems.count(bin.item))
      templateBins.push_back(&bin);
  sortByKey(templateBins.begin(), templateBins.end(), [&](const auto *bin) {
    return std::make_tuple(itemOrdinals.at(bin->item), bin->ordinal, bin->id);
  });

  for (uint64_t i = 0; i != expressionCount; ++i)
    expressionValues.emplace(expressions[i].id, &expressions[i]);
  for (const auto &row : schema.functionalExpressions) {
    expressionSchemas.emplace(row.id, &row);
    if (row.ownerKind == FunctionalExpressionOwnerKind::Item &&
        row.role == FunctionalExpressionRole::CoverpointSample)
      coverpointSamples.emplace(row.owner, &row);
    if (row.ownerKind == FunctionalExpressionOwnerKind::Bin &&
        row.role == FunctionalExpressionRole::BinWith)
      binWithExpressions[row.owner].push_back(&row);
  }
  for (auto &[bin, predicates] : binWithExpressions) {
    (void)bin;
    sortByKey(predicates.begin(), predicates.end(),
              [](const auto *row) { return row->ownerOrdinal; });
  }
  for (const auto &row : schema.crossPlans)
    templateCrossPlans.emplace(row.item, &row);
  for (const auto &row : schema.functionalBinPlans)
    binPlans.emplace(row.bin, &row);
  for (const auto &row : schema.transitionPrograms)
    transitionPrograms.emplace(row.bin, &row);
  for (const auto &row : schema.functionalValueSets)
    valueSets.emplace(row.id, &row);
  for (const auto *bin : templateBins)
    if ((bin->flags & FunctionalBinAutomatic) ||
        ((bin->kind == FunctionalBinKind::State ||
          bin->kind == FunctionalBinKind::Transition) &&
         !(bin->flags & (FunctionalBinIgnore | FunctionalBinIllegal))))
      suppressAutomaticBins.insert(bin->item);
  return TALOS_RT_OK;
}

talos_rt_status FunctionalTypeResolver::resolveOptions() {
  using namespace talos::coverage;
  std::optional<size_t> distributeFirstRow;
  for (const FunctionalOptionPlan &plan : schema.functionalOptionPlans) {
    const bool group =
        plan.ownerKind == FunctionalConfigurationOptionOwnerKind::Group;
    auto resolvedOwner = resolvedItems.end();
    if (group) {
      if (plan.owner != typeID)
        continue;
    } else {
      resolvedOwner = resolvedItems.find(plan.owner);
      if (resolvedOwner == resolvedItems.end())
        continue;
    }
    const FunctionalExpression *expression = expressionSchema(plan.expression);
    const talos_rt_functional_value_v1 *encoded =
        expressionValue(plan.expression);
    // An instance name is mutable metadata, not resolved schema. Validate its
    // constructor result here, but do not add it to the configuration rows or
    // fingerprint. covergroup_create copies the value into the live instance.
    if (plan.option == FunctionalConfigurationOptionKind::Name) {
      if (!group || !expression || !encoded ||
          expression->resultKind != FunctionalExpressionResultKind::String ||
          encoded->kind != TALOS_RT_FUNCTIONAL_VALUE_STRING)
        return TALOS_RT_INVALID_DESIGN;
      continue;
    }
    if (plan.option == FunctionalConfigurationOptionKind::Comment) {
      if (!expression || !encoded ||
          expression->resultKind != FunctionalExpressionResultKind::String ||
          encoded->kind != TALOS_RT_FUNCTIONAL_VALUE_STRING)
        return TALOS_RT_INVALID_DESIGN;
      std::string comment;
      talos_rt_status status =
          copyManagedCoverageString(encoded->payload, comment);
      if (status != TALOS_RT_OK)
        return status;
      if (!talos::coverage::isValidUtf8(comment))
        return TALOS_RT_INVALID_DESIGN;
      configurationOptionRows.push_back(
          {typeID,
           {},
           group ? typeID : resolvedOwner->second,
           plan.ownerKind,
           plan.scope,
           plan.option,
           FunctionalConfigurationValueKind::String,
           0,
           0,
           std::move(comment)});
      continue;
    }
    if (plan.option == FunctionalConfigurationOptionKind::RealInterval) {
      if (!expression || !encoded || !isRealResultKind(expression->resultKind))
        return TALOS_RT_INVALID_DESIGN;
      auto real = functionalRealValue(*encoded);
      if (!real)
        return TALOS_RT_INVALID_DESIGN;
      double interval = *real;
      uint64_t intervalBits = 0;
      std::memcpy(&intervalBits, &interval, sizeof(intervalBits));
      if (!std::isfinite(interval) || interval <= 0.0)
        return TALOS_RT_INVALID_DESIGN;
      const uint64_t resolvedOwnerID = group ? typeID : resolvedOwner->second;
      configurationOptionRows.push_back(
          {typeID,
           {},
           resolvedOwnerID,
           plan.ownerKind,
           plan.scope,
           plan.option,
           FunctionalConfigurationValueKind::RealBits,
           0,
           intervalBits,
           {}});
      if (group)
        groupRealInterval = interval;
      else
        itemRealInterval.emplace(resolvedOwnerID, interval);
      continue;
    }
    const bool booleanOption =
        plan.option == FunctionalConfigurationOptionKind::DetectOverlap ||
        plan.option == FunctionalConfigurationOptionKind::PerInstance ||
        plan.option == FunctionalConfigurationOptionKind::GetInstCoverage ||
        plan.option == FunctionalConfigurationOptionKind::MergeInstances ||
        plan.option == FunctionalConfigurationOptionKind::DistributeFirst ||
        plan.option == FunctionalConfigurationOptionKind::Strobe ||
        plan.option == FunctionalConfigurationOptionKind::CrossRetainAutoBins;
    const FunctionalExpressionResultKind expectedResult =
        booleanOption ? FunctionalExpressionResultKind::Boolean
                      : FunctionalExpressionResultKind::Integral;
    if (!expression || !encoded || expression->resultKind != expectedResult)
      return TALOS_RT_INVALID_DESIGN;
    uint64_t value = 0;
    FunctionalConfigurationValueKind valueKind =
        FunctionalConfigurationValueKind::Unsigned;
    if (booleanOption) {
      value = functionalBooleanTrue(*encoded) ? 1 : 0;
      valueKind = FunctionalConfigurationValueKind::Boolean;
    } else {
      FunctionalInteger integer;
      bool unknown = false;
      if (!decodeFunctionalInteger(*encoded, expression->signedness, integer,
                                   unknown) ||
          unknown || integer.negative || integer.magnitude.size() > 1)
        return TALOS_RT_INVALID_DESIGN;
      value = integer.magnitude.empty() ? 0 : integer.magnitude.front();
    }
    switch (plan.option) {
    case FunctionalConfigurationOptionKind::Goal:
      if (value > 100)
        return TALOS_RT_INVALID_DESIGN;
      break;
    case FunctionalConfigurationOptionKind::Weight:
      if (value > UINT32_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
      break;
    case FunctionalConfigurationOptionKind::AutoBinMax:
      break;
    case FunctionalConfigurationOptionKind::CrossNumPrintMissing:
      break;
    case FunctionalConfigurationOptionKind::DetectOverlap:
      break;
    case FunctionalConfigurationOptionKind::AtLeast:
      break;
    case FunctionalConfigurationOptionKind::PerInstance:
    case FunctionalConfigurationOptionKind::GetInstCoverage:
    case FunctionalConfigurationOptionKind::MergeInstances:
    case FunctionalConfigurationOptionKind::DistributeFirst:
    case FunctionalConfigurationOptionKind::Strobe:
    case FunctionalConfigurationOptionKind::CrossRetainAutoBins:
      break;
    default:
      return TALOS_RT_INVALID_DESIGN;
    }
    configurationOptionRows.push_back({typeID,
                                       {},
                                       group ? typeID : resolvedOwner->second,
                                       plan.ownerKind,
                                       plan.scope,
                                       plan.option,
                                       valueKind,
                                       0,
                                       value,
                                       {}});
    if (group &&
        plan.option == FunctionalConfigurationOptionKind::DistributeFirst) {
      if (plan.scope != FunctionalOptionScopeKind::Type)
        return TALOS_RT_INVALID_DESIGN;
      groupDistributeFirst = value != 0;
      distributeFirstRow = configurationOptionRows.size() - 1;
    }
    if (group && plan.scope == FunctionalOptionScopeKind::Instance) {
      switch (plan.option) {
      case FunctionalConfigurationOptionKind::Goal:
      case FunctionalConfigurationOptionKind::Weight:
        break;
      case FunctionalConfigurationOptionKind::AtLeast:
        groupAtLeast = value;
        break;
      case FunctionalConfigurationOptionKind::AutoBinMax:
        groupAutoBinMax = value;
        break;
      case FunctionalConfigurationOptionKind::CrossNumPrintMissing:
        break;
      case FunctionalConfigurationOptionKind::DetectOverlap:
        break;
      case FunctionalConfigurationOptionKind::PerInstance:
      case FunctionalConfigurationOptionKind::GetInstCoverage:
        break;
      case FunctionalConfigurationOptionKind::CrossRetainAutoBins:
        groupCrossRetainAutoBins = value != 0;
        break;
      default:
        return TALOS_RT_INVALID_DESIGN;
      }
      continue;
    }
    if (group)
      continue;
    // Type-scoped item options are retained as configuration rows and applied
    // only by cumulative merge calculations. They must not overwrite the
    // resolved instance-item profile used by get_inst_coverage().
    if (plan.scope == FunctionalOptionScopeKind::Type)
      continue;
    auto position = resolvedItemPositions.find(resolvedOwner->second);
    if (position == resolvedItemPositions.end())
      return TALOS_RT_INVALID_DESIGN;
    auto *item = &resolvedItemRows[position->second];
    switch (plan.option) {
    case FunctionalConfigurationOptionKind::Goal:
      item->goal = static_cast<uint32_t>(value);
      break;
    case FunctionalConfigurationOptionKind::Weight:
      item->weight = static_cast<uint32_t>(value);
      break;
    case FunctionalConfigurationOptionKind::AtLeast:
      itemAtLeast.emplace(item->id, value);
      break;
    case FunctionalConfigurationOptionKind::AutoBinMax:
      itemAutoBinMax.emplace(item->id, value);
      break;
    case FunctionalConfigurationOptionKind::CrossNumPrintMissing:
      if (item->kind != FunctionalItemKind::Cross)
        return TALOS_RT_INVALID_DESIGN;
      break;
    case FunctionalConfigurationOptionKind::DetectOverlap:
      if (item->kind != FunctionalItemKind::Coverpoint)
        return TALOS_RT_INVALID_DESIGN;
      break;
    case FunctionalConfigurationOptionKind::CrossRetainAutoBins:
      if (item->kind != FunctionalItemKind::Cross)
        return TALOS_RT_INVALID_DESIGN;
      itemCrossRetainAutoBins.emplace(item->id, value != 0);
      break;
    default:
      return TALOS_RT_INVALID_DESIGN;
    }
  }
  // 19.5.1.1 captures the current distribution policy at construction. A
  // procedural update must override the elaborated definition, change the
  // configuration identity, and leave every previously resolved bin intact.
  auto overrides = context->coverage->typeOptions.find(typeID);
  if (overrides != context->coverage->typeOptions.end() &&
      overrides->second.distributeFirst)
    groupDistributeFirst = *overrides->second.distributeFirst;
  if (distributeFirstRow)
    configurationOptionRows[*distributeFirstRow].value = groupDistributeFirst;
  else
    configurationOptionRows.push_back(
        {typeID,
         {},
         typeID,
         FunctionalConfigurationOptionOwnerKind::Group,
         FunctionalOptionScopeKind::Type,
         FunctionalConfigurationOptionKind::DistributeFirst,
         FunctionalConfigurationValueKind::Boolean,
         0,
         groupDistributeFirst,
         {}});
  return TALOS_RT_OK;
}

talos_rt_status FunctionalTypeResolver::packBinGroups() {
  using namespace talos::coverage;
  // Every point bin belongs to exactly one group. Pack the append-only spans
  // once, preserving item and declaration order, including empty groups.
  // Late default arrays therefore never shift subsequent rows or ordinals.
  std::vector<std::vector<size_t>> groupsByItem(resolvedItemRows.size());
  for (size_t index = 0; index != resolvedGroupRows.size(); ++index) {
    auto item = resolvedItemPositions.find(resolvedGroupRows[index].item);
    if (item == resolvedItemPositions.end())
      return TALOS_RT_INVALID_DESIGN;
    groupsByItem[item->second].push_back(index);
  }
  std::vector<ResolvedFunctionalBin> packedBins;
  std::vector<ResolvedFunctionalBinGroup> packedGroups;
  packedBins.reserve(resolvedBinRows.size());
  packedGroups.reserve(resolvedGroupRows.size());
  for (size_t itemIndex = 0; itemIndex != resolvedItemRows.size();
       ++itemIndex) {
    uint32_t ordinal = 0;
    for (size_t groupIndex : groupsByItem[itemIndex]) {
      auto group = resolvedGroupRows[groupIndex];
      if (uint64_t{group.firstBin} + group.binCount > resolvedBinRows.size())
        return TALOS_RT_INVALID_DESIGN;
      if (packedBins.size() > UINT32_MAX ||
          group.binCount > UINT32_MAX - packedBins.size())
        return TALOS_RT_OUT_OF_RESOURCES;
      const uint32_t source = group.firstBin;
      group.firstBin = static_cast<uint32_t>(packedBins.size());
      for (uint32_t offset = 0; offset != group.binCount; ++offset) {
        auto &bin = resolvedBinRows[source + offset];
        if (bin.item != group.item)
          return TALOS_RT_INVALID_DESIGN;
        bin.ordinal = ordinal++;
        packedBins.push_back(std::move(bin));
      }
      packedGroups.push_back(group);
    }
  }
  if (packedBins.size() != resolvedBinRows.size())
    return TALOS_RT_INVALID_DESIGN;
  resolvedBinRows = std::move(packedBins);
  resolvedGroupRows = std::move(packedGroups);
  if (resolvedBinRows.size() > binRecordLimit ||
      resolvedCrossBinRows.size() > binRecordLimit - resolvedBinRows.size())
    return TALOS_RT_OUT_OF_RESOURCES;
  resolvedBinRows.insert(resolvedBinRows.end(), resolvedCrossBinRows.begin(),
                         resolvedCrossBinRows.end());
  return TALOS_RT_OK;
}

talos_rt_status FunctionalTypeResolver::packValueSets() {
  using namespace talos::coverage;
  IndexMap<uint64_t, const ResolvedFunctionalItem *> pendingItems;
  for (const auto &row : resolvedItemRows)
    pendingItems.emplace(row.id, &row);
  IndexMap<uint64_t, const ResolvedFunctionalBin *> pendingBins;
  for (const auto &row : resolvedBinRows)
    pendingBins.emplace(row.id, &row);
  sortByKey(
      pendingSets.begin(), pendingSets.end(), [&](const PendingSet &pending) {
        auto item = pendingItems.find(pending.set.item);
        auto bin = pendingBins.find(pending.set.ownerBin);
        return std::make_tuple(
            pending.set.templateValueSet,
            static_cast<uint32_t>(pending.set.role),
            item == pendingItems.end() ? uint64_t{0}
                                       : item->second->templateItem,
            bin == pendingBins.end() ? uint64_t{0} : bin->second->templateBin,
            bin == pendingBins.end() ? uint32_t{0}
                                     : bin->second->expansionOrdinal,
            pending.set.ownerSelector, pending.set.ownerOrdinal,
            pending.set.ownerSubordinal);
      });
  const uint64_t valueRecordLimit =
      std::min<uint64_t>(UINT32_MAX, ParseLimits{}.maxRecords);
  if (pendingSets.size() > valueRecordLimit)
    return TALOS_RT_OUT_OF_RESOURCES;
  for (PendingSet &pending : pendingSets) {
    if (pending.atoms.size() > valueRecordLimit - resolvedAtomRows.size() ||
        pending.limbs.size() > valueRecordLimit - resolvedLimbRows.size())
      return TALOS_RT_OUT_OF_RESOURCES;
    pending.set.firstAtom = resolvedAtomRows.size();
    for (auto atom : pending.atoms) {
      atom.firstLimb += resolvedLimbRows.size();
      resolvedAtomRows.push_back(atom);
    }
    resolvedLimbRows.insert(resolvedLimbRows.end(), pending.limbs.begin(),
                            pending.limbs.end());
    resolvedSetRows.push_back(pending.set);
  }
  return TALOS_RT_OK;
}

talos_rt_status FunctionalTypeResolver::fingerprintRows() {
  using namespace talos::coverage;
  // Derive configuration identity over a temporary zero-key bundle.  The
  // digest deliberately excludes resolved IDs but includes resolved semantics.
  if (prepared)
    fingerprintOwned = std::make_unique<Database>(schema);
  else
    fingerprintLocal = schema;
  fingerprintInput = prepared ? fingerprintOwned.get() : &fingerprintLocal;
  binBase = fingerprintInput->resolvedFunctionalBins.size();
  atomBase = fingerprintInput->resolvedFunctionalValueAtoms.size();
  limbBase = fingerprintInput->resolvedFunctionalValueLimbs.size();
  transitionStepBase = fingerprintInput->resolvedTransitionSteps.size();
  transitionAlternativeBase =
      fingerprintInput->resolvedTransitionAlternatives.size();
  tupleBase = fingerprintInput->resolvedFunctionalTupleSetTuples.size();
  tupleComponentBase =
      fingerprintInput->resolvedFunctionalTupleSetComponents.size();
  for (auto &group : resolvedGroupRows)
    group.firstBin += binBase;
  for (auto &set : resolvedSetRows)
    set.firstAtom += atomBase;
  for (auto &atom : resolvedAtomRows)
    atom.firstLimb += limbBase;
  for (auto &alternative : resolvedTransitionAlternativeRows)
    alternative.firstStep += transitionStepBase;
  for (auto &group : resolvedTransitionExpansionGroupRows)
    group.firstAlternative += transitionAlternativeBase;
  for (auto &set : resolvedTupleSetRows)
    set.firstTuple += tupleBase;
  for (auto &tuple : resolvedTupleRows)
    tuple.firstComponent += tupleComponentBase;
  fingerprintInput->resolvedFunctionalItems.insert(
      fingerprintInput->resolvedFunctionalItems.end(), resolvedItemRows.begin(),
      resolvedItemRows.end());
  fingerprintInput->resolvedFunctionalBins.insert(
      fingerprintInput->resolvedFunctionalBins.end(), resolvedBinRows.begin(),
      resolvedBinRows.end());
  fingerprintInput->resolvedFunctionalValueSets.insert(
      fingerprintInput->resolvedFunctionalValueSets.end(),
      resolvedSetRows.begin(), resolvedSetRows.end());
  fingerprintInput->resolvedFunctionalValueAtoms.insert(
      fingerprintInput->resolvedFunctionalValueAtoms.end(),
      resolvedAtomRows.begin(), resolvedAtomRows.end());
  fingerprintInput->resolvedFunctionalValueLimbs.insert(
      fingerprintInput->resolvedFunctionalValueLimbs.end(),
      resolvedLimbRows.begin(), resolvedLimbRows.end());
  fingerprintInput->resolvedFunctionalBinPlans.insert(
      fingerprintInput->resolvedFunctionalBinPlans.end(),
      resolvedPlanRows.begin(), resolvedPlanRows.end());
  fingerprintInput->resolvedFunctionalBinGroups.insert(
      fingerprintInput->resolvedFunctionalBinGroups.end(),
      resolvedGroupRows.begin(), resolvedGroupRows.end());
  fingerprintInput->resolvedTransitionSteps.insert(
      fingerprintInput->resolvedTransitionSteps.end(),
      resolvedTransitionStepRows.begin(), resolvedTransitionStepRows.end());
  fingerprintInput->resolvedTransitionAlternatives.insert(
      fingerprintInput->resolvedTransitionAlternatives.end(),
      resolvedTransitionAlternativeRows.begin(),
      resolvedTransitionAlternativeRows.end());
  fingerprintInput->resolvedTransitionExpansionGroups.insert(
      fingerprintInput->resolvedTransitionExpansionGroups.end(),
      resolvedTransitionExpansionGroupRows.begin(),
      resolvedTransitionExpansionGroupRows.end());
  fingerprintInput->functionalConfigurationOptions.insert(
      fingerprintInput->functionalConfigurationOptions.end(),
      configurationOptionRows.begin(), configurationOptionRows.end());
  fingerprintInput->resolvedCrossSelectorBindings.insert(
      fingerprintInput->resolvedCrossSelectorBindings.end(),
      resolvedSelectorBindingRows.begin(), resolvedSelectorBindingRows.end());
  fingerprintInput->resolvedFunctionalTupleSets.insert(
      fingerprintInput->resolvedFunctionalTupleSets.end(),
      resolvedTupleSetRows.begin(), resolvedTupleSetRows.end());
  fingerprintInput->resolvedFunctionalTupleSetTuples.insert(
      fingerprintInput->resolvedFunctionalTupleSetTuples.end(),
      resolvedTupleRows.begin(), resolvedTupleRows.end());
  fingerprintInput->resolvedFunctionalTupleSetComponents.insert(
      fingerprintInput->resolvedFunctionalTupleSetComponents.end(),
      resolvedTupleComponentRows.begin(), resolvedTupleComponentRows.end());
  queryStorage = std::make_unique<FunctionalCoverageSetQueryIndex>(
      *fingerprintInput, typeID, Digest{});
  setQueries = queryStorage.get();
  talos_rt_status stateExclusionStatus = markStaticallyEmptyStateBins(
      *fingerprintInput, typeID, Digest{}, *setQueries);
  if (stateExclusionStatus != TALOS_RT_OK)
    return stateExclusionStatus;
  std::unordered_set<uint64_t> emptyTransitionBins;
  talos_rt_status transitionExclusionStatus = deriveTransitionExclusions(
      *fingerprintInput, typeID, Digest{}, suppressedTransitionAlternatives,
      emptyTransitionBins, *setQueries);
  if (transitionExclusionStatus != TALOS_RT_OK)
    return transitionExclusionStatus;
  for (auto &bin : fingerprintInput->resolvedFunctionalBins)
    if (bin.type == typeID && bin.configuration == Digest{} &&
        emptyTransitionBins.count(bin.id))
      bin.flags |= FunctionalBinEmpty;
  for (size_t index = 0; index != resolvedBinRows.size(); ++index) {
    auto &row = resolvedBinRows[index];
    const auto &resolved =
        fingerprintInput->resolvedFunctionalBins[binBase + index];
    if (resolved.type != typeID || resolved.configuration != Digest{} ||
        resolved.id != row.id)
      return TALOS_RT_INVALID_DESIGN;
    row.flags = resolved.flags;
  }
  return TALOS_RT_OK;
}

talos_rt_status FunctionalTypeResolver::recordPreparedConstruction() {
  using namespace talos::coverage;
  prepared->schema = std::move(fingerprintOwned);
  prepared->queries = std::move(queryStorage);
  prepared->suppressedTransitions = std::move(suppressedTransitionAlternatives);
  constexpr uint32_t omitted =
      FunctionalBinDefault | FunctionalBinDefaultSequence |
      FunctionalBinIgnore | FunctionalBinIllegal | FunctionalBinEmpty;
  for (const auto &bin : prepared->schema->resolvedFunctionalBins)
    if (bin.type == typeID && bin.configuration == Digest{} &&
        (bin.kind == FunctionalBinKind::State ||
         bin.kind == FunctionalBinKind::Transition) &&
        !(bin.flags & omitted))
      prepared->binsByItem[bin.item].push_back(bin.id);
  for (auto &[item, bins] : prepared->binsByItem) {
    (void)item;
    sortByKey(bins.begin(), bins.end(), [](uint64_t id) { return id; });
  }
  for (const auto &binding : prepared->schema->resolvedCrossSelectorBindings) {
    auto count = setQueries->matchCount(binding);
    if (detail::DecisionCountProjectionIndex::compareMagnitudes(
            count, prepared->maximumMatchCount) > 0)
      prepared->maximumMatchCount = std::move(count);
  }
  for (const auto &node : prepared->schema->crossSelectorNodes) {
    if (!node.withExpression || (node.flags & CrossSelectorScalarWith))
      continue;
    uint64_t count = node.matchesCount;
    if (node.matchesPolicy == CrossMatchesPolicy::Count) {
      constexpr uint64_t cap = uint64_t{MaxFunctionalCrossWithCandidates} + 1;
      if (node.matchesExpression) {
        const auto *descriptor = expressionSchema(node.matchesExpression);
        const auto *value = expressionValue(node.matchesExpression);
        FunctionalInteger integer;
        bool unknown = false;
        if (!descriptor || !value ||
            !decodeFunctionalInteger(*value, descriptor->signedness, integer,
                                     unknown) ||
            unknown || integer.negative)
          return TALOS_RT_INVALID_DESIGN;
        count = integer.magnitude.empty() ? 0
                : integer.magnitude.size() > 1
                    ? cap
                    : std::min(integer.magnitude.front(), cap);
      } else
        count = std::min(count, cap);
      if (!count)
        return TALOS_RT_INVALID_DESIGN;
    } else if (node.matchesPolicy != CrossMatchesPolicy::All)
      return TALOS_RT_INVALID_DESIGN;
    prepared->withMatches.emplace(node.id, count);
    FunctionalMagnitude magnitude =
        count ? FunctionalMagnitude{count} : FunctionalMagnitude{};
    if (detail::DecisionCountProjectionIndex::compareMagnitudes(
            magnitude, prepared->maximumMatchCount) > 0)
      prepared->maximumMatchCount = std::move(magnitude);
  }
  return TALOS_RT_OK;
}

talos_rt_status FunctionalTypeResolver::publish() {
  using namespace talos::coverage;
  Digest configuration = computeFunctionalConfigurationFingerprint(
      *fingerprintInput, typeID, Digest{});
  resolvedConfiguration = configuration;
  if (std::any_of(
          schema.functionalConfigurations.begin(),
          schema.functionalConfigurations.end(), [&](const auto &entry) {
            return entry.type == typeID && entry.configuration == configuration;
          }))
    return TALOS_RT_OK;

  for (auto &row : resolvedItemRows)
    row.configuration = configuration;
  for (auto &row : resolvedBinRows)
    row.configuration = configuration;
  for (auto &row : resolvedSetRows) {
    row.configuration = configuration;
    row.firstAtom -= atomBase;
  }
  for (auto &row : resolvedAtomRows)
    row.firstLimb -= limbBase;
  for (auto &row : resolvedTransitionAlternativeRows) {
    row.configuration = configuration;
    row.firstStep -= transitionStepBase;
  }
  for (auto &row : resolvedTransitionStepRows)
    row.configuration = configuration;
  for (auto &row : resolvedTransitionExpansionGroupRows) {
    row.configuration = configuration;
    row.firstAlternative -= transitionAlternativeBase;
  }
  for (auto &row : resolvedPlanRows)
    row.configuration = configuration;
  for (auto &row : resolvedGroupRows) {
    row.configuration = configuration;
    row.firstBin -= binBase;
  }
  for (auto &row : configurationOptionRows)
    row.configuration = configuration;
  for (auto &row : resolvedSelectorBindingRows)
    row.configuration = configuration;
  for (auto &row : resolvedTupleSetRows) {
    row.configuration = configuration;
    row.firstTuple -= tupleBase;
  }
  for (auto &row : resolvedTupleRows)
    row.firstComponent -= tupleComponentBase;
  for (auto &row : resolvedCrossPlanRows) {
    row.configuration = configuration;
    row.firstAutomaticBinCountLimb -= crossCountBase;
  }
  for (auto &row : resolvedCrossNodeRows) {
    row.configuration = configuration;
    row.firstEdge -= crossEdgeBase;
  }

  assert(schema.functionalConfigurations.empty() &&
         "resolution requires a static type projection");
  sortByKey(resolvedItemRows.begin(), resolvedItemRows.end(),
            [](const auto &row) { return row.id; });
  sortByKey(resolvedPlanRows.begin(), resolvedPlanRows.end(),
            [](const auto &row) { return row.bin; });
  sortByKey(configurationOptionRows.begin(), configurationOptionRows.end(),
            [](const auto &row) {
              return std::tie(row.ownerKind, row.owner, row.scope, row.option);
            });
  destination.functionalConfigurations.push_back({typeID, configuration, 0});
  destination.resolvedFunctionalItems = std::move(resolvedItemRows);
  destination.resolvedFunctionalBins = std::move(resolvedBinRows);
  destination.resolvedFunctionalValueSets = std::move(resolvedSetRows);
  destination.resolvedFunctionalValueAtoms = std::move(resolvedAtomRows);
  destination.resolvedFunctionalValueLimbs = std::move(resolvedLimbRows);
  destination.resolvedFunctionalBinPlans = std::move(resolvedPlanRows);
  destination.resolvedFunctionalBinGroups = std::move(resolvedGroupRows);
  destination.resolvedTransitionAlternatives =
      std::move(resolvedTransitionAlternativeRows);
  destination.resolvedTransitionSteps = std::move(resolvedTransitionStepRows);
  destination.resolvedTransitionExpansionGroups =
      std::move(resolvedTransitionExpansionGroupRows);
  destination.functionalConfigurationOptions =
      std::move(configurationOptionRows);
  destination.resolvedCrossPlans = std::move(resolvedCrossPlanRows);
  destination.resolvedCrossAutomaticBinCountLimbs =
      std::move(resolvedCrossCountLimbs);
  destination.resolvedCrossAutomaticNodes = std::move(resolvedCrossNodeRows);
  destination.resolvedCrossAutomaticEdges = std::move(resolvedCrossEdgeRows);
  destination.resolvedCrossSelectorBindings =
      std::move(resolvedSelectorBindingRows);
  destination.resolvedFunctionalTupleSets = std::move(resolvedTupleSetRows);
  destination.resolvedFunctionalTupleSetTuples = std::move(resolvedTupleRows);
  destination.resolvedFunctionalTupleSetComponents =
      std::move(resolvedTupleComponentRows);

  return TALOS_RT_OK;
}

talos_rt_status coverage::resolveStaticFunctionalType(
    talos_rt_context *context, talos::coverage::Database &destination,
    uint64_t typeID, const talos_rt_functional_value_v1 *expressions,
    uint64_t expressionCount, talos::coverage::Digest &resolvedConfiguration,
    const FunctionalCoverageConstructionSchemas &templates,
    PreparedFunctionalConstruction *prepared,
    const talos::coverage::Database *sourceSchema) {
  return FunctionalTypeResolver(context, destination, typeID, expressions,
                                expressionCount, resolvedConfiguration,
                                templates, prepared, sourceSchema)
      .run();
}
