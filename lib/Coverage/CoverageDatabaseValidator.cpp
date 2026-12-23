//===- CoverageDatabaseValidator.cpp - .obcov database validation ---------===//

#include "talos/Coverage/CoverageDatabase.h"

#include "CoverageDatabaseShared.h"
#include "CoverageIndex.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace talos::coverage {
namespace {

using detail::computeConfigurationBundleDigest;
using detail::ConfigurationIndex;
using detail::ConfigurationKey;
using detail::groupRecords;
using detail::IndexMap;
using detail::indexRecords;
using detail::IndexSet;
using detail::isNil;
using detail::KnownHeaderFlags;
using detail::lookupRecord;
using detail::lookupRows;
using detail::NoRecord;
using detail::RecordRange;
using detail::setDiagnostic;
using detail::sortByKey;
using detail::validUtf8;

using WideUnsigned = std::vector<uint64_t>;

void normalizeWide(WideUnsigned &value) {
  while (!value.empty() && !value.back())
    value.pop_back();
}

void addWide(WideUnsigned &destination, const WideUnsigned &source) {
  if (destination.size() < source.size())
    destination.resize(source.size());
  uint64_t carry = 0;
  size_t index = 0;
  for (; index != source.size(); ++index) {
    uint64_t old = destination[index];
    uint64_t sum = old + source[index];
    uint64_t firstCarry = sum < old;
    uint64_t withCarry = sum + carry;
    uint64_t secondCarry = withCarry < sum;
    destination[index] = withCarry;
    carry = firstCarry | secondCarry;
  }
  while (carry && index != destination.size()) {
    uint64_t old = destination[index];
    destination[index] = old + 1;
    carry = destination[index] == 0;
    ++index;
  }
  if (carry)
    destination.push_back(1);
  normalizeWide(destination);
}

bool equalWideRange(const WideUnsigned &value,
                    const std::vector<uint64_t> &limbs, uint32_t first,
                    uint32_t count) {
  if (value.size() != count)
    return false;
  return std::equal(value.begin(), value.end(), limbs.begin() + first);
}

bool knownMetric(uint32_t value) { return value >= 1 && value <= 7; }

bool knownFunctionalSourceRole(uint32_t value) {
  return value >= static_cast<uint32_t>(FunctionalSourceRole::Expanded) &&
         value <= static_cast<uint32_t>(FunctionalSourceRole::MacroInvocation);
}

bool knownTransitionRepetition(uint32_t value) {
  return value >= static_cast<uint32_t>(TransitionRepetitionKind::Once) &&
         value <=
             static_cast<uint32_t>(TransitionRepetitionKind::Nonconsecutive);
}

bool knownValueSetKind(uint32_t value) {
  return value >= static_cast<uint32_t>(FunctionalValueSetKind::Integral) &&
         value <= static_cast<uint32_t>(FunctionalValueSetKind::Real);
}

bool knownValueAtomKind(uint32_t value) {
  return value >=
             static_cast<uint32_t>(FunctionalValueAtomKind::IntegralValue) &&
         value <= static_cast<uint32_t>(FunctionalValueAtomKind::RealInterval);
}

bool knownCrossRetainPolicy(uint32_t value) {
  return value >= static_cast<uint32_t>(CrossRetainAutoPolicy::Discard) &&
         value <= static_cast<uint32_t>(CrossRetainAutoPolicy::Deferred);
}

bool knownCrossSelectorKind(uint32_t value) {
  return value >= static_cast<uint32_t>(CrossSelectorKind::Binsof) &&
         value <= static_cast<uint32_t>(CrossSelectorKind::With);
}

template <typename Enum> bool enumBetween(Enum value, Enum first, Enum last) {
  return static_cast<uint32_t>(value) >= static_cast<uint32_t>(first) &&
         static_cast<uint32_t>(value) <= static_cast<uint32_t>(last);
}

template <typename T, typename GetID>
bool uniqueNonzero(const std::vector<T> &records, GetID getID) {
  IndexSet<uint64_t> ids;
  for (const auto &record : records)
    if (!getID(record) || !ids.insert(getID(record)).second)
      return false;
  return true;
}

// Validates one database: run() calls the checks in order and returns the
// first failure's status. The members are validate()'s parameters and the
// indexes and tables the checks share.
class DatabaseValidator {
public:
  DatabaseValidator(const Database &db, Diagnostic *diagnostic)
      : db(db), diagnostic(diagnostic) {}
  Status run();

private:
  // The phases of run(), in the order it calls them.

  // Each template item's bin kinds: whether it has explicit state or transition
  // bins (not ignore or illegal) and whether it has automatic bins.
  void collectTemplateBinKinds();
  // The header flags and producer; the ids of the source files, scopes, code
  // coverage entities and functional types, items and bins: nonzero, unique and
  // sorted; and the source file paths.
  Status checkHeaderAndSourceFiles();
  // The scopes' names, their parents and the absence of parent cycles.
  Status checkScopes();
  // The line and assertion points, the FSM states, and the toggle objects and
  // their dimension trees.
  Status checkCodeCoverage();
  // The functional types and their bases, the items and their ordinals, and the
  // bins and their ordinals.
  Status checkFunctionalTypes();
  // The value sets, their atoms and limbs, and their coverage of the atom and
  // limb tables; records the wildcard value sets.
  Status checkValueSets();
  // The container, aggregate, class and virtual interface types and the virtual
  // interface scopes.
  Status checkTypeDescriptors();
  // The formals and their defaults, the expressions, their owners and result
  // ordinals, and the expressions of the value sets and atoms.
  Status checkFormalsAndExpressions();
  // The bin plans and the option plans.
  Status checkBinAndOptionPlans();
  // The transition programs, their alternatives and steps, and their coverage
  // of the alternative and step tables.
  Status checkTransitionPrograms();
  // The cross plans, their targets and tuple layouts, and their coverage of the
  // cross tables; records each cross's targets.
  Status checkCrossPlans();
  // The cross selector nodes and operands, the predicate nodes, operands and
  // expressions, and the cross bins.
  Status checkCrossSelectors();
  // The tuple sets, tuples and components, and the source ranges.
  Status checkTupleSetsAndSourceRanges();
  // The exclusions, the runs and their tags, the resolved instances and the
  // configurations.
  Status checkExclusionsRunsAndInstances();
  // The resolved instance options.
  Status checkResolvedInstanceOptions();
  // The resolved items and bins.
  Status checkResolvedItemsAndBins();
  // The configuration options: owners, completeness, type consistency, item and
  // bin values, and the effective item and bin options.
  Status checkConfigurationOptions();
  // The resolved value sets, atoms and limbs, the cross predicate and matches
  // values, and the id namespaces of the resolved items, bins and value sets.
  Status checkResolvedValueSets();
  // The resolved bin plans.
  Status checkResolvedBinPlans();
  // The resolved bin groups, the resolved mirrors of the template cross bins
  // and the resolved state bins.
  Status checkResolvedBinGroups();
  // The resolved transition expansion groups, alternatives and steps, and the
  // resolved transition bins.
  Status checkResolvedTransitions();
  // The resolved cross plans and their automatic nodes and edges.
  Status checkResolvedCrossPlans();
  // The resolved tuple sets, tuples and components, the cross selector
  // bindings, the consumers of each resolved value set, and the configuration
  // digests.
  Status checkResolvedTupleSetsAndBindings();
  // The sparse cross tuples.
  Status checkSparseCrossTuples();
  // The counters and the illegal bins.
  Status checkCountersAndIllegalBins();
  // The schema fingerprint, if the database has one.
  Status checkSchemaFingerprint();

  const Database &db;
  Diagnostic *diagnostic;

  // The configuration views, the reference indexes, and each template item's
  // bin kinds: whether it has explicit state or transition bins (not ignore or
  // illegal) and whether it has automatic bins.
  const ConfigurationIndex configurationIndex{db};
  // Reference indexes are built once for this immutable validation.
  const IndexMap<uint64_t, const SourceFile *> sourceFilesByID =
      indexRecords(db.sourceFiles);
  const IndexMap<uint64_t, const Scope *> scopesByID = indexRecords(db.scopes);
  const IndexMap<uint64_t, const LinePoint *> linePointsByID =
      indexRecords(db.linePoints);
  const IndexMap<uint64_t, const AssertionPoint *> assertionPointsByID =
      indexRecords(db.assertionPoints);
  const IndexMap<uint64_t, const FSMState *> fsmStatesByID =
      indexRecords(db.fsmStates);
  const IndexMap<uint64_t, const ToggleObject *> toggleObjectsByID =
      indexRecords(db.toggleObjects);
  const IndexMap<uint64_t, const FunctionalType *> functionalTypesByID =
      indexRecords(db.functionalTypes);
  const IndexMap<uint64_t, const FunctionalItem *> functionalItemsByID =
      indexRecords(db.functionalItems);
  const IndexMap<uint64_t, const FunctionalBin *> functionalBinsByID =
      indexRecords(db.functionalBins);
  const IndexMap<uint64_t, const FunctionalValueSet *> functionalValueSetsByID =
      indexRecords(db.functionalValueSets);
  const IndexMap<uint64_t, const FunctionalExpression *>
      functionalExpressionsByID = indexRecords(db.functionalExpressions);
  const IndexMap<uint64_t, const CrossSelectorNode *> selectorsByID =
      indexRecords(db.crossSelectorNodes);
  const IndexMap<uint64_t, const TransitionProgram *> transitionProgramsByBin =
      indexRecords(db.transitionPrograms,
                   [](const auto &row) { return row.bin; });
  const IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
                 const ResolvedFunctionalItem *>
      resolvedItemsByTemplate =
          indexRecords(db.resolvedFunctionalItems, [](const auto &row) {
            return std::tie(row.type, row.configuration, row.templateItem);
          });
  const IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
                 const ResolvedCrossPlan *>
      crossPlansByKey =
          indexRecords(db.resolvedCrossPlans, [](const auto &row) {
            return std::tie(row.type, row.configuration, row.cross);
          });
  const IndexMap<std::tuple<FunctionalExpressionOwnerKind, uint64_t,
                            FunctionalExpressionRole>,
                 RecordRange<FunctionalExpression>>
      expressionsByOwner =
          groupRecords(db.functionalExpressions, [](const auto &row) {
            return std::tie(row.ownerKind, row.owner, row.role);
          });
  const IndexMap<uint64_t, RecordRange<FunctionalBin>> binsByType =
      groupRecords(db.functionalBins, [&](const auto &row) {
        const auto *item = lookupRecord(functionalItemsByID, row.item);
        return item ? item->type : uint64_t{0};
      });
  IndexMap<uint64_t, std::pair<bool, bool>> templateBinKinds;
  const IndexMap<uint64_t, RecordRange<TransitionProgram>> programsByType =
      groupRecords(db.transitionPrograms, [&](const auto &row) {
        const auto *item = lookupRecord(functionalItemsByID, row.item);
        return item ? item->type : uint64_t{0};
      });
  const IndexMap<uint64_t, RecordRange<FunctionalOptionPlan>>
      optionPlansByType =
          groupRecords(db.functionalOptionPlans, [&](const auto &row) {
            const auto *item =
                row.ownerKind == FunctionalConfigurationOptionOwnerKind::Item
                    ? lookupRecord(functionalItemsByID, row.owner)
                    : nullptr;
            return item ? item->type : row.owner;
          });
  const IndexMap<uint64_t, RecordRange<CrossSelectorNode>> nodesByCross =
      groupRecords(db.crossSelectorNodes,
                   [](const auto &row) { return row.cross; });
  const IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
                 RecordRange<ResolvedFunctionalBin>>
      resolvedBinsByItem =
          groupRecords(db.resolvedFunctionalBins, [](const auto &row) {
            return std::tie(row.type, row.configuration, row.item);
          });
  const IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
                 RecordRange<ResolvedFunctionalBin>>
      resolvedBinsByTemplate =
          groupRecords(db.resolvedFunctionalBins, [](const auto &row) {
            return std::tie(row.type, row.configuration, row.templateBin);
          });
  const IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
                 RecordRange<ResolvedTransitionAlternative>>
      alternativesByResolvedBin =
          groupRecords(db.resolvedTransitionAlternatives, [](const auto &row) {
            return std::tie(row.type, row.configuration, row.bin);
          });
  const IndexMap<
      std::tuple<uint64_t, Digest, FunctionalConfigurationOptionOwnerKind,
                 uint64_t, FunctionalOptionScopeKind,
                 FunctionalConfigurationOptionKind>,
      const FunctionalConfigurationOption *>
      configurationOptionsByKey =
          indexRecords(db.functionalConfigurationOptions, [](const auto &row) {
            return std::tie(row.type, row.configuration, row.ownerKind,
                            row.owner, row.scope, row.option);
          });

  // A failure's diagnostic, whether a string is valid UTF-8, and an item's
  // sample expression.
  Status fail(Status s, const char *field, std::string detail = {});
  bool text(const std::string &s);
  const FunctionalExpression *sampleExpressionFor(uint64_t item);

  // The value sets with a wildcard limb.
  IndexSet<uint64_t> wildcardValueSets;

  // Whether a record range fits its table and an integral range is ordered, a
  // real bound's value, the item, bin, type and value set lookups, and whether
  // a value set's wildcard limbs are well formed and whether it is one concrete
  // value.
  static bool checkedRange(uint32_t first, uint32_t count, size_t size);
  template <typename Limbs>
  static bool integralRangeOrdered(const Limbs &limbs, uint32_t first,
                                   uint32_t count, uint32_t bitWidth,
                                   CoverageSignedness signedness);
  static double decodeReal(uint64_t bits);
  const FunctionalItem *findItem(uint64_t id);
  const FunctionalBin *findBin(uint64_t id);
  const FunctionalType *findFunctionalType(uint64_t id);
  const FunctionalValueSet *findValueSet(uint64_t id);
  bool wildcardDefinitionValid(const FunctionalValueSet &set);
  bool staticSetIsConcreteSingleton(const FunctionalValueSet &set);

  // The container, aggregate, class and virtual interface types by id.
  IndexMap<uint64_t, const FunctionalContainerType *> containerTypesByID;
  IndexMap<uint64_t, const FunctionalAggregateType *> aggregateTypesByID;
  IndexMap<uint64_t, const FunctionalClassType *> classTypesByID;
  IndexMap<uint64_t, const FunctionalVirtualInterfaceType *> virtualTypesByID;

  // The expression lookup, and whether an expression, if any, has the given
  // owner, role and ordinals.
  const FunctionalExpression *findExpression(uint64_t id);
  bool expressionIs(uint64_t id, uint64_t owner,
                    FunctionalExpressionOwnerKind ownerKind,
                    FunctionalExpressionRole role, uint32_t ordinal,
                    uint32_t subordinal);

  // The bin plans by bin.
  IndexMap<uint64_t, const FunctionalBinPlan *> binPlans;

  // Each cross's target items.
  IndexMap<uint64_t, std::vector<uint64_t>> targetsByCross;

  // The cross selector nodes by id, and the value predicate nodes by selector
  // and ordinal and by selector.
  IndexMap<uint64_t, const CrossSelectorNode *> nodesByID;
  IndexMap<std::pair<uint64_t, uint32_t>, const CrossPredicateNode *>
      predicateValues;
  IndexMap<uint64_t, std::vector<const CrossPredicateNode *>> predicateLeaves;

  // The tuple sets by id.
  IndexMap<uint64_t, const FunctionalTupleSet *> tupleSetsByID;

  // The runs and their flags, the resolved instances by run and id, and the
  // configurations.
  IndexSet<UUID> runs;
  IndexMap<UUID, uint64_t> runFlags;
  IndexMap<std::pair<UUID, uint64_t>, const ResolvedInstance *> instances;
  IndexSet<ConfigurationKey> configurations;

  // Whether a metric's entity exists, and whether a configuration exists.
  bool entityFor(MetricKind metric, uint64_t id);
  bool hasConfiguration(uint64_t type, const Digest &configuration);

  // The resolved items and bins by type, configuration and id.
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
           const ResolvedFunctionalItem *>
      resolvedItems;
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
           const ResolvedFunctionalBin *>
      resolvedBins;

  // An instance option's effective value for an item: the item's, else
  // (at_least and auto_bin_max) the group's, else the fallback.
  uint64_t effectiveUnsignedOption(uint64_t type, const Digest &configuration,
                                   uint64_t item,
                                   FunctionalConfigurationOptionKind option,
                                   uint64_t fallback);

  // The resolved value sets by type, configuration and id; how many bin plans,
  // transition steps, tuple components and cross selector bindings use each;
  // the predicate value sets by type, configuration, selector and ordinal, and
  // the matches value sets by type, configuration and selector; and the
  // wildcard value sets.
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
           const ResolvedFunctionalValueSet *>
      resolvedValueSets;
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>, uint32_t>
      resolvedValueSetConsumers;
  IndexMap<std::tuple<uint64_t, Digest, uint64_t, uint32_t>,
           const ResolvedFunctionalValueSet *>
      resolvedPredicateValues;
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
           const ResolvedFunctionalValueSet *>
      resolvedMatchesValues;
  IndexSet<std::tuple<uint64_t, Digest, uint64_t>> resolvedWildcardValueSets;

  // The resolved bin plans by type, configuration and bin.
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
           const ResolvedFunctionalBinPlan *>
      resolvedBinPlans;

  // The resolved bin groups by type, configuration, item and template bin.
  using ResolvedBinGroupKey = std::tuple<uint64_t, Digest, uint64_t, uint64_t>;
  IndexMap<ResolvedBinGroupKey, const ResolvedFunctionalBinGroup *> binGroups;

  // Whether a resolved value set is one concrete value.
  bool resolvedSetIsConcreteSingleton(const ResolvedFunctionalValueSet &set);

  // The automatic cross nodes by type, configuration, cross and id, and their
  // edges by node and bin.
  using ResolvedCrossNodeKey = std::tuple<uint64_t, Digest, uint64_t, uint64_t>;
  IndexMap<ResolvedCrossNodeKey, const ResolvedCrossAutomaticNode *>
      automaticNodesByID;
  using AutomaticEdgeKey =
      std::tuple<uint64_t, Digest, uint64_t, uint64_t, uint64_t>;
  IndexMap<AutomaticEdgeKey, const ResolvedCrossAutomaticEdge *>
      automaticEdgesByKey;
};

Status DatabaseValidator::fail(Status s, const char *field,
                               std::string detail) {
  setDiagnostic(diagnostic, s, 0, SectionKind::Strings, NoRecord, field,
                std::move(detail));
  return s;
}

bool DatabaseValidator::text(const std::string &s) { return validUtf8(s); }

const FunctionalExpression *
DatabaseValidator::sampleExpressionFor(uint64_t item) {
  const auto &rows =
      lookupRows(expressionsByOwner,
                 std::make_tuple(FunctionalExpressionOwnerKind::Item, item,
                                 FunctionalExpressionRole::CoverpointSample));
  return rows.empty() ? nullptr : &rows.front();
}

void DatabaseValidator::collectTemplateBinKinds() {
  for (const auto &bin : db.functionalBins) {
    auto &kinds = templateBinKinds[bin.item];
    kinds.first |= (bin.kind == FunctionalBinKind::State ||
                    bin.kind == FunctionalBinKind::Transition) &&
                   !(bin.flags & (FunctionalBinIgnore | FunctionalBinIllegal |
                                  FunctionalBinAutomatic));
    kinds.second |= (bin.flags & FunctionalBinAutomatic) != 0;
  }
}

Status DatabaseValidator::checkHeaderAndSourceFiles() {
  if ((db.flags & ~KnownHeaderFlags) != 0)
    return fail(Status::InvalidEnum, "header.flags");
  if (!text(db.producer))
    return fail(Status::InvalidUtf8, "producer");
  if (!uniqueNonzero(db.sourceFiles, [](const auto &v) { return v.id; }) ||
      !uniqueNonzero(db.scopes, [](const auto &v) { return v.id; }) ||
      !uniqueNonzero(db.linePoints, [](const auto &v) { return v.id; }) ||
      !uniqueNonzero(db.assertionPoints, [](const auto &v) { return v.id; }) ||
      !uniqueNonzero(db.fsmStates, [](const auto &v) { return v.id; }) ||
      !uniqueNonzero(db.toggleObjects, [](const auto &v) { return v.id; }) ||
      !uniqueNonzero(db.functionalTypes, [](const auto &v) { return v.id; }) ||
      !uniqueNonzero(db.functionalItems, [](const auto &v) { return v.id; }) ||
      !uniqueNonzero(db.functionalBins, [](const auto &v) { return v.id; }))
    return fail(Status::UnsortedOrDuplicate, "entity_id",
                "entity IDs must be nonzero and unique within a table");
  if (!std::is_sorted(
          db.sourceFiles.begin(), db.sourceFiles.end(),
          [](const auto &a, const auto &b) { return a.id < b.id; }) ||
      !std::is_sorted(
          db.scopes.begin(), db.scopes.end(),
          [](const auto &a, const auto &b) { return a.id < b.id; }) ||
      !std::is_sorted(
          db.linePoints.begin(), db.linePoints.end(),
          [](const auto &a, const auto &b) { return a.id < b.id; }) ||
      !std::is_sorted(
          db.assertionPoints.begin(), db.assertionPoints.end(),
          [](const auto &a, const auto &b) { return a.id < b.id; }) ||
      !std::is_sorted(
          db.fsmStates.begin(), db.fsmStates.end(),
          [](const auto &a, const auto &b) { return a.id < b.id; }) ||
      !std::is_sorted(
          db.toggleObjects.begin(), db.toggleObjects.end(),
          [](const auto &a, const auto &b) { return a.id < b.id; }) ||
      !std::is_sorted(
          db.functionalTypes.begin(), db.functionalTypes.end(),
          [](const auto &a, const auto &b) { return a.id < b.id; }) ||
      !std::is_sorted(
          db.functionalItems.begin(), db.functionalItems.end(),
          [](const auto &a, const auto &b) { return a.id < b.id; }) ||
      !std::is_sorted(db.functionalBins.begin(), db.functionalBins.end(),
                      [](const auto &a, const auto &b) { return a.id < b.id; }))
    return fail(Status::UnsortedOrDuplicate, "entity_order");
  for (const auto &v : db.sourceFiles)
    if (!text(v.path))
      return fail(Status::InvalidUtf8, "source.path");
  return Status::Ok;
}

Status DatabaseValidator::checkScopes() {
  IndexMap<uint64_t, uint64_t> scopeParents;
  for (const auto &v : db.scopes) {
    if (!text(v.name) || !text(v.definition))
      return fail(Status::InvalidUtf8, "scope");
    if (v.parent && !scopesByID.count(v.parent))
      return fail(Status::InvalidReference, "scope.parent");
    scopeParents.emplace(v.id, v.parent);
  }
  // Scope selection walks descendants at runtime. Reject cycles here so every
  // consumer can rely on a forest without revalidating hostile images.
  IndexMap<uint64_t, uint8_t> scopeColors;
  for (const auto &scope : db.scopes) {
    if (scopeColors[scope.id] == 2)
      continue;
    std::vector<uint64_t> path;
    uint64_t cursor = scope.id;
    while (cursor) {
      uint8_t &color = scopeColors[cursor];
      if (color == 2)
        break;
      if (color == 1)
        return fail(Status::InvalidReference, "scope.parent_cycle");
      color = 1;
      path.push_back(cursor);
      cursor = scopeParents.at(cursor);
    }
    for (uint64_t id : path)
      scopeColors[id] = 2;
  }
  return Status::Ok;
}

Status DatabaseValidator::checkCodeCoverage() {
  for (const auto &v : db.linePoints)
    if (!sourceFilesByID.count(v.file) || !sourceFilesByID.count(v.endFile) ||
        !scopesByID.count(v.scope) || !v.line || !v.endLine ||
        !text(v.macroName))
      return fail(text(v.macroName) ? Status::InvalidReference
                                    : Status::InvalidUtf8,
                  "line_point");
  for (const auto &v : db.assertionPoints)
    if (!text(v.name) || !scopesByID.count(v.scope) ||
        !sourceFilesByID.count(v.file) || !v.line || !v.endLine ||
        static_cast<uint32_t>(v.kind) <
            static_cast<uint32_t>(AssertionKind::Assert) ||
        static_cast<uint32_t>(v.kind) >
            static_cast<uint32_t>(AssertionKind::Cover) ||
        v.flags != 0)
      return fail(text(v.name) ? Status::InvalidReference : Status::InvalidUtf8,
                  "assertion_point");
  // A machine's states share their scope, name, and width.
  IndexMap<uint64_t, const FSMState *> fsmMachines;
  for (const auto &v : db.fsmStates) {
    if (!text(v.name) || !text(v.machineName))
      return fail(Status::InvalidUtf8, "fsm_state");
    const FSMState *&first = fsmMachines[v.machine];
    if (!first)
      first = &v;
    if (!scopesByID.count(v.scope) || !sourceFilesByID.count(v.file) ||
        !v.machine || !v.line || !v.width || v.width > 64 ||
        (v.width < 64 && v.value >> v.width) || v.flags != 0 ||
        first->scope != v.scope || first->machineName != v.machineName ||
        first->width != v.width)
      return fail(Status::InvalidReference, "fsm_state");
  }
  for (const auto &v : db.toggleObjects)
    if (!text(v.name) || !scopesByID.count(v.scope) ||
        !sourceFilesByID.count(v.file) || !v.bitWidth ||
        v.bitWidth > UINT32_MAX / 4 || !v.line || !v.endLine ||
        (v.flags & ~ToggleObjectFourState) != 0 || v.typeRoot == UINT32_MAX ||
        v.typeRoot >= db.toggleDimensions.size() ||
        db.toggleDimensions[v.typeRoot].object != v.id)
      return fail(Status::InvalidReference, "toggle_object");
  uint64_t previousObject = 0;
  struct ToggleSubtree {
    uint32_t node;
    size_t end;
  };
  std::vector<ToggleSubtree> toggleSubtrees;
  for (size_t index = 0; index != db.toggleDimensions.size(); ++index) {
    if (index > UINT32_MAX)
      return fail(Status::InvalidReference, "toggle_dimension.index");
    const ToggleDimension &v = db.toggleDimensions[index];
    while (!toggleSubtrees.empty() && toggleSubtrees.back().end == index)
      toggleSubtrees.pop_back();
    if (!toggleSubtrees.empty() && toggleSubtrees.back().end < index)
      return fail(Status::InvalidReference, "toggle_dimension.preorder_span");
    const uint32_t kind = static_cast<uint32_t>(v.kind);
    if (!toggleObjectsByID.count(v.object) || !text(v.name) ||
        kind < static_cast<uint32_t>(ToggleDimensionKind::Root) ||
        kind > static_cast<uint32_t>(ToggleDimensionKind::Tag) ||
        v.flags != 0 || v.bitWidth == 0 ||
        v.bitOffset > UINT64_MAX - v.bitWidth)
      return fail(Status::InvalidReference, "toggle_dimension");
    if (index && v.object < previousObject)
      return fail(Status::UnsortedOrDuplicate, "toggle_dimension_order");
    previousObject = v.object;
    const uint32_t expectedParent =
        toggleSubtrees.empty() ? UINT32_MAX : toggleSubtrees.back().node;
    if (v.parent != expectedParent)
      return fail(Status::InvalidReference, "toggle_dimension.preorder_parent");
    if (v.parent == UINT32_MAX) {
      if (v.kind != ToggleDimensionKind::Root)
        return fail(Status::InvalidReference, "toggle_dimension.root");
    } else if (v.parent >= index ||
               db.toggleDimensions[v.parent].object != v.object) {
      return fail(Status::InvalidReference, "toggle_dimension.parent");
    } else {
      const ToggleDimension &parent = db.toggleDimensions[v.parent];
      if (parent.childCount == 0 ||
          index > static_cast<uint64_t>(v.parent) + parent.childCount ||
          v.bitOffset < parent.bitOffset ||
          v.bitOffset + v.bitWidth > parent.bitOffset + parent.bitWidth)
        return fail(Status::InvalidReference, "toggle_dimension.parent_span");
    }
    if (v.childCount == 0) {
      if (v.firstChild != UINT32_MAX)
        return fail(Status::InvalidReference, "toggle_dimension.children");
    } else if (v.firstChild != index + 1 ||
               v.firstChild >= db.toggleDimensions.size() ||
               v.childCount > db.toggleDimensions.size() - v.firstChild) {
      return fail(Status::InvalidReference, "toggle_dimension.children");
    }
    if (v.childCount != 0) {
      const size_t subtreeEnd = index + 1 + v.childCount;
      if (!toggleSubtrees.empty() && subtreeEnd > toggleSubtrees.back().end)
        return fail(Status::InvalidReference, "toggle_dimension.preorder_span");
      toggleSubtrees.push_back({static_cast<uint32_t>(index), subtreeEnd});
    }
    if (v.bitOffset + v.bitWidth > toggleObjectsByID.at(v.object)->bitWidth)
      return fail(Status::InvalidReference, "toggle_dimension.span");
  }
  for (size_t objectIndex = 0; objectIndex != db.toggleObjects.size();
       ++objectIndex) {
    const ToggleObject &object = db.toggleObjects[objectIndex];
    const ToggleDimension &root = db.toggleDimensions[object.typeRoot];
    uint64_t end = objectIndex + 1 == db.toggleObjects.size()
                       ? db.toggleDimensions.size()
                       : db.toggleObjects[objectIndex + 1].typeRoot;
    if (root.parent != UINT32_MAX || root.kind != ToggleDimensionKind::Root ||
        root.bitOffset != 0 || root.bitWidth != object.bitWidth ||
        object.typeRoot > end || root.childCount != end - object.typeRoot - 1 ||
        (root.childCount != 0 && root.firstChild != object.typeRoot + 1))
      return fail(Status::InvalidReference, "toggle_dimension.object_root");
    for (uint64_t index = object.typeRoot; index != end; ++index)
      if (db.toggleDimensions[index].object != object.id)
        return fail(Status::InvalidReference, "toggle_dimension.object_group");
  }
  return Status::Ok;
}

Status DatabaseValidator::checkFunctionalTypes() {
  IndexMap<uint64_t, std::string> functionalTypeHierarchies;
  IndexSet<std::string> functionalHierarchies;
  for (const auto &v : db.functionalTypes)
    if (!text(v.name) || !text(v.hierarchy) || v.hierarchy.empty() ||
        !scopesByID.count(v.scope) || (v.base && v.languageVersion != 2023) ||
        (v.languageVersion != 2017 && v.languageVersion != 2023) ||
        !functionalHierarchies.insert(v.hierarchy).second ||
        !functionalTypeHierarchies.emplace(v.id, v.hierarchy).second)
      return fail(Status::InvalidReference, "functional_type");
  detail::TypeHierarchyIndex typeHierarchy;
  if (!typeHierarchy.build(db.functionalTypes))
    return fail(Status::InvalidReference, "functional_type.base");
  IndexMap<uint64_t, std::string> functionalItemHierarchies;
  IndexMap<uint64_t, IndexSet<uint32_t>> itemOrdinals;
  IndexMap<uint64_t, uint64_t> itemCounts;
  for (const auto &v : db.functionalItems) {
    uint32_t kind = static_cast<uint32_t>(v.kind);
    auto typeHierarchy = functionalTypeHierarchies.find(v.type);
    if (!text(v.name) || !text(v.hierarchy) || v.hierarchy.empty() ||
        !functionalTypesByID.count(v.type) || v.goal > 100 ||
        (v.flags & ~FunctionalItemNonAggregating) != 0 ||
        typeHierarchy == functionalTypeHierarchies.end() ||
        v.hierarchy != typeHierarchy->second + "." + v.name ||
        !functionalHierarchies.insert(v.hierarchy).second ||
        !functionalItemHierarchies.emplace(v.id, v.hierarchy).second ||
        kind < static_cast<uint32_t>(FunctionalItemKind::Coverpoint) ||
        kind > static_cast<uint32_t>(FunctionalItemKind::Cross) ||
        !itemOrdinals[v.type].insert(v.ordinal).second)
      return fail(Status::InvalidReference, "functional_item");
    ++itemCounts[v.type];
  }
  for (const auto &[type, ordinals] : itemOrdinals)
    if (ordinals.size() != itemCounts[type] ||
        (!ordinals.empty() && *ordinals.rbegin() != ordinals.size() - 1))
      return fail(Status::InvalidReference, "functional_item.ordinal");
  IndexMap<uint64_t, IndexSet<uint32_t>> binOrdinals;
  IndexMap<uint64_t, uint64_t> binCounts;
  for (const auto &v : db.functionalBins) {
    uint32_t kind = static_cast<uint32_t>(v.kind);
    const auto *item = lookupRecord(functionalItemsByID, v.item);
    auto itemHierarchy = functionalItemHierarchies.find(v.item);
    bool typedOwner = item && ((v.kind == FunctionalBinKind::Cross) ==
                               (item->kind == FunctionalItemKind::Cross));
    if (!text(v.name) || !text(v.hierarchy) || v.hierarchy.empty() ||
        !typedOwner || itemHierarchy == functionalItemHierarchies.end() ||
        v.hierarchy != itemHierarchy->second + "." + v.name ||
        !functionalHierarchies.insert(v.hierarchy).second || v.atLeast != 1 ||
        (v.flags &
         ~(FunctionalBinDefault | FunctionalBinDefaultSequence |
           FunctionalBinIgnore | FunctionalBinIllegal | FunctionalBinWildcard |
           FunctionalBinAutomatic | FunctionalBinEmpty)) != 0 ||
        ((v.flags & FunctionalBinIgnore) && (v.flags & FunctionalBinIllegal)) ||
        ((v.flags & FunctionalBinDefault) &&
         v.kind != FunctionalBinKind::State) ||
        ((v.flags & FunctionalBinDefaultSequence) &&
         v.kind != FunctionalBinKind::Transition) ||
        ((v.flags & FunctionalBinDefault) &&
         (v.flags & FunctionalBinDefaultSequence)) ||
        ((v.flags & FunctionalBinWildcard) &&
         v.kind == FunctionalBinKind::Cross) ||
        ((v.flags & FunctionalBinAutomatic) &&
         (v.kind != FunctionalBinKind::State ||
          (v.flags & (FunctionalBinDefault | FunctionalBinDefaultSequence |
                      FunctionalBinIgnore | FunctionalBinIllegal |
                      FunctionalBinWildcard)))) ||
        ((v.flags & FunctionalBinDefaultSequence) &&
         v.flags != FunctionalBinDefaultSequence) ||
        ((v.flags & FunctionalBinDefault) && (v.flags & FunctionalBinIgnore)) ||
        kind < static_cast<uint32_t>(FunctionalBinKind::State) ||
        kind > static_cast<uint32_t>(FunctionalBinKind::Cross) ||
        !binOrdinals[v.item].insert(v.ordinal).second)
      return fail(Status::InvalidReference, "functional_bin",
                  "bin id " + std::to_string(v.id) + " owned by item " +
                      std::to_string(v.item) + " (actual " + v.hierarchy +
                      ", expected prefix " +
                      (itemHierarchy == functionalItemHierarchies.end()
                           ? std::string("<missing>")
                           : itemHierarchy->second) +
                      ", name " + v.name + ")");
    ++binCounts[v.item];
  }
  for (const auto &[item, ordinals] : binOrdinals)
    if (ordinals.size() != binCounts[item] ||
        (!ordinals.empty() && *ordinals.rbegin() != ordinals.size() - 1))
      return fail(Status::InvalidReference, "functional_bin.ordinal");
  return Status::Ok;
}

bool DatabaseValidator::checkedRange(uint32_t first, uint32_t count,
                                     size_t size) {
  return first <= size && count <= size - first;
}

template <typename Limbs>
bool DatabaseValidator::integralRangeOrdered(const Limbs &limbs, uint32_t first,
                                             uint32_t count, uint32_t bitWidth,
                                             CoverageSignedness signedness) {
  if (!count)
    return false;
  const auto &most = limbs[first + count - 1];
  bool lowNegative = false, highNegative = false;
  if (signedness == CoverageSignedness::Signed) {
    uint32_t signBit = (bitWidth - 1) % 64;
    lowNegative = ((most.lowAval >> signBit) & 1) != 0;
    highNegative = ((most.highAval >> signBit) & 1) != 0;
    if (lowNegative != highNegative)
      return lowNegative;
  }
  for (uint32_t index = count; index != 0; --index) {
    const auto &limb = limbs[first + index - 1];
    if (limb.lowAval != limb.highAval)
      return limb.lowAval < limb.highAval;
  }
  return true;
}

double DatabaseValidator::decodeReal(uint64_t bits) {
  double value;
  std::memcpy(&value, &bits, sizeof(value));
  return value;
}

const FunctionalItem *DatabaseValidator::findItem(uint64_t id) {
  return lookupRecord(functionalItemsByID, id);
}

const FunctionalBin *DatabaseValidator::findBin(uint64_t id) {
  return lookupRecord(functionalBinsByID, id);
}

const FunctionalType *DatabaseValidator::findFunctionalType(uint64_t id) {
  return lookupRecord(functionalTypesByID, id);
}

const FunctionalValueSet *DatabaseValidator::findValueSet(uint64_t id) {
  return lookupRecord(functionalValueSetsByID, id);
}

bool DatabaseValidator::wildcardDefinitionValid(const FunctionalValueSet &set) {
  for (uint32_t atomIndex = 0; atomIndex != set.atomCount; ++atomIndex) {
    const auto &atom = db.functionalValueAtoms[set.firstAtom + atomIndex];
    for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex) {
      const auto &limb = db.functionalValueLimbs[atom.firstLimb + limbIndex];
      if (limb.wildcardMask != limb.lowBval ||
          limb.wildcardMask != limb.highBval ||
          (limb.lowAval & limb.wildcardMask) ||
          (limb.highAval & limb.wildcardMask))
        return false;
    }
  }
  return true;
}

bool DatabaseValidator::staticSetIsConcreteSingleton(
    const FunctionalValueSet &set) {
  if (set.atomCount != 1)
    return false;
  const auto &atom = db.functionalValueAtoms[set.firstAtom];
  if (set.kind == FunctionalValueSetKind::Real)
    return decodeReal(atom.realLowBits) == decodeReal(atom.realHighBits);
  if (atom.kind != FunctionalValueAtomKind::IntegralValue)
    return false;
  for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex) {
    const auto &limb = db.functionalValueLimbs[atom.firstLimb + limbIndex];
    if (limb.lowAval != limb.highAval || limb.lowBval != limb.highBval ||
        limb.wildcardMask)
      return false;
  }
  return true;
}

Status DatabaseValidator::checkValueSets() {
  if (!uniqueNonzero(db.functionalValueSets,
                     [](const auto &v) { return v.id; }) ||
      !std::is_sorted(db.functionalValueSets.begin(),
                      db.functionalValueSets.end(),
                      [](const auto &a, const auto &b) { return a.id < b.id; }))
    return fail(Status::UnsortedOrDuplicate, "functional_value_set_order");
  size_t atomCursor = 0;
  size_t limbCursor = 0;
  for (const auto &set : db.functionalValueSets) {
    const FunctionalItem *item = findItem(set.item);
    const FunctionalType *ownerType =
        item ? findFunctionalType(item->type) : nullptr;
    uint32_t kind = static_cast<uint32_t>(set.kind);
    bool integralSet = set.kind == FunctionalValueSetKind::Integral;
    bool needsResolution = (set.flags & FunctionalValueSetNeedsResolution) != 0;
    bool hasDeferredAtom = false;
    if (!item || item->kind != FunctionalItemKind::Coverpoint ||
        !knownValueSetKind(kind) ||
        (set.flags & ~FunctionalValueSetNeedsResolution) != 0 ||
        set.firstAtom != atomCursor ||
        !checkedRange(set.firstAtom, set.atomCount,
                      db.functionalValueAtoms.size()) ||
        (set.setExpression && set.atomCount) ||
        (set.setExpression && !needsResolution) ||
        (set.kind == FunctionalValueSetKind::Real &&
         (!ownerType || ownerType->languageVersion < 2023)) ||
        (integralSet &&
         (!set.bitWidth || (set.signedness != CoverageSignedness::Unsigned &&
                            set.signedness != CoverageSignedness::Signed))) ||
        (!integralSet && (set.bitWidth != 64 ||
                          set.signedness != CoverageSignedness::NotApplicable)))
      return fail(Status::InvalidReference, "functional_value_set");
    for (uint32_t atomIndex = 0; atomIndex != set.atomCount; ++atomIndex) {
      const FunctionalValueAtom &atom =
          db.functionalValueAtoms[set.firstAtom + atomIndex];
      uint32_t atomKind = static_cast<uint32_t>(atom.kind);
      const uint64_t expectedLimbs =
          (uint64_t{set.bitWidth} + uint64_t{63}) / uint64_t{64};
      bool integralAtom = atom.kind == FunctionalValueAtomKind::IntegralValue ||
                          atom.kind == FunctionalValueAtomKind::IntegralRange;
      const uint32_t unboundedFlags =
          atom.flags & (FunctionalValueAtomLowerUnbounded |
                        FunctionalValueAtomUpperUnbounded);
      bool deferredAtom =
          (integralAtom && atom.limbCount == 0) ||
          (!integralAtom &&
           (atom.lowerExpression || atom.upperExpression || unboundedFlags));
      hasDeferredAtom |= deferredAtom;
      constexpr uint32_t definitionAtomFlags =
          FunctionalValueAtomLowerInclusive |
          FunctionalValueAtomUpperInclusive |
          FunctionalValueAtomLowerUnbounded |
          FunctionalValueAtomUpperUnbounded | FunctionalValueAtomRealRange;
      const uint32_t integralAtomFlags = FunctionalValueAtomLowerInclusive |
                                         FunctionalValueAtomUpperInclusive |
                                         unboundedFlags;
      if (atom.valueSet != set.id || atom.ordinal != atomIndex ||
          !knownValueAtomKind(atomKind) ||
          (atom.flags & ~definitionAtomFlags) != 0 ||
          unboundedFlags == (FunctionalValueAtomLowerUnbounded |
                             FunctionalValueAtomUpperUnbounded) ||
          ((unboundedFlags & FunctionalValueAtomLowerUnbounded) &&
           !(atom.flags & FunctionalValueAtomLowerInclusive)) ||
          ((unboundedFlags & FunctionalValueAtomUpperUnbounded) &&
           !(atom.flags & FunctionalValueAtomUpperInclusive)) ||
          atom.firstLimb != limbCursor ||
          !checkedRange(atom.firstLimb, atom.limbCount,
                        db.functionalValueLimbs.size()) ||
          (integralAtom != (set.kind == FunctionalValueSetKind::Integral)) ||
          (integralAtom && atom.flags != integralAtomFlags) ||
          ((atom.flags & FunctionalValueAtomRealRange) && integralAtom) ||
          (!integralAtom && !(atom.flags & FunctionalValueAtomRealRange) &&
           (unboundedFlags || atom.upperExpression ||
            (!deferredAtom &&
             decodeReal(atom.realLowBits) != decodeReal(atom.realHighBits)))) ||
          (unboundedFlags &&
           (!deferredAtom ||
            (integralAtom &&
             atom.kind != FunctionalValueAtomKind::IntegralRange) ||
            ((unboundedFlags & FunctionalValueAtomLowerUnbounded) &&
             (atom.lowerExpression || atom.realLowBits)) ||
            ((unboundedFlags & FunctionalValueAtomUpperUnbounded) &&
             (atom.upperExpression || atom.realHighBits)))) ||
          (integralAtom &&
           (atom.realLowBits || atom.realHighBits ||
            (!deferredAtom && uint64_t{atom.limbCount} != expectedLimbs))) ||
          (deferredAtom && !needsResolution) ||
          (!integralAtom && atom.limbCount != 0) ||
          (!integralAtom && deferredAtom &&
           (atom.realLowBits || atom.realHighBits)))
        return fail(Status::InvalidReference, "functional_value_atom");
      for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex) {
        const FunctionalValueLimb &limb =
            db.functionalValueLimbs[atom.firstLimb + limbIndex];
        if (limb.wildcardMask)
          wildcardValueSets.insert(set.id);
        if (limb.valueSet != set.id || limb.atomOrdinal != atomIndex ||
            limb.ordinal != limbIndex)
          return fail(Status::InvalidReference, "functional_value_limb");
        if (atom.kind == FunctionalValueAtomKind::IntegralValue &&
            (limb.lowAval != limb.highAval || limb.lowBval != limb.highBval))
          return fail(Status::InvalidReference,
                      "functional_value_limb.scalar_range");
        if (limbIndex + 1 == atom.limbCount && set.bitWidth % 64) {
          uint64_t valid = (uint64_t{1} << (set.bitWidth % 64)) - 1;
          if (((limb.lowAval | limb.lowBval | limb.highAval | limb.highBval |
                limb.wildcardMask) &
               ~valid) != 0)
            return fail(Status::InvalidReference,
                        "functional_value_limb.unused_bits");
        }
      }
      if (!deferredAtom &&
          atom.kind == FunctionalValueAtomKind::IntegralRange) {
        bool knownRange = true;
        for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex) {
          const auto &limb =
              db.functionalValueLimbs[atom.firstLimb + limbIndex];
          knownRange &=
              limb.lowBval == 0 && limb.highBval == 0 && limb.wildcardMask == 0;
        }
        if (!knownRange ||
            !integralRangeOrdered(db.functionalValueLimbs, atom.firstLimb,
                                  atom.limbCount, set.bitWidth, set.signedness))
          return fail(Status::InvalidReference, "functional_value_atom.range");
      }
      if (!deferredAtom && !integralAtom) {
        double low = decodeReal(atom.realLowBits);
        double high = decodeReal(atom.realHighBits);
        if (!std::isfinite(low) || !std::isfinite(high) || low > high ||
            (low == high && atom.flags != (FunctionalValueAtomLowerInclusive |
                                           FunctionalValueAtomUpperInclusive)))
          return fail(Status::InvalidReference, "functional_value_atom.real");
      }
      limbCursor += atom.limbCount;
    }
    if (needsResolution != (set.setExpression || hasDeferredAtom) ||
        (set.setExpression && hasDeferredAtom))
      return fail(Status::InvalidReference, "functional_value_set.resolution");
    atomCursor += set.atomCount;
  }
  if (atomCursor != db.functionalValueAtoms.size() ||
      limbCursor != db.functionalValueLimbs.size())
    return fail(Status::InvalidReference, "functional_value_ranges");
  return Status::Ok;
}

Status DatabaseValidator::checkTypeDescriptors() {
  uint64_t previousContainerType = 0;
  for (const auto &type : db.functionalContainerTypes) {
    if (!type.id || type.id <= previousContainerType)
      return fail(Status::UnsortedOrDuplicate,
                  "functional_container_type_order");
    previousContainerType = type.id;
    const bool associative =
        type.kind == FunctionalContainerKind::AssociativeArray;
    // Integral and element keys carry their width.
    const bool sizedKey =
        type.keyKind == FunctionalContainerKeyKind::Unsigned ||
        type.keyKind == FunctionalContainerKeyKind::Signed ||
        type.keyKind == FunctionalContainerKeyKind::Element;
    if (!enumBetween(type.kind, FunctionalContainerKind::DynamicArray,
                     FunctionalContainerKind::Mailbox) ||
        !enumBetween(type.keyKind, FunctionalContainerKeyKind::None,
                     FunctionalContainerKeyKind::Element) ||
        !type.elementType ||
        (associative ? type.keyKind == FunctionalContainerKeyKind::None
                     : type.keyKind != FunctionalContainerKeyKind::None) ||
        (sizedKey ? !type.keyWidth : bool(type.keyWidth)) ||
        (type.kind != FunctionalContainerKind::Queue && type.bound))
      return fail(Status::InvalidReference, "functional_container_type");
    containerTypesByID.emplace(type.id, &type);
  }

  uint64_t previousAggregateType = 0;
  for (const auto &type : db.functionalAggregateTypes) {
    if (!type.id || type.id <= previousAggregateType)
      return fail(Status::UnsortedOrDuplicate,
                  "functional_aggregate_type_order");
    previousAggregateType = type.id;
    if (!type.elementType || !type.bitWidth ||
        type.valueSize != (uint64_t{type.bitWidth} + 7) / 8 ||
        !type.alignment || (type.alignment & (type.alignment - 1)) ||
        (type.flags & ~uint32_t{1}))
      return fail(Status::InvalidReference, "functional_aggregate_type");
    aggregateTypesByID.emplace(type.id, &type);
  }

  uint64_t previousClassType = 0;
  for (const auto &type : db.functionalClassTypes) {
    if (!type.id || type.id <= previousClassType)
      return fail(Status::UnsortedOrDuplicate, "functional_class_type_order");
    previousClassType = type.id;
    if (!type.classType)
      return fail(Status::InvalidReference, "functional_class_type");
    classTypesByID.emplace(type.id, &type);
  }

  IndexSet<uint64_t> interfaceTypes;
  uint64_t previousVirtualType = 0;
  for (const auto &type : db.functionalVirtualInterfaceTypes) {
    if (!type.id || type.id <= previousVirtualType)
      return fail(Status::UnsortedOrDuplicate,
                  "functional_virtual_interface_type_order");
    previousVirtualType = type.id;
    if (!type.interfaceType)
      return fail(Status::InvalidReference,
                  "functional_virtual_interface_type");
    virtualTypesByID.emplace(type.id, &type);
    interfaceTypes.insert(type.interfaceType);
  }
  uint64_t previousVirtualScope = 0;
  for (const auto &scope : db.functionalVirtualInterfaceScopes) {
    if (!scope.id || scope.id <= previousVirtualScope)
      return fail(Status::UnsortedOrDuplicate,
                  "functional_virtual_interface_scope_order");
    previousVirtualScope = scope.id;
    if (!interfaceTypes.count(scope.interfaceType))
      return fail(Status::InvalidReference,
                  "functional_virtual_interface_scope");
  }
  return Status::Ok;
}

const FunctionalExpression *DatabaseValidator::findExpression(uint64_t id) {
  return lookupRecord(functionalExpressionsByID, id);
}

bool DatabaseValidator::expressionIs(uint64_t id, uint64_t owner,
                                     FunctionalExpressionOwnerKind ownerKind,
                                     FunctionalExpressionRole role,
                                     uint32_t ordinal, uint32_t subordinal) {
  if (!id)
    return true;
  const FunctionalExpression *expression = findExpression(id);
  return expression && expression->owner == owner &&
         expression->ownerKind == ownerKind && expression->role == role &&
         expression->ownerOrdinal == ordinal &&
         expression->ownerSubordinal == subordinal;
}

Status DatabaseValidator::checkFormalsAndExpressions() {
  if (!uniqueNonzero(db.functionalFormals,
                     [](const auto &v) { return v.id; }) ||
      !std::is_sorted(db.functionalFormals.begin(), db.functionalFormals.end(),
                      [](const auto &a, const auto &b) {
                        return std::make_tuple(a.type,
                                               static_cast<uint32_t>(a.kind),
                                               a.ordinal) <
                               std::make_tuple(b.type,
                                               static_cast<uint32_t>(b.kind),
                                               b.ordinal);
                      }))
    return fail(Status::UnsortedOrDuplicate, "functional_formal_order");
  IndexMap<std::pair<uint64_t, uint32_t>, uint32_t> nextFormalOrdinal;
  IndexSet<std::pair<uint64_t, std::string>> formalNames;
  IndexMap<uint64_t, const FunctionalFormal *> formalsByID;
  for (const auto &formal : db.functionalFormals) {
    const bool integral =
        formal.resultKind == FunctionalExpressionResultKind::Integral;
    const bool aggregate =
        formal.resultKind == FunctionalExpressionResultKind::Aggregate;
    const bool scalar =
        aggregate ||
        formal.resultKind == FunctionalExpressionResultKind::Boolean ||
        formal.resultKind == FunctionalExpressionResultKind::Integral ||
        formal.resultKind == FunctionalExpressionResultKind::Real ||
        formal.resultKind == FunctionalExpressionResultKind::ShortReal ||
        formal.resultKind == FunctionalExpressionResultKind::String ||
        formal.resultKind == FunctionalExpressionResultKind::Container ||
        formal.resultKind == FunctionalExpressionResultKind::ClassHandle ||
        formal.resultKind == FunctionalExpressionResultKind::Chandle ||
        formal.resultKind == FunctionalExpressionResultKind::Event ||
        formal.resultKind == FunctionalExpressionResultKind::Covergroup ||
        formal.resultKind == FunctionalExpressionResultKind::Process ||
        formal.resultKind == FunctionalExpressionResultKind::VirtualInterface ||
        formal.resultKind == FunctionalExpressionResultKind::Semaphore ||
        formal.resultKind == FunctionalExpressionResultKind::Mailbox;
    const bool container =
        formal.resultKind == FunctionalExpressionResultKind::Container ||
        formal.resultKind == FunctionalExpressionResultKind::Mailbox;
    auto key = std::make_pair(formal.type, static_cast<uint32_t>(formal.kind));
    if (!findFunctionalType(formal.type) || !text(formal.name) ||
        formal.name.empty() ||
        !enumBetween(formal.kind, FunctionalFormalKind::Constructor,
                     FunctionalFormalKind::Sample) ||
        !enumBetween(formal.direction, FunctionalFormalDirection::Input,
                     FunctionalFormalDirection::Ref) ||
        !scalar ||
        (container   ? !containerTypesByID.count(formal.valueType)
         : aggregate ? !aggregateTypesByID.count(formal.valueType)
         : formal.resultKind == FunctionalExpressionResultKind::ClassHandle
             ? !classTypesByID.count(formal.valueType)
         : formal.resultKind == FunctionalExpressionResultKind::Covergroup
             ? !functionalTypesByID.count(formal.valueType)
         : formal.resultKind == FunctionalExpressionResultKind::VirtualInterface
             ? !virtualTypesByID.count(formal.valueType)
             : bool(formal.valueType)) ||
        (container &&
         ((containerTypesByID.at(formal.valueType)->kind ==
           FunctionalContainerKind::Mailbox) !=
          (formal.resultKind == FunctionalExpressionResultKind::Mailbox))) ||
        (aggregate && aggregateTypesByID.at(formal.valueType)->bitWidth !=
                          formal.bitWidth) ||
        !enumBetween(formal.signedness, CoverageSignedness::Unsigned,
                     CoverageSignedness::NotApplicable) ||
        (integral &&
         (!formal.bitWidth ||
          formal.signedness == CoverageSignedness::NotApplicable)) ||
        (!integral &&
         ((!aggregate && formal.bitWidth) ||
          formal.signedness != CoverageSignedness::NotApplicable)) ||
        (formal.flags & ~FunctionalFormalHasDefault) ||
        (bool(formal.flags & FunctionalFormalHasDefault) !=
         bool(formal.defaultExpression)) ||
        formal.ordinal != nextFormalOrdinal[key]++ ||
        !formalNames.emplace(formal.type, formal.name).second ||
        !formalsByID.emplace(formal.id, &formal).second)
      return fail(Status::InvalidReference, "functional_formal");
  }
  auto findFormal = [&](uint64_t id) -> const FunctionalFormal * {
    auto found = formalsByID.find(id);
    return found == formalsByID.end() ? nullptr : found->second;
  };

  if (!uniqueNonzero(db.functionalExpressions,
                     [](const auto &v) { return v.id; }) ||
      !std::is_sorted(db.functionalExpressions.begin(),
                      db.functionalExpressions.end(),
                      [](const auto &a, const auto &b) { return a.id < b.id; }))
    return fail(Status::UnsortedOrDuplicate, "functional_expression_order");
  IndexSet<std::tuple<uint64_t, uint32_t, uint32_t, uint32_t, uint32_t>>
      expressionKeys;
  IndexMap<std::pair<uint64_t, uint32_t>, IndexSet<uint32_t>> resultOrdinals;
  for (const auto &expression : db.functionalExpressions) {
    bool ownerExists = false;
    uint64_t ownerType = 0;
    switch (expression.ownerKind) {
    case FunctionalExpressionOwnerKind::Type:
      ownerExists = functionalTypesByID.count(expression.owner);
      ownerType = expression.owner;
      break;
    case FunctionalExpressionOwnerKind::Item: {
      const FunctionalItem *owner = findItem(expression.owner);
      ownerExists = owner;
      ownerType = owner ? owner->type : 0;
      break;
    }
    case FunctionalExpressionOwnerKind::Bin: {
      const FunctionalBin *owner = findBin(expression.owner);
      const FunctionalItem *item = owner ? findItem(owner->item) : nullptr;
      ownerExists = owner;
      ownerType = item ? item->type : 0;
      break;
    }
    case FunctionalExpressionOwnerKind::Selector: {
      const auto *owner = lookupRecord(selectorsByID, expression.owner);
      const FunctionalItem *item = !owner ? nullptr : findItem(owner->cross);
      ownerExists = owner != nullptr;
      ownerType = item ? item->type : 0;
      break;
    }
    case FunctionalExpressionOwnerKind::ValueSet: {
      const FunctionalValueSet *owner = findValueSet(expression.owner);
      const FunctionalItem *item = owner ? findItem(owner->item) : nullptr;
      ownerExists = owner;
      ownerType = item ? item->type : 0;
      break;
    }
    case FunctionalExpressionOwnerKind::Formal: {
      const FunctionalFormal *owner = findFormal(expression.owner);
      ownerExists = owner;
      ownerType = owner ? owner->type : 0;
      break;
    }
    }
    bool validContract = false;
    switch (expression.role) {
    case FunctionalExpressionRole::SamplingEvent:
      validContract =
          expression.ownerKind == FunctionalExpressionOwnerKind::Type &&
          expression.resultKind == FunctionalExpressionResultKind::Boolean &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Event;
      break;
    case FunctionalExpressionRole::CoverpointSample:
      validContract =
          expression.ownerKind == FunctionalExpressionOwnerKind::Item &&
          findItem(expression.owner) &&
          findItem(expression.owner)->kind == FunctionalItemKind::Coverpoint &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Sample &&
          (expression.resultKind == FunctionalExpressionResultKind::Integral ||
           isRealResultKind(expression.resultKind));
      break;
    case FunctionalExpressionRole::CoverpointIff:
      validContract =
          expression.resultKind == FunctionalExpressionResultKind::Boolean &&
          expression.ownerKind == FunctionalExpressionOwnerKind::Item &&
          findItem(expression.owner) &&
          findItem(expression.owner)->kind == FunctionalItemKind::Coverpoint &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Sample;
      break;
    case FunctionalExpressionRole::CrossIff:
      validContract =
          expression.resultKind == FunctionalExpressionResultKind::Boolean &&
          expression.ownerKind == FunctionalExpressionOwnerKind::Item &&
          findItem(expression.owner) &&
          findItem(expression.owner)->kind == FunctionalItemKind::Cross &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Sample;
      break;
    case FunctionalExpressionRole::BinIff:
      validContract =
          expression.resultKind == FunctionalExpressionResultKind::Boolean &&
          expression.ownerKind == FunctionalExpressionOwnerKind::Bin &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Sample;
      break;
    case FunctionalExpressionRole::BinSet:
      validContract =
          ((expression.ownerKind == FunctionalExpressionOwnerKind::ValueSet &&
            expression.resultKind == FunctionalExpressionResultKind::Set) ||
           (expression.ownerKind == FunctionalExpressionOwnerKind::Selector &&
            expression.resultKind ==
                FunctionalExpressionResultKind::TupleQueue)) &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Constructor;
      break;
    case FunctionalExpressionRole::BinWith: {
      const FunctionalBin *owner = findBin(expression.owner);
      validContract =
          expression.resultKind == FunctionalExpressionResultKind::Boolean &&
          expression.ownerKind == FunctionalExpressionOwnerKind::Bin && owner &&
          owner->kind == FunctionalBinKind::State &&
          expression.ownerSubordinal == 0 &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Constructor;
      break;
    }
    case FunctionalExpressionRole::PredicateValue:
      validContract =
          expression.resultKind == FunctionalExpressionResultKind::Integral &&
          expression.ownerKind == FunctionalExpressionOwnerKind::Selector &&
          expression.ownerSubordinal == 0 &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Constructor;
      break;
    case FunctionalExpressionRole::SelectorWith:
      validContract =
          (expression.resultKind ==
               FunctionalExpressionResultKind::TupleQueue ||
           expression.resultKind == FunctionalExpressionResultKind::Boolean) &&
          expression.ownerKind == FunctionalExpressionOwnerKind::Selector &&
          expression.ownerOrdinal == 0 && expression.ownerSubordinal == 0 &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Constructor;
      break;
    case FunctionalExpressionRole::ArrayCardinality:
      validContract =
          expression.ownerKind == FunctionalExpressionOwnerKind::Bin &&
          expression.resultKind == FunctionalExpressionResultKind::Integral &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Constructor;
      break;
    case FunctionalExpressionRole::RepeatLower:
    case FunctionalExpressionRole::RepeatUpper:
      validContract =
          expression.ownerKind == FunctionalExpressionOwnerKind::Bin &&
          expression.resultKind == FunctionalExpressionResultKind::Integral &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Constructor;
      break;
    case FunctionalExpressionRole::SelectorMatches:
      validContract =
          expression.ownerKind == FunctionalExpressionOwnerKind::Selector &&
          expression.resultKind == FunctionalExpressionResultKind::Integral &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Constructor;
      break;
    case FunctionalExpressionRole::OptionRHS:
      validContract =
          (expression.ownerKind == FunctionalExpressionOwnerKind::Type ||
           expression.ownerKind == FunctionalExpressionOwnerKind::Item) &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Option;
      break;
    case FunctionalExpressionRole::ValueAtomSingleton:
    case FunctionalExpressionRole::ValueAtomLower:
    case FunctionalExpressionRole::ValueAtomUpper: {
      const FunctionalValueSet *valueSet = findValueSet(expression.owner);
      validContract =
          expression.ownerKind == FunctionalExpressionOwnerKind::ValueSet &&
          valueSet &&
          ((valueSet->kind == FunctionalValueSetKind::Integral &&
            expression.resultKind ==
                FunctionalExpressionResultKind::Integral) ||
           (valueSet->kind == FunctionalValueSetKind::Real &&
            (isRealResultKind(expression.resultKind) ||
             expression.resultKind ==
                 FunctionalExpressionResultKind::Integral))) &&
          expression.evaluationPhase ==
              FunctionalExpressionEvaluationPhase::Constructor;
      break;
    }
    case FunctionalExpressionRole::FormalDefault: {
      const FunctionalFormal *formal = findFormal(expression.owner);
      validContract =
          formal &&
          expression.ownerKind == FunctionalExpressionOwnerKind::Formal &&
          formal->defaultExpression == expression.id &&
          expression.ownerOrdinal == 0 && expression.ownerSubordinal == 0 &&
          expression.resultKind == formal->resultKind &&
          expression.bitWidth == formal->bitWidth &&
          expression.signedness == formal->signedness &&
          expression.evaluationPhase ==
              (formal->kind == FunctionalFormalKind::Constructor
                   ? FunctionalExpressionEvaluationPhase::Constructor
                   : FunctionalExpressionEvaluationPhase::Sample);
      break;
    }
    }
    const bool scalarResult =
        expression.resultKind == FunctionalExpressionResultKind::Integral;
    const bool aggregateResult =
        expression.resultKind == FunctionalExpressionResultKind::Aggregate;
    const bool setResult =
        expression.resultKind == FunctionalExpressionResultKind::Set;
    const bool validSetType =
        !setResult ||
        (expression.bitWidth &&
         (expression.signedness != CoverageSignedness::NotApplicable ||
          ((expression.bitWidth == 32 || expression.bitWidth == 64) &&
           !(expression.flags & FunctionalExpressionSetElementFourState))));
    bool validFlags = expression.flags == 0;
    if (setResult)
      validFlags =
          !(expression.flags & ~FunctionalExpressionSetElementFourState);
    else if (expression.role == FunctionalExpressionRole::CoverpointSample &&
             scalarResult)
      validFlags =
          !(expression.flags & ~FunctionalExpressionCoverpointFourState);
    else if (expression.role == FunctionalExpressionRole::SamplingEvent) {
      constexpr uint32_t eventFlags = FunctionalExpressionSamplingEventBlock |
                                      FunctionalExpressionSamplingEventEnd;
      validFlags =
          !(expression.flags & ~eventFlags) &&
          (!(expression.flags & FunctionalExpressionSamplingEventEnd) ||
           (expression.flags & FunctionalExpressionSamplingEventBlock));
    }
    if (((aggregateResult ||
          expression.resultKind ==
              FunctionalExpressionResultKind::ClassHandle ||
          expression.resultKind == FunctionalExpressionResultKind::Chandle ||
          expression.resultKind == FunctionalExpressionResultKind::Event ||
          expression.resultKind == FunctionalExpressionResultKind::Covergroup ||
          expression.resultKind == FunctionalExpressionResultKind::Process ||
          expression.resultKind ==
              FunctionalExpressionResultKind::VirtualInterface ||
          expression.resultKind == FunctionalExpressionResultKind::Semaphore ||
          expression.resultKind == FunctionalExpressionResultKind::Mailbox) &&
         (expression.ownerKind != FunctionalExpressionOwnerKind::Formal ||
          expression.role != FunctionalExpressionRole::FormalDefault)) ||
        !ownerExists || !validFlags || !validContract || !ownerType ||
        (scalarResult &&
         (!expression.bitWidth ||
          expression.signedness == CoverageSignedness::NotApplicable)) ||
        !validSetType ||
        (!scalarResult && !setResult &&
         ((!aggregateResult && expression.bitWidth) ||
          expression.signedness != CoverageSignedness::NotApplicable)) ||
        !enumBetween(expression.ownerKind, FunctionalExpressionOwnerKind::Type,
                     FunctionalExpressionOwnerKind::Formal) ||
        !enumBetween(expression.role, FunctionalExpressionRole::SamplingEvent,
                     FunctionalExpressionRole::PredicateValue) ||
        !enumBetween(expression.resultKind,
                     FunctionalExpressionResultKind::Boolean,
                     FunctionalExpressionResultKind::ShortReal) ||
        !enumBetween(expression.signedness, CoverageSignedness::Unsigned,
                     CoverageSignedness::NotApplicable) ||
        !enumBetween(expression.evaluationPhase,
                     FunctionalExpressionEvaluationPhase::Constructor,
                     FunctionalExpressionEvaluationPhase::Option) ||
        !expressionKeys
             .emplace(expression.owner,
                      static_cast<uint32_t>(expression.ownerKind),
                      static_cast<uint32_t>(expression.role),
                      expression.ownerOrdinal, expression.ownerSubordinal)
             .second ||
        !resultOrdinals[{ownerType,
                         static_cast<uint32_t>(expression.evaluationPhase)}]
             .insert(expression.resultOrdinal)
             .second)
      return fail(Status::InvalidReference, "functional_expression",
                  "expression " + std::to_string(expression.id));
  }
  for (const auto &formal : db.functionalFormals) {
    const FunctionalExpression *expression =
        formal.defaultExpression ? findExpression(formal.defaultExpression)
                                 : nullptr;
    if (formal.defaultExpression &&
        (!expression || expression->owner != formal.id ||
         expression->ownerKind != FunctionalExpressionOwnerKind::Formal ||
         expression->role != FunctionalExpressionRole::FormalDefault))
      return fail(Status::InvalidReference,
                  "functional_formal.default_expression");
  }
  for (const auto &[key, ordinals] : resultOrdinals)
    if (!ordinals.empty() &&
        (ordinals.size() != uint64_t(*ordinals.rbegin()) + 1))
      return fail(Status::InvalidReference,
                  "functional_expression.result_ordinal");
  for (const auto &set : db.functionalValueSets) {
    if (!expressionIs(set.setExpression, set.id,
                      FunctionalExpressionOwnerKind::ValueSet,
                      FunctionalExpressionRole::BinSet, 0, 0))
      return fail(Status::InvalidReference, "functional_value_set.expression");
    for (uint32_t atomOrdinal = 0; atomOrdinal != set.atomCount;
         ++atomOrdinal) {
      const auto &atom = db.functionalValueAtoms[set.firstAtom + atomOrdinal];
      FunctionalExpressionRole lowerRole =
          atom.kind == FunctionalValueAtomKind::IntegralValue ||
                  (atom.kind == FunctionalValueAtomKind::RealInterval &&
                   !atom.upperExpression &&
                   !(atom.flags & FunctionalValueAtomUpperUnbounded))
              ? FunctionalExpressionRole::ValueAtomSingleton
              : FunctionalExpressionRole::ValueAtomLower;
      bool deferred = (set.kind == FunctionalValueSetKind::Integral &&
                       atom.limbCount == 0) ||
                      (set.kind == FunctionalValueSetKind::Real &&
                       (atom.lowerExpression || atom.upperExpression ||
                        (atom.flags & (FunctionalValueAtomLowerUnbounded |
                                       FunctionalValueAtomUpperUnbounded))));
      if (!expressionIs(atom.lowerExpression, set.id,
                        FunctionalExpressionOwnerKind::ValueSet, lowerRole,
                        atomOrdinal, 0) ||
          !expressionIs(atom.upperExpression, set.id,
                        FunctionalExpressionOwnerKind::ValueSet,
                        FunctionalExpressionRole::ValueAtomUpper, atomOrdinal,
                        0) ||
          (atom.kind == FunctionalValueAtomKind::IntegralValue &&
           atom.upperExpression) ||
          (deferred && !(atom.flags & FunctionalValueAtomLowerUnbounded) &&
           !atom.lowerExpression) ||
          ((atom.flags & FunctionalValueAtomLowerUnbounded) &&
           atom.lowerExpression) ||
          ((atom.flags & FunctionalValueAtomUpperUnbounded) &&
           atom.upperExpression) ||
          ((atom.flags & FunctionalValueAtomLowerUnbounded) &&
           !atom.upperExpression) ||
          (deferred && atom.kind == FunctionalValueAtomKind::IntegralRange &&
           !(atom.flags & FunctionalValueAtomUpperUnbounded) &&
           !atom.upperExpression) ||
          (!deferred && (atom.lowerExpression || atom.upperExpression)))
        return fail(Status::InvalidReference,
                    "functional_value_atom.expression");
    }
  }
  return Status::Ok;
}

Status DatabaseValidator::checkBinAndOptionPlans() {
  for (const auto &plan : db.functionalBinPlans) {
    const FunctionalBin *bin = findBin(plan.bin);
    const FunctionalValueSet *set =
        plan.valueSet ? findValueSet(plan.valueSet) : nullptr;
    bool scalar = plan.arrayMode == FunctionalBinArrayMode::Scalar;
    bool unsized = plan.arrayMode == FunctionalBinArrayMode::Unsized;
    bool fixed = plan.arrayMode == FunctionalBinArrayMode::Fixed;
    bool state = bin && bin->kind == FunctionalBinKind::State;
    bool transition = bin && bin->kind == FunctionalBinKind::Transition;
    bool stateNeedsSet = state && !(bin->flags & FunctionalBinDefault);
    std::vector<const FunctionalExpression *> withExpressions;
    for (const auto &expression : lookupRows(
             expressionsByOwner,
             std::make_tuple(FunctionalExpressionOwnerKind::Bin, plan.bin,
                             FunctionalExpressionRole::BinWith)))
      withExpressions.push_back(&expression);
    sortByKey(withExpressions.begin(), withExpressions.end(),
              [](const auto *lhs) { return lhs->ownerOrdinal; });
    bool validWithOrdinals = true;
    for (uint32_t ordinal = 0; ordinal != withExpressions.size(); ++ordinal)
      validWithOrdinals &= withExpressions[ordinal]->ownerOrdinal == ordinal &&
                           withExpressions[ordinal]->semanticDigest ==
                               withExpressions.front()->semanticDigest;
    const FunctionalExpression *sampleExpression =
        sampleExpressionFor(bin ? bin->item : uint64_t{0});
    bool realState = state && sampleExpression &&
                     isRealResultKind(sampleExpression->resultKind);
    bool wildcardEncodingValid = !bin ||
                                 !(bin->flags & FunctionalBinWildcard) ||
                                 !set || wildcardDefinitionValid(*set);
    if (!bin || (!state && !transition) ||
        (stateNeedsSet != (plan.valueSet != 0)) ||
        (plan.valueSet && (!set || set->item != bin->item)) ||
        (plan.valueSet && wildcardValueSets.count(plan.valueSet) &&
         !(bin->flags & FunctionalBinWildcard)) ||
        (!withExpressions.empty() &&
         (!validWithOrdinals ||
          withExpressions.size() > MaxFunctionalWithCandidates || !state ||
          !stateNeedsSet || !set ||
          set->kind != FunctionalValueSetKind::Integral || set->setExpression ||
          (bin->flags & FunctionalBinWildcard))) ||
        !wildcardEncodingValid ||
        !expressionIs(plan.iffExpression, plan.bin,
                      FunctionalExpressionOwnerKind::Bin,
                      FunctionalExpressionRole::BinIff, 0, 0) ||
        !expressionIs(plan.cardinalityExpression, plan.bin,
                      FunctionalExpressionOwnerKind::Bin,
                      FunctionalExpressionRole::ArrayCardinality, 0, 0) ||
        (!scalar && !unsized && !fixed) ||
        (scalar &&
         (plan.arrayCardinality || plan.cardinalityExpression ||
          plan.distribution != FunctionalBinDistributionKind::None)) ||
        (unsized &&
         (plan.arrayCardinality || plan.cardinalityExpression ||
          plan.distribution != FunctionalBinDistributionKind::PerValue)) ||
        (fixed &&
         ((bool(plan.arrayCardinality) == bool(plan.cardinalityExpression)) ||
          plan.distribution != FunctionalBinDistributionKind::Uniform)) ||
        (state && (bin->flags & FunctionalBinDefault) && fixed) ||
        (realState && (bin->flags & FunctionalBinDefault) && unsized) ||
        (transition && fixed) ||
        (transition && (bin->flags & FunctionalBinDefaultSequence) &&
         !scalar) ||
        plan.flags != 0 || !binPlans.emplace(plan.bin, &plan).second)
      return fail(Status::InvalidReference, "functional_bin_plan");
  }
  if (!std::is_sorted(
          db.functionalBinPlans.begin(), db.functionalBinPlans.end(),
          [](const auto &a, const auto &b) { return a.bin < b.bin; }))
    return fail(Status::UnsortedOrDuplicate, "functional_bin_plan_order");
  for (const auto &bin : db.functionalBins)
    if ((bin.kind != FunctionalBinKind::Cross) != (binPlans.count(bin.id) != 0))
      return fail(Status::InvalidReference, "functional_bin_plan.completeness");

  IndexSet<std::tuple<uint32_t, uint64_t, uint32_t, uint32_t>> optionPlanKeys;
  for (const auto &plan : db.functionalOptionPlans) {
    bool group =
        plan.ownerKind == FunctionalConfigurationOptionOwnerKind::Group;
    bool validOwner = group ? functionalTypesByID.count(plan.owner)
                            : findItem(plan.owner) != nullptr;
    FunctionalExpressionOwnerKind expressionOwner =
        group ? FunctionalExpressionOwnerKind::Type
              : FunctionalExpressionOwnerKind::Item;
    const FunctionalItem *ownerItem = group ? nullptr : findItem(plan.owner);
    const FunctionalType *ownerType = findFunctionalType(
        group ? plan.owner : (ownerItem ? ownerItem->type : 0));
    FunctionalItemKind ownerItemKind =
        ownerItem ? ownerItem->kind : FunctionalItemKind::Coverpoint;
    bool typeScope = plan.scope == FunctionalOptionScopeKind::Type;
    bool optionLegal = false;
    switch (plan.option) {
    case FunctionalConfigurationOptionKind::Name:
    case FunctionalConfigurationOptionKind::PerInstance:
    case FunctionalConfigurationOptionKind::GetInstCoverage:
      optionLegal = !typeScope && group;
      break;
    case FunctionalConfigurationOptionKind::Strobe:
    case FunctionalConfigurationOptionKind::MergeInstances:
    case FunctionalConfigurationOptionKind::DistributeFirst:
      optionLegal = typeScope && group;
      break;
    case FunctionalConfigurationOptionKind::Weight:
    case FunctionalConfigurationOptionKind::Goal:
    case FunctionalConfigurationOptionKind::Comment:
      optionLegal = true;
      break;
    case FunctionalConfigurationOptionKind::AtLeast:
      optionLegal = !typeScope;
      break;
    case FunctionalConfigurationOptionKind::AutoBinMax:
    case FunctionalConfigurationOptionKind::DetectOverlap:
      optionLegal = !typeScope &&
                    (group || ownerItemKind == FunctionalItemKind::Coverpoint);
      break;
    case FunctionalConfigurationOptionKind::CrossNumPrintMissing:
      optionLegal =
          !typeScope && (group || ownerItemKind == FunctionalItemKind::Cross);
      break;
    case FunctionalConfigurationOptionKind::RealInterval:
      optionLegal = ownerType && ownerType->languageVersion >= 2023 &&
                    typeScope &&
                    (group || ownerItemKind == FunctionalItemKind::Coverpoint);
      break;
    case FunctionalConfigurationOptionKind::CrossRetainAutoBins:
      optionLegal = ownerType && ownerType->languageVersion >= 2023 &&
                    !typeScope &&
                    (group || ownerItemKind == FunctionalItemKind::Cross);
      break;
    }
    const FunctionalExpression *rhs = findExpression(plan.expression);
    FunctionalExpressionResultKind expectedResult =
        FunctionalExpressionResultKind::Integral;
    switch (plan.option) {
    case FunctionalConfigurationOptionKind::Name:
    case FunctionalConfigurationOptionKind::Comment:
      expectedResult = FunctionalExpressionResultKind::String;
      break;
    case FunctionalConfigurationOptionKind::DetectOverlap:
    case FunctionalConfigurationOptionKind::PerInstance:
    case FunctionalConfigurationOptionKind::MergeInstances:
    case FunctionalConfigurationOptionKind::GetInstCoverage:
    case FunctionalConfigurationOptionKind::DistributeFirst:
    case FunctionalConfigurationOptionKind::Strobe:
    case FunctionalConfigurationOptionKind::CrossRetainAutoBins:
      expectedResult = FunctionalExpressionResultKind::Boolean;
      break;
    case FunctionalConfigurationOptionKind::RealInterval:
      expectedResult = FunctionalExpressionResultKind::Real;
      break;
    default:
      break;
    }
    if (!validOwner || !ownerType || !optionLegal || !rhs ||
        (expectedResult == FunctionalExpressionResultKind::Real
             ? !isRealResultKind(rhs->resultKind)
             : rhs->resultKind != expectedResult) ||
        !enumBetween(plan.ownerKind,
                     FunctionalConfigurationOptionOwnerKind::Group,
                     FunctionalConfigurationOptionOwnerKind::Item) ||
        !enumBetween(plan.scope, FunctionalOptionScopeKind::Instance,
                     FunctionalOptionScopeKind::Type) ||
        !enumBetween(plan.option, FunctionalConfigurationOptionKind::Goal,
                     FunctionalConfigurationOptionKind::CrossRetainAutoBins) ||
        !expressionIs(plan.expression, plan.owner, expressionOwner,
                      FunctionalExpressionRole::OptionRHS, plan.ordinal,
                      static_cast<uint32_t>(plan.scope)) ||
        plan.flags != 0 ||
        !optionPlanKeys
             .emplace(static_cast<uint32_t>(plan.ownerKind), plan.owner,
                      static_cast<uint32_t>(plan.scope),
                      static_cast<uint32_t>(plan.option))
             .second)
      return fail(Status::InvalidReference, "functional_option_plan");
  }
  if (!std::is_sorted(
          db.functionalOptionPlans.begin(), db.functionalOptionPlans.end(),
          [](const auto &a, const auto &b) {
            return std::tie(a.ownerKind, a.owner, a.scope, a.option,
                            a.ordinal) <
                   std::tie(b.ownerKind, b.owner, b.scope, b.option, b.ordinal);
          }))
    return fail(Status::UnsortedOrDuplicate, "functional_option_plan_order");
  return Status::Ok;
}

Status DatabaseValidator::checkTransitionPrograms() {
  size_t alternativeCursor = 0;
  size_t stepCursor = 0;
  uint64_t previousProgramBin = 0;
  IndexSet<uint64_t> programmedBins;
  for (const auto &program : db.transitionPrograms) {
    const FunctionalBin *bin = findBin(program.bin);
    if (!bin || bin->kind != FunctionalBinKind::Transition ||
        bin->item != program.item || program.bin <= previousProgramBin ||
        program.flags != 0 || program.firstAlternative != alternativeCursor ||
        !checkedRange(program.firstAlternative, program.alternativeCount,
                      db.transitionAlternatives.size()) ||
        (!(bin->flags & FunctionalBinDefaultSequence) &&
         !program.alternativeCount) ||
        ((bin->flags & FunctionalBinDefaultSequence) &&
         program.alternativeCount) ||
        !programmedBins.insert(program.bin).second)
      return fail(Status::InvalidReference, "transition_program");
    previousProgramBin = program.bin;
    for (uint32_t alternativeIndex = 0;
         alternativeIndex != program.alternativeCount; ++alternativeIndex) {
      const TransitionAlternative &alternative =
          db.transitionAlternatives[program.firstAlternative +
                                    alternativeIndex];
      const FunctionalValueSet *terminal =
          findValueSet(alternative.terminalValueSet);
      if (alternative.bin != program.bin ||
          alternative.ordinal != alternativeIndex || alternative.flags != 0 ||
          !terminal || terminal->item != program.item ||
          alternative.firstStep != stepCursor || !alternative.stepCount ||
          !checkedRange(alternative.firstStep, alternative.stepCount,
                        db.transitionSteps.size()))
        return fail(Status::InvalidReference, "transition_alternative");
      for (uint32_t stepIndex = 0; stepIndex != alternative.stepCount;
           ++stepIndex) {
        const TransitionStep &step =
            db.transitionSteps[alternative.firstStep + stepIndex];
        const FunctionalValueSet *valueSet = findValueSet(step.valueSet);
        uint32_t repetition = static_cast<uint32_t>(step.repetition);
        bool unresolved = (step.flags & TransitionStepNeedsResolution) != 0;
        bool validBounds =
            unresolved ||
            (step.lowerBound >= 1 && step.upperBound >= step.lowerBound &&
             (step.repetition != TransitionRepetitionKind::Once ||
              (step.lowerBound == 1 && step.upperBound == 1)) &&
             (step.repetition != TransitionRepetitionKind::Consecutive ||
              step.upperBound != TransitionUnbounded));
        if (step.bin != program.bin ||
            step.alternativeOrdinal != alternativeIndex ||
            step.ordinal != stepIndex || !valueSet ||
            valueSet->item != program.item ||
            (wildcardValueSets.count(step.valueSet) &&
             !(bin->flags & FunctionalBinWildcard)) ||
            ((bin->flags & FunctionalBinWildcard) &&
             !wildcardDefinitionValid(*valueSet)) ||
            !expressionIs(step.lowerExpression, step.bin,
                          FunctionalExpressionOwnerKind::Bin,
                          FunctionalExpressionRole::RepeatLower,
                          alternativeIndex, stepIndex) ||
            !expressionIs(step.upperExpression, step.bin,
                          FunctionalExpressionOwnerKind::Bin,
                          FunctionalExpressionRole::RepeatUpper,
                          alternativeIndex, stepIndex) ||
            !knownTransitionRepetition(repetition) ||
            (step.flags & ~TransitionStepNeedsResolution) != 0 ||
            (unresolved && !step.lowerExpression) ||
            (unresolved && step.repetition == TransitionRepetitionKind::Once) ||
            (!unresolved && (step.lowerExpression || step.upperExpression)) ||
            !validBounds)
          return fail(Status::InvalidReference, "transition_step");
        bool variableLength =
            step.repetition == TransitionRepetitionKind::Goto ||
            step.repetition == TransitionRepetitionKind::Nonconsecutive ||
            step.upperBound == TransitionUnbounded;
        bool arrayed =
            binPlans.at(bin->id)->arrayMode == FunctionalBinArrayMode::Unsized;
        if (arrayed && step.repetition != TransitionRepetitionKind::Once &&
            step.repetition != TransitionRepetitionKind::Consecutive)
          return fail(Status::InvalidReference,
                      "transition_step.array_repetition");
        if ((variableLength &&
             (bin->flags & (FunctionalBinIgnore | FunctionalBinIllegal))) ||
            (variableLength && arrayed))
          return fail(Status::InvalidReference,
                      "transition_step.unbounded_role");
      }
      const TransitionStep &last =
          db.transitionSteps[alternative.firstStep + alternative.stepCount - 1];
      if (last.valueSet != alternative.terminalValueSet ||
          (alternative.stepCount == 1 &&
           !((last.flags & TransitionStepNeedsResolution) != 0) &&
           last.lowerBound == 1 && last.upperBound == 1))
        return fail(Status::InvalidReference, "transition_alternative.length");
      stepCursor += alternative.stepCount;
    }
    alternativeCursor += program.alternativeCount;
  }
  if (alternativeCursor != db.transitionAlternatives.size() ||
      stepCursor != db.transitionSteps.size())
    return fail(Status::InvalidReference, "transition_ranges");
  for (const auto &bin : db.functionalBins)
    if ((bin.kind == FunctionalBinKind::Transition) !=
        (programmedBins.count(bin.id) != 0))
      return fail(Status::InvalidReference, "transition_program.completeness");
  return Status::Ok;
}

Status DatabaseValidator::checkCrossPlans() {
  size_t targetCursor = 0;
  size_t crossBinCursor = 0;
  uint64_t previousCross = 0;
  for (const auto &plan : db.crossPlans) {
    const FunctionalItem *cross = findItem(plan.item);
    uint32_t retain = static_cast<uint32_t>(plan.retainAutoPolicy);
    if (!cross || cross->kind != FunctionalItemKind::Cross ||
        plan.item <= previousCross || plan.targetCount < 2 ||
        plan.firstTarget != targetCursor ||
        !checkedRange(plan.firstTarget, plan.targetCount,
                      db.crossTargets.size()) ||
        plan.firstBin != crossBinCursor ||
        !checkedRange(plan.firstBin, plan.binCount, db.crossBins.size()) ||
        !knownCrossRetainPolicy(retain) || plan.flags != 0 ||
        !plan.tupleElementType || !plan.tupleProvenanceSpan ||
        plan.tupleProvenanceSpan > UINT64_MAX - 7 ||
        (plan.tupleProvenanceSpan + 7) / 8 > ParseLimits{}.maxSectionBytes ||
        (plan.tupleFlags & ~CrossTupleFourState) != 0 ||
        !expressionIs(plan.iffExpression, plan.item,
                      FunctionalExpressionOwnerKind::Item,
                      FunctionalExpressionRole::CrossIff, 0, 0))
      return fail(Status::InvalidReference, "cross_plan");
    previousCross = plan.item;
    IndexSet<uint64_t> uniqueTargets;
    auto &targetIDs = targetsByCross[plan.item];
    uint64_t previousTupleEnd = 0;
    bool tupleFourState = false;
    for (uint32_t targetIndex = 0; targetIndex != plan.targetCount;
         ++targetIndex) {
      const CrossTarget &target =
          db.crossTargets[plan.firstTarget + targetIndex];
      const FunctionalItem *targetItem = findItem(target.target);
      const FunctionalExpression *sample = sampleExpressionFor(target.target);
      const bool integral =
          target.tupleResultKind == FunctionalExpressionResultKind::Integral;
      const bool real = isRealResultKind(target.tupleResultKind);
      const bool fieldFourState =
          (target.tupleFlags & CrossTupleFieldFourState) != 0;
      const bool domainFourState =
          (target.tupleFlags & CrossTargetDomainFourState) != 0;
      const bool validIntegral =
          integral && target.tupleBitWidth &&
          (target.tupleSignedness == CoverageSignedness::Signed ||
           target.tupleSignedness == CoverageSignedness::Unsigned);
      const bool validReal =
          real &&
          target.tupleBitWidth ==
              getRealResultBitWidth(target.tupleResultKind) &&
          target.tupleSignedness == CoverageSignedness::NotApplicable &&
          !fieldFourState &&
          (target.tupleBitOffset & (target.tupleBitWidth - 1)) == 0;
      if (target.cross != plan.item || target.ordinal != targetIndex ||
          !targetItem || targetItem->kind != FunctionalItemKind::Coverpoint ||
          targetItem->type != cross->type ||
          !uniqueTargets.insert(target.target).second || !sample ||
          sample->resultKind != target.tupleResultKind ||
          (integral && sample->bitWidth != target.tupleBitWidth) ||
          sample->signedness != target.tupleSignedness ||
          (target.tupleFlags &
           ~(CrossTupleFieldFourState | CrossTargetDomainFourState)) != 0 ||
          (domainFourState && !fieldFourState) ||
          (!validIntegral && !validReal) ||
          target.tupleBitOffset < previousTupleEnd ||
          target.tupleBitOffset > plan.tupleProvenanceSpan ||
          target.tupleBitWidth >
              plan.tupleProvenanceSpan - target.tupleBitOffset)
        return fail(Status::InvalidReference, "cross_target");
      previousTupleEnd = target.tupleBitOffset + target.tupleBitWidth;
      tupleFourState |= fieldFourState;
      targetIDs.push_back(target.target);
    }
    if (tupleFourState != ((plan.tupleFlags & CrossTupleFourState) != 0) ||
        previousTupleEnd > plan.tupleProvenanceSpan)
      return fail(Status::InvalidReference, "cross_plan.tuple_layout");
    targetCursor += plan.targetCount;
    crossBinCursor += plan.binCount;
  }
  if (targetCursor != db.crossTargets.size() ||
      crossBinCursor != db.crossBins.size())
    return fail(Status::InvalidReference, "cross_ranges");
  return Status::Ok;
}

Status DatabaseValidator::checkCrossSelectors() {
  const auto predicatesByID = indexRecords(db.crossPredicateNodes);
  IndexMap<std::pair<uint64_t, uint64_t>, const CrossTarget *> predicateTargets;
  for (const auto &target : db.crossTargets)
    predicateTargets.emplace(std::make_pair(target.cross, target.target),
                             &target);
  if (!uniqueNonzero(db.crossSelectorNodes, [](const auto &v) { return v.id; }))
    return fail(Status::UnsortedOrDuplicate, "cross_selector_node.id");
  size_t operandCursor = 0;
  uint64_t nodeCross = 0;
  uint32_t expectedNodeOrdinal = 0;
  for (const auto &node : db.crossSelectorNodes) {
    if (node.cross != nodeCross) {
      if (nodeCross && node.cross <= nodeCross)
        return fail(Status::UnsortedOrDuplicate, "cross_selector_node_order");
      nodeCross = node.cross;
      expectedNodeOrdinal = 0;
    }
    const FunctionalItem *cross = findItem(node.cross);
    auto targetList = targetsByCross.find(node.cross);
    uint32_t kind = static_cast<uint32_t>(node.kind);
    if (!cross || cross->kind != FunctionalItemKind::Cross ||
        targetList == targetsByCross.end() ||
        node.ordinal != expectedNodeOrdinal++ ||
        (node.flags & ~CrossSelectorScalarWith) ||
        ((node.flags & CrossSelectorScalarWith) && !node.withExpression) ||
        !knownCrossSelectorKind(kind) || node.firstOperand != operandCursor ||
        !checkedRange(node.firstOperand, node.operandCount,
                      db.crossSelectorOperands.size()) ||
        !nodesByID.emplace(node.id, &node).second)
      return fail(Status::InvalidReference, "cross_selector_node");
    auto targetIsCrossed = [&](uint64_t target) {
      return predicateTargets.count({node.cross, target});
    };
    auto validSet = [&](uint64_t setID) {
      const FunctionalValueSet *set = setID ? findValueSet(setID) : nullptr;
      return !setID || (set && set->item == node.target &&
                        !wildcardValueSets.count(setID));
    };
    unsigned expectedOperands = 0;
    bool validPayload = false;
    switch (node.kind) {
    case CrossSelectorKind::Binsof: {
      const FunctionalBin *selectedBin = node.bin ? findBin(node.bin) : nullptr;
      validPayload =
          targetIsCrossed(node.target) &&
          (!node.bin || (selectedBin && selectedBin->item == node.target)) &&
          validSet(node.valueSet) && !node.constructionExpression &&
          !node.tupleSet;
      break;
    }
    case CrossSelectorKind::Not:
      expectedOperands = 1;
      validPayload = !node.target && !node.bin && !node.valueSet &&
                     !node.constructionExpression && !node.tupleSet;
      break;
    case CrossSelectorKind::And:
    case CrossSelectorKind::Or:
      expectedOperands = 2;
      validPayload = !node.target && !node.bin && !node.valueSet &&
                     !node.constructionExpression && !node.tupleSet;
      break;
    case CrossSelectorKind::Set:
      expectedOperands = 0;
      validPayload =
          !node.target && !node.bin && !node.valueSet &&
          ((node.constructionExpression != 0) != (node.tupleSet != 0));
      break;
    case CrossSelectorKind::AllTuples:
      expectedOperands = 0;
      validPayload = !node.target && !node.bin && !node.valueSet &&
                     !node.constructionExpression && !node.tupleSet;
      break;
    case CrossSelectorKind::With:
      expectedOperands = 1;
      validPayload =
          !node.target && !node.bin && !node.valueSet &&
          ((node.withExpression != 0) != (node.predicateRoot != 0)) &&
          !node.constructionExpression && !node.tupleSet;
      break;
    }
    bool hasMatchSubject = node.withExpression || node.predicateRoot ||
                           node.constructionExpression || node.tupleSet;
    const FunctionalExpression *construction =
        node.constructionExpression
            ? findExpression(node.constructionExpression)
            : nullptr;
    bool validMatches =
        (node.matchesPolicy == CrossMatchesPolicy::None &&
         node.matchesCount == 0 && !node.matchesExpression &&
         !hasMatchSubject) ||
        (node.matchesPolicy == CrossMatchesPolicy::Count &&
         ((node.matchesExpression && node.matchesCount == 0) ||
          (!node.matchesExpression && node.matchesCount != 0))) ||
        (node.matchesPolicy == CrossMatchesPolicy::All &&
         node.matchesCount == 0 && !node.matchesExpression);
    const auto *with = findExpression(node.withExpression);
    if ((with && with->resultKind !=
                     ((node.flags & CrossSelectorScalarWith)
                          ? FunctionalExpressionResultKind::Boolean
                          : FunctionalExpressionResultKind::TupleQueue)) ||
        (node.predicateRoot &&
         (node.kind != CrossSelectorKind::With || node.flags ||
          !lookupRecord(predicatesByID, node.predicateRoot) ||
          lookupRecord(predicatesByID, node.predicateRoot)->selector !=
              node.id)) ||
        !validPayload || node.operandCount != expectedOperands ||
        !validMatches ||
        ((node.matchesPolicy != CrossMatchesPolicy::None) != hasMatchSubject) ||
        !expressionIs(node.withExpression, node.id,
                      FunctionalExpressionOwnerKind::Selector,
                      FunctionalExpressionRole::SelectorWith, 0, 0) ||
        !expressionIs(node.constructionExpression, node.id,
                      FunctionalExpressionOwnerKind::Selector,
                      FunctionalExpressionRole::BinSet, 0, 0) ||
        (construction && construction->resultKind !=
                             FunctionalExpressionResultKind::TupleQueue) ||
        !expressionIs(node.matchesExpression, node.id,
                      FunctionalExpressionOwnerKind::Selector,
                      FunctionalExpressionRole::SelectorMatches, 0, 0))
      return fail(Status::InvalidReference, "cross_selector_node.payload");
    for (uint32_t operandIndex = 0; operandIndex != node.operandCount;
         ++operandIndex) {
      const CrossSelectorOperand &operand =
          db.crossSelectorOperands[node.firstOperand + operandIndex];
      auto referenced = nodesByID.find(operand.operand);
      if (operand.node != node.id || operand.ordinal != operandIndex ||
          referenced == nodesByID.end() ||
          referenced->second->cross != node.cross ||
          referenced->second->ordinal >= node.ordinal)
        return fail(Status::InvalidReference, "cross_selector_operand");
    }
    operandCursor += node.operandCount;
  }
  if (operandCursor != db.crossSelectorOperands.size())
    return fail(Status::InvalidReference, "cross_selector_operand_range");

  if (db.crossPredicateOperands.size() > UINT32_MAX)
    return fail(Status::InvalidReference, "cross_predicate_operand_range");
  if (!uniqueNonzero(db.crossPredicateNodes,
                     [](const auto &node) { return node.id; }) ||
      !std::is_sorted(db.crossPredicateNodes.begin(),
                      db.crossPredicateNodes.end(),
                      [](const auto &a, const auto &b) {
                        return std::tie(a.selector, a.ordinal) <
                               std::tie(b.selector, b.ordinal);
                      }))
    return fail(Status::UnsortedOrDuplicate, "cross_predicate_node_order");
  IndexMap<uint64_t, uint32_t> predicateOrdinals;
  IndexSet<uint64_t> predicateExpressions;
  size_t predicateOperandCursor = 0;
  for (const auto &node : db.crossPredicateNodes) {
    if (node.firstOperand != predicateOperandCursor ||
        node.operandCount >
            db.crossPredicateOperands.size() - predicateOperandCursor)
      return fail(Status::InvalidReference, "cross_predicate_operand_range");
    predicateOperandCursor += node.operandCount;
    const auto *selector = lookupRecord(selectorsByID, node.selector);
    const auto *left =
        node.operandCount
            ? lookupRecord(predicatesByID,
                           db.crossPredicateOperands[node.firstOperand])
            : nullptr;
    const auto *value = findExpression(node.expression);
    const bool reduction = node.kind >= CrossPredicateKind::ReductionAnd &&
                           node.kind <= CrossPredicateKind::ReductionXnor;
    const bool unary = reduction || node.kind == CrossPredicateKind::Negate ||
                       node.kind == CrossPredicateKind::Cast ||
                       node.kind == CrossPredicateKind::LogicalNot ||
                       node.kind == CrossPredicateKind::BitNot ||
                       node.kind == CrossPredicateKind::Replicate;
    const bool leaf = node.kind == CrossPredicateKind::Target ||
                      node.kind == CrossPredicateKind::Value;
    const bool boolean = reduction ||
                         (node.kind >= CrossPredicateKind::Equal &&
                          node.kind <= CrossPredicateKind::LogicalOr) ||
                         (node.kind >= CrossPredicateKind::WildcardEqual &&
                          node.kind <= CrossPredicateKind::InsideRange);
    const bool select = node.kind == CrossPredicateKind::ElementSelect ||
                        node.kind == CrossPredicateKind::RangeSelect;
    const bool concatenate = node.kind == CrossPredicateKind::Concatenate;
    const bool replication = node.kind == CrossPredicateKind::Replicate;
    const bool conditional = node.kind == CrossPredicateKind::Conditional;
    const bool inside = node.kind == CrossPredicateKind::Inside;
    const bool insideRange = node.kind == CrossPredicateKind::InsideRange;
    const uint32_t rangeFlags = CrossPredicateLowerUnbounded |
                                CrossPredicateUpperUnbounded |
                                CrossPredicateAbsoluteTolerance;
    const uint32_t rangeArity =
        3 - bool(node.flags & CrossPredicateLowerUnbounded) -
        bool(node.flags & CrossPredicateUpperUnbounded);
    const bool arity = leaf                    ? node.operandCount == 0
                       : unary                 ? node.operandCount == 1
                       : conditional           ? node.operandCount >= 3
                       : concatenate || inside ? node.operandCount != 0
                       : insideRange           ? node.operandCount == rangeArity
                                               : node.operandCount == 2;
    uint64_t insideSubject = 0;
    uint64_t concatenatedWidth = 0;
    for (uint32_t i = 0; i != node.operandCount; ++i) {
      const auto *operand = lookupRecord(
          predicatesByID, db.crossPredicateOperands[node.firstOperand + i]);
      if (!operand || operand->selector != node.selector ||
          operand->ordinal >= node.ordinal ||
          (!operand->bitWidth && !concatenate))
        return fail(Status::InvalidReference, "cross_predicate_operand");
      if (concatenate)
        concatenatedWidth += operand->bitWidth;
      if (inside) {
        if ((operand->kind != CrossPredicateKind::WildcardEqual &&
             operand->kind != CrossPredicateKind::InsideRange) ||
            !operand->operandCount ||
            operand->firstOperand >= db.crossPredicateOperands.size())
          return fail(Status::InvalidReference,
                      "cross_predicate_inside_clause");
        uint64_t subject = db.crossPredicateOperands[operand->firstOperand];
        if (insideSubject && insideSubject != subject)
          return fail(Status::InvalidReference,
                      "cross_predicate_inside_subject");
        insideSubject = subject;
      }
    }
    bool validTarget = false;
    if (selector && node.target) {
      auto target = predicateTargets.find({selector->cross, node.target});
      validTarget = target != predicateTargets.end() &&
                    node.bitWidth == target->second->tupleBitWidth &&
                    node.signedness == target->second->tupleSignedness;
    }
    if (!selector || !selector->predicateRoot ||
        (!node.bitWidth &&
         (!replication || selector->predicateRoot == node.id)) ||
        !enumBetween(node.kind, CrossPredicateKind::Value,
                     CrossPredicateKind::InsideRange) ||
        (node.signedness != CoverageSignedness::Signed &&
         node.signedness != CoverageSignedness::Unsigned) ||
        (node.flags & ~(CrossPredicateTwoState | CrossPredicateAscending |
                        CrossPredicateBaseNamesHigh | rangeFlags)) ||
        (!select && (node.elementWidth || node.indexBase ||
                     (node.flags & ~(CrossPredicateTwoState |
                                     (insideRange ? rangeFlags : 0))))) ||
        (insideRange && (node.flags & CrossPredicateAbsoluteTolerance) &&
         (node.flags &
          (CrossPredicateLowerUnbounded | CrossPredicateUpperUnbounded))) ||
        (insideRange &&
         (node.flags &
          (CrossPredicateLowerUnbounded | CrossPredicateUpperUnbounded)) ==
             (CrossPredicateLowerUnbounded | CrossPredicateUpperUnbounded)) ||
        (boolean && node.kind >= CrossPredicateKind::WildcardEqual &&
         node.signedness != CoverageSignedness::Unsigned) ||
        (node.kind != CrossPredicateKind::RangeSelect &&
         (node.flags & CrossPredicateBaseNamesHigh)) ||
        !arity ||
        (concatenate && (concatenatedWidth != node.bitWidth ||
                         node.signedness != CoverageSignedness::Unsigned)) ||
        (replication &&
         (!left || !left->bitWidth || node.bitWidth % left->bitWidth ||
          node.signedness != CoverageSignedness::Unsigned)) ||
        (select &&
         (!node.elementWidth || !left || left->bitWidth % node.elementWidth ||
          node.bitWidth % node.elementWidth ||
          (node.kind == CrossPredicateKind::ElementSelect &&
           node.bitWidth != node.elementWidth))) ||
        node.ordinal != predicateOrdinals[node.selector]++ ||
        (boolean && node.bitWidth != 1) ||
        ((node.kind == CrossPredicateKind::Target) != (node.target != 0)) ||
        (node.target && !validTarget) ||
        ((node.kind == CrossPredicateKind::Value) != (node.expression != 0)) ||
        (node.expression &&
         (!value || value->bitWidth != node.bitWidth ||
          value->signedness != node.signedness ||
          !expressionIs(node.expression, node.selector,
                        FunctionalExpressionOwnerKind::Selector,
                        FunctionalExpressionRole::PredicateValue, node.ordinal,
                        0))))
      return fail(Status::InvalidReference, "cross_predicate_node");
    if (node.kind == CrossPredicateKind::Value) {
      predicateValues.emplace(std::make_pair(node.selector, node.ordinal),
                              &node);
      predicateExpressions.insert(node.expression);
      predicateLeaves[node.selector].push_back(&node);
    }
  }
  for (const auto &expression : db.functionalExpressions)
    if (expression.role == FunctionalExpressionRole::PredicateValue &&
        !predicateExpressions.count(expression.id))
      return fail(Status::InvalidReference, "cross_predicate_expression");
  if (predicateOperandCursor != db.crossPredicateOperands.size())
    return fail(Status::InvalidReference, "cross_predicate_operand_range");
  IndexSet<uint64_t> reachablePredicates;
  std::vector<uint64_t> pendingPredicates;
  for (const auto &selector : db.crossSelectorNodes)
    if (selector.predicateRoot)
      pendingPredicates.push_back(selector.predicateRoot);
  while (!pendingPredicates.empty()) {
    uint64_t id = pendingPredicates.back();
    pendingPredicates.pop_back();
    if (!reachablePredicates.insert(id).second)
      continue;
    const auto *node = lookupRecord(predicatesByID, id);
    if (!node)
      return fail(Status::InvalidReference, "cross_predicate_root");
    for (uint32_t i = 0; i != node->operandCount; ++i)
      pendingPredicates.push_back(
          db.crossPredicateOperands[node->firstOperand + i]);
  }
  if (reachablePredicates.size() != db.crossPredicateNodes.size())
    return fail(Status::InvalidReference, "cross_predicate_unreachable");

  // Scalar and queued predicates own one SelectorWith result. Symbolic
  // predicates instead own one PredicateValue for each captured leaf.
  for (const auto &node : db.crossSelectorNodes) {
    const auto &expressions = lookupRows(
        expressionsByOwner,
        std::make_tuple(FunctionalExpressionOwnerKind::Selector, node.id,
                        FunctionalExpressionRole::SelectorWith));
    if (node.withExpression ? expressions.size() != 1 ||
                                  expressions.front().id != node.withExpression
                            : !expressions.empty())
      return fail(Status::InvalidReference,
                  "cross_selector_node.with_expression_queue");
  }
  size_t seenCrossBins = 0;
  IndexSet<uint64_t> plannedCrossBins;
  IndexSet<uint64_t> reachableSelectors;
  for (const auto &plan : db.crossPlans) {
    for (uint32_t binIndex = 0; binIndex != plan.binCount; ++binIndex) {
      const CrossBinPlan &crossBin = db.crossBins[plan.firstBin + binIndex];
      const FunctionalBin *bin = findBin(crossBin.bin);
      auto root = nodesByID.find(crossBin.rootSelector);
      if (!bin || bin->kind != FunctionalBinKind::Cross ||
          bin->item != plan.item || crossBin.cross != plan.item ||
          !crossBin.rootSelector || root == nodesByID.end() ||
          root->second->cross != plan.item || crossBin.flags != 0 ||
          !plannedCrossBins.insert(crossBin.bin).second)
        return fail(Status::InvalidReference, "cross_bin");
      std::vector<uint64_t> worklist{crossBin.rootSelector};
      while (!worklist.empty()) {
        uint64_t id = worklist.back();
        worklist.pop_back();
        if (!reachableSelectors.insert(id).second)
          continue;
        const CrossSelectorNode *selected = nodesByID.at(id);
        for (uint32_t operand = 0; operand != selected->operandCount; ++operand)
          worklist.push_back(
              db.crossSelectorOperands[selected->firstOperand + operand]
                  .operand);
      }
      ++seenCrossBins;
    }
  }
  if (seenCrossBins != db.crossBins.size())
    return fail(Status::InvalidReference, "cross_bin_range");
  for (const auto &bin : db.functionalBins)
    if ((bin.kind == FunctionalBinKind::Cross) !=
        (plannedCrossBins.count(bin.id) != 0))
      return fail(Status::InvalidReference, "cross_bin.completeness");
  if (reachableSelectors.size() != db.crossSelectorNodes.size())
    return fail(Status::InvalidReference, "cross_selector_node.orphan");
  return Status::Ok;
}

Status DatabaseValidator::checkTupleSetsAndSourceRanges() {
  if (!uniqueNonzero(db.functionalTupleSets,
                     [](const auto &v) { return v.id; }) ||
      !std::is_sorted(db.functionalTupleSets.begin(),
                      db.functionalTupleSets.end(),
                      [](const auto &a, const auto &b) { return a.id < b.id; }))
    return fail(Status::UnsortedOrDuplicate, "functional_tuple_set_order");
  IndexMap<uint64_t, const FunctionalTuple *> tuplesByID;
  size_t tupleCursor = 0;
  size_t tupleComponentCursor = 0;
  for (const auto &set : db.functionalTupleSets) {
    auto node = nodesByID.find(set.selector);
    auto targetList = targetsByCross.find(set.cross);
    if (!tupleSetsByID.emplace(set.id, &set).second ||
        node == nodesByID.end() || node->second->cross != set.cross ||
        node->second->tupleSet != set.id ||
        targetList == targetsByCross.end() || set.firstTuple != tupleCursor ||
        !checkedRange(set.firstTuple, set.tupleCount,
                      db.functionalTupleSetTuples.size()) ||
        !enumBetween(set.elementMode, FunctionalTupleElementMode::BinTuple,
                     FunctionalTupleElementMode::ValueTuple) ||
        set.flags != 0)
      return fail(Status::InvalidReference, "functional_tuple_set");
    for (uint32_t tupleOrdinal = 0; tupleOrdinal != set.tupleCount;
         ++tupleOrdinal) {
      const auto &tuple =
          db.functionalTupleSetTuples[set.firstTuple + tupleOrdinal];
      if (!tuple.id || !tuplesByID.emplace(tuple.id, &tuple).second ||
          tuple.tupleSet != set.id || tuple.ordinal != tupleOrdinal ||
          tuple.firstComponent != tupleComponentCursor ||
          tuple.componentCount != targetList->second.size() ||
          !checkedRange(tuple.firstComponent, tuple.componentCount,
                        db.functionalTupleSetComponents.size()) ||
          tuple.flags != 0)
        return fail(Status::InvalidReference, "functional_tuple");
      for (uint32_t componentOrdinal = 0;
           componentOrdinal != tuple.componentCount; ++componentOrdinal) {
        const auto &component =
            db.functionalTupleSetComponents[tuple.firstComponent +
                                            componentOrdinal];
        bool binMode = set.elementMode == FunctionalTupleElementMode::BinTuple;
        const FunctionalBin *bin =
            component.bin ? findBin(component.bin) : nullptr;
        const FunctionalValueSet *valueSet =
            component.valueSet ? findValueSet(component.valueSet) : nullptr;
        uint64_t expectedTarget = targetList->second[componentOrdinal];
        if (component.tuple != tuple.id ||
            component.ordinal != componentOrdinal ||
            component.target != expectedTarget || component.flags != 0 ||
            (binMode != (component.bin != 0)) ||
            (binMode == (component.valueSet != 0)) ||
            (binMode &&
             (!bin || bin->item != expectedTarget ||
              (bin->flags & (FunctionalBinDefault | FunctionalBinIgnore |
                             FunctionalBinDefaultSequence |
                             FunctionalBinIllegal | FunctionalBinEmpty)))) ||
            (!binMode && (!valueSet || valueSet->item != expectedTarget ||
                          wildcardValueSets.count(component.valueSet) ||
                          !staticSetIsConcreteSingleton(*valueSet))))
          return fail(Status::InvalidReference, "functional_tuple_component");
      }
      tupleComponentCursor += tuple.componentCount;
    }
    tupleCursor += set.tupleCount;
  }
  if (tupleCursor != db.functionalTupleSetTuples.size() ||
      tupleComponentCursor != db.functionalTupleSetComponents.size())
    return fail(Status::InvalidReference, "functional_tuple_ranges");
  IndexSet<std::tuple<uint64_t, uint32_t, uint32_t>> sourceKeys;
  IndexSet<uint64_t> expandedBins;
  for (const auto &v : db.functionalSourceRanges) {
    uint32_t role = static_cast<uint32_t>(v.role);
    if (!functionalBinsByID.count(v.bin) || !knownFunctionalSourceRole(role) ||
        !sourceFilesByID.count(v.file) || !sourceFilesByID.count(v.endFile) ||
        !text(v.macroName) || !v.line || !v.endLine || v.flags != 0 ||
        ((v.role == FunctionalSourceRole::Expanded ||
          v.role == FunctionalSourceRole::Original) &&
         v.ordinal != 0) ||
        !sourceKeys.emplace(v.bin, role, v.ordinal).second)
      return fail(Status::InvalidReference, "functional_source_range");
    if (v.role == FunctionalSourceRole::Expanded)
      expandedBins.insert(v.bin);
  }
  IndexSet<uint64_t> sourcedBins;
  for (const auto &v : db.functionalSourceRanges)
    sourcedBins.insert(v.bin);
  for (uint64_t bin : sourcedBins)
    if (!expandedBins.count(bin))
      return fail(Status::InvalidReference, "functional_source_range.expanded");
  if (!std::is_sorted(db.functionalSourceRanges.begin(),
                      db.functionalSourceRanges.end(),
                      [](const auto &a, const auto &b) {
                        return std::tie(a.bin, a.role, a.ordinal) <
                               std::tie(b.bin, b.role, b.ordinal);
                      }))
    return fail(Status::UnsortedOrDuplicate, "functional_source_range_order");
  return Status::Ok;
}

bool DatabaseValidator::entityFor(MetricKind metric, uint64_t id) {
  switch (metric) {
  case MetricKind::Line:
    return linePointsByID.count(id);
  case MetricKind::Assertion:
    return assertionPointsByID.count(id);
  case MetricKind::FSM:
    return fsmStatesByID.count(id);
  case MetricKind::Toggle:
    return toggleObjectsByID.count(id);
  case MetricKind::Functional:
    return functionalBinsByID.count(id);
  default:
    return false;
  }
}

bool DatabaseValidator::hasConfiguration(uint64_t type,
                                         const Digest &configuration) {
  return configurations.count({type, configuration}) != 0;
}

Status DatabaseValidator::checkExclusionsRunsAndInstances() {
  IndexSet<std::pair<uint32_t, uint64_t>> excluded;
  for (const auto &v : db.exclusions) {
    if (!knownMetric(static_cast<uint32_t>(v.metric)) || !text(v.reason) ||
        !entityFor(v.metric, v.entity) ||
        !excluded.emplace(static_cast<uint32_t>(v.metric), v.entity).second)
      return fail(Status::InvalidDatabase, "exclusion");
  }
  if (!std::is_sorted(db.exclusions.begin(), db.exclusions.end(),
                      [](const auto &a, const auto &b) {
                        return std::tie(a.metric, a.entity) <
                               std::tie(b.metric, b.entity);
                      }))
    return fail(Status::UnsortedOrDuplicate, "exclusion_order");
  for (const auto &v : db.runs) {
    if ((v.flags & ~RunContainsCoverageMask) != 0)
      return fail(Status::InvalidDatabase, "run.flags");
    if (isNil(v.uuid) || !text(v.name) || !runs.insert(v.uuid).second)
      return fail(Status::DuplicateRun, "run.uuid");
    runFlags.emplace(v.uuid, v.flags);
    IndexSet<std::string> keys;
    for (const auto &t : v.tags)
      if (t.first.empty() || !text(t.first) || !text(t.second) ||
          !keys.insert(t.first).second)
        return fail(Status::UnsortedOrDuplicate, "run.tags");
    if (!std::is_sorted(v.tags.begin(), v.tags.end()))
      return fail(Status::UnsortedOrDuplicate, "run.tag_order");
  }
  if (!std::is_sorted(
          db.runs.begin(), db.runs.end(),
          [](const auto &a, const auto &b) { return a.uuid < b.uuid; }))
    return fail(Status::UnsortedOrDuplicate, "run_order");
  for (const auto &v : db.resolvedInstances)
    if (!runs.count(v.run) || !(runFlags.at(v.run) & RunContainsFunctional) ||
        !functionalTypesByID.count(v.type) || !v.id || !text(v.name) ||
        (v.flags & ~ResolvedInstanceGeneratedName) != 0 ||
        ((v.flags & ResolvedInstanceGeneratedName) && v.name.empty()) ||
        !instances.emplace(std::make_pair(v.run, v.id), &v).second)
      return fail(Status::InvalidReference, "resolved_instance");
  if (!std::is_sorted(db.resolvedInstances.begin(), db.resolvedInstances.end(),
                      [](const auto &a, const auto &b) {
                        return std::tie(a.run, a.id) < std::tie(b.run, b.id);
                      }))
    return fail(Status::UnsortedOrDuplicate, "resolved_instance_order");

  for (const auto &configuration : db.functionalConfigurations)
    if (!functionalTypesByID.count(configuration.type) ||
        configuration.flags != 0 ||
        !configurations.emplace(configuration.type, configuration.configuration)
             .second)
      return fail(Status::UnsortedOrDuplicate, "functional_configuration");
  if (!std::is_sorted(db.functionalConfigurations.begin(),
                      db.functionalConfigurations.end(),
                      [](const auto &a, const auto &b) {
                        return std::tie(a.type, a.configuration) <
                               std::tie(b.type, b.configuration);
                      }))
    return fail(Status::UnsortedOrDuplicate, "functional_configuration_order");
  for (const auto &[key, instance] : instances)
    if (!hasConfiguration(instance->type, instance->configuration))
      return fail(Status::InvalidReference, "resolved_instance.configuration");
  return Status::Ok;
}

Status DatabaseValidator::checkResolvedInstanceOptions() {
  using InstanceOwner = FunctionalConfigurationOptionOwnerKind;
  using InstanceOption = FunctionalConfigurationOptionKind;
  using InstanceValue = FunctionalConfigurationValueKind;
  for (const auto &option : db.resolvedInstanceOptions) {
    auto instance = instances.find({option.run, option.instance});
    const bool typeOption = option.instance == 0;
    if ((!typeOption && instance == instances.end()) || option.flags != 0)
      return fail(Status::InvalidReference,
                  "resolved_instance_option.instance");
    if (typeOption && (!runs.count(option.run) ||
                       !(runFlags.at(option.run) & RunContainsFunctional)))
      return fail(Status::InvalidReference, "resolved_instance_option.run");
    const bool group = option.ownerKind == InstanceOwner::Group;
    bool itemIsCross = false;
    if (!group && option.ownerKind != InstanceOwner::Item)
      return fail(Status::InvalidDatabase, "resolved_instance_option.owner");
    if (typeOption && group) {
      if (!functionalTypesByID.count(option.owner))
        return fail(Status::InvalidReference, "resolved_instance_option.owner");
    } else if (!typeOption && group) {
      if (option.owner != 0)
        return fail(Status::InvalidDatabase, "resolved_instance_option.owner");
    } else {
      const auto *item = lookupRecord(functionalItemsByID, option.owner);
      if (!item || (!typeOption && item->type != instance->second->type))
        return fail(Status::InvalidReference, "resolved_instance_option.owner");
      itemIsCross = item->kind == FunctionalItemKind::Cross;
    }
    const bool comment = option.option == InstanceOption::Comment;
    const bool mergeInstances = option.option == InstanceOption::MergeInstances;
    const bool distributeFirst =
        option.option == InstanceOption::DistributeFirst;
    const bool crossNumPrintMissing =
        option.option == InstanceOption::CrossNumPrintMissing;
    const bool allowed =
        option.option == InstanceOption::Weight ||
        option.option == InstanceOption::Goal || comment ||
        (!typeOption && option.option == InstanceOption::AtLeast) ||
        (!typeOption && crossNumPrintMissing && (group || itemIsCross)) ||
        (typeOption && group && (mergeInstances || distributeFirst));
    if (!allowed)
      return fail(Status::InvalidDatabase, "resolved_instance_option.option");
    if ((comment && option.valueKind != InstanceValue::String) ||
        (!comment && option.valueKind != InstanceValue::Unsigned) ||
        !text(option.stringValue) ||
        (!comment && !option.stringValue.empty()) ||
        (comment && option.value != 0) ||
        (option.option == InstanceOption::Goal && option.value > 100) ||
        (option.option == InstanceOption::Weight &&
         option.value > UINT32_MAX) ||
        (crossNumPrintMissing && option.value > INT32_MAX) ||
        ((mergeInstances || distributeFirst) && option.value > 1))
      return fail(Status::InvalidDatabase, "resolved_instance_option.value");
  }
  if (!std::is_sorted(
          db.resolvedInstanceOptions.begin(), db.resolvedInstanceOptions.end(),
          [](const auto &a, const auto &b) {
            return std::tie(a.run, a.instance, a.ownerKind, a.owner, a.option) <
                   std::tie(b.run, b.instance, b.ownerKind, b.owner, b.option);
          }))
    return fail(Status::UnsortedOrDuplicate, "resolved_instance_option_order");
  for (size_t index = 1; index < db.resolvedInstanceOptions.size(); ++index) {
    const auto &a = db.resolvedInstanceOptions[index - 1];
    const auto &b = db.resolvedInstanceOptions[index];
    if (std::tie(a.run, a.instance, a.ownerKind, a.owner, a.option) ==
        std::tie(b.run, b.instance, b.ownerKind, b.owner, b.option))
      return fail(Status::UnsortedOrDuplicate,
                  "resolved_instance_option_duplicate");
  }
  return Status::Ok;
}

Status DatabaseValidator::checkResolvedItemsAndBins() {
  IndexSet<std::tuple<uint64_t, Digest, uint64_t>> resolvedItemLogicalKeys;
  for (const auto &item : db.resolvedFunctionalItems) {
    const FunctionalItem *templateItem = findItem(item.templateItem);
    uint32_t kind = static_cast<uint32_t>(item.kind);
    if (!hasConfiguration(item.type, item.configuration) || !item.id ||
        !templateItem || templateItem->type != item.type ||
        templateItem->kind != item.kind ||
        item.ordinal != templateItem->ordinal || !text(item.name) ||
        !text(item.hierarchy) || item.hierarchy.empty() || item.goal > 100 ||
        (item.flags & ~FunctionalItemNonAggregating) != 0 ||
        kind < static_cast<uint32_t>(FunctionalItemKind::Coverpoint) ||
        kind > static_cast<uint32_t>(FunctionalItemKind::Cross) ||
        !resolvedItems
             .emplace(std::make_tuple(item.type, item.configuration, item.id),
                      &item)
             .second ||
        !resolvedItemLogicalKeys
             .emplace(item.type, item.configuration, item.templateItem)
             .second)
      return fail(Status::InvalidReference, "resolved_functional_item");
  }
  if (!std::is_sorted(db.resolvedFunctionalItems.begin(),
                      db.resolvedFunctionalItems.end(),
                      [](const auto &a, const auto &b) {
                        return std::tie(a.type, a.configuration, a.id) <
                               std::tie(b.type, b.configuration, b.id);
                      }))
    return fail(Status::UnsortedOrDuplicate, "resolved_functional_item_order");
  for (const auto &configuration : db.functionalConfigurations)
    for (const auto &item : db.functionalItems)
      if (item.type == configuration.type &&
          !resolvedItemLogicalKeys.count(
              {configuration.type, configuration.configuration, item.id}))
        return fail(Status::InvalidReference,
                    "resolved_functional_item.completeness");

  IndexSet<std::tuple<uint64_t, Digest, uint64_t, uint64_t, uint32_t>>
      resolvedBinLogicalKeys;
  for (const auto &bin : db.resolvedFunctionalBins) {
    auto owner = resolvedItems.find({bin.type, bin.configuration, bin.item});
    const FunctionalBin *templateBin =
        bin.templateBin ? findBin(bin.templateBin) : nullptr;
    uint32_t kind = static_cast<uint32_t>(bin.kind);
    if (!hasConfiguration(bin.type, bin.configuration) || !bin.id ||
        owner == resolvedItems.end() || !text(bin.name) ||
        !text(bin.hierarchy) || bin.hierarchy.empty() ||
        (bin.templateBin &&
         (!templateBin || templateBin->item != owner->second->templateItem ||
          templateBin->kind != bin.kind ||
          (bin.flags & ~FunctionalBinEmpty) != templateBin->flags)) ||
        (!bin.templateBin &&
         (bin.kind != FunctionalBinKind::State ||
          (bin.flags & ~FunctionalBinEmpty) != FunctionalBinAutomatic)) ||
        ((bin.kind == FunctionalBinKind::Cross) !=
         (owner->second->kind == FunctionalItemKind::Cross)) ||
        kind < static_cast<uint32_t>(FunctionalBinKind::State) ||
        kind > static_cast<uint32_t>(FunctionalBinKind::Cross) ||
        (bin.flags &
         ~(FunctionalBinDefault | FunctionalBinDefaultSequence |
           FunctionalBinIgnore | FunctionalBinIllegal | FunctionalBinWildcard |
           FunctionalBinAutomatic | FunctionalBinEmpty)) != 0 ||
        ((bin.flags & FunctionalBinIgnore) &&
         (bin.flags & FunctionalBinIllegal)) ||
        ((bin.flags & FunctionalBinDefault) &&
         bin.kind != FunctionalBinKind::State) ||
        ((bin.flags & FunctionalBinDefaultSequence) &&
         bin.kind != FunctionalBinKind::Transition) ||
        ((bin.flags & FunctionalBinDefault) &&
         (bin.flags & FunctionalBinDefaultSequence)) ||
        ((bin.flags & FunctionalBinWildcard) &&
         bin.kind == FunctionalBinKind::Cross) ||
        ((bin.flags & FunctionalBinDefaultSequence) &&
         bin.flags != FunctionalBinDefaultSequence) ||
        ((bin.flags & FunctionalBinDefault) &&
         (bin.flags & FunctionalBinIgnore)) ||
        ((bin.flags & FunctionalBinAutomatic) &&
         (bin.kind != FunctionalBinKind::State ||
          (bin.flags & (FunctionalBinDefault | FunctionalBinDefaultSequence |
                        FunctionalBinIgnore | FunctionalBinIllegal |
                        FunctionalBinWildcard)))) ||
        !resolvedBins
             .emplace(std::make_tuple(bin.type, bin.configuration, bin.id),
                      &bin)
             .second ||
        !resolvedBinLogicalKeys
             .emplace(bin.type, bin.configuration, bin.templateBin,
                      owner == resolvedItems.end()
                          ? uint64_t{0}
                          : owner->second->templateItem,
                      bin.expansionOrdinal)
             .second)
      return fail(Status::InvalidReference, "resolved_functional_bin");
  }
  if (!std::is_sorted(
          db.resolvedFunctionalBins.begin(), db.resolvedFunctionalBins.end(),
          [&](const auto &a, const auto &b) {
            auto key = [&](const auto &bin) {
              auto owner =
                  resolvedItems.find({bin.type, bin.configuration, bin.item});
              const FunctionalBin *templateBin =
                  bin.templateBin ? findBin(bin.templateBin) : nullptr;
              return std::make_tuple(
                  bin.type, bin.configuration,
                  bin.kind == FunctionalBinKind::Cross,
                  owner == resolvedItems.end() ? UINT32_MAX
                                               : owner->second->ordinal,
                  templateBin ? templateBin->ordinal : UINT32_MAX,
                  bin.templateBin, bin.expansionOrdinal);
            };
            return key(a) < key(b);
          }))
    return fail(Status::UnsortedOrDuplicate, "resolved_functional_bin_order");
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>, IndexSet<uint32_t>>
      resolvedBinOrdinals;
  for (const auto &bin : db.resolvedFunctionalBins)
    if (!resolvedBinOrdinals[{bin.type, bin.configuration, bin.item}]
             .insert(bin.ordinal)
             .second)
      return fail(Status::UnsortedOrDuplicate,
                  "resolved_functional_bin.ordinal");
  for (const auto &[key, ordinals] : resolvedBinOrdinals)
    if (!ordinals.empty() &&
        (ordinals.size() != uint64_t(*ordinals.rbegin()) + 1))
      return fail(Status::InvalidReference,
                  "resolved_functional_bin.ordinal_order");
  return Status::Ok;
}

uint64_t DatabaseValidator::effectiveUnsignedOption(
    uint64_t type, const Digest &configuration, uint64_t item,
    FunctionalConfigurationOptionKind option, uint64_t fallback) {
  auto valueFor = [&](FunctionalConfigurationOptionOwnerKind ownerKind,
                      uint64_t owner) -> const FunctionalConfigurationOption * {
    return lookupRecord(configurationOptionsByKey,
                        std::make_tuple(type, configuration, ownerKind, owner,
                                        FunctionalOptionScopeKind::Instance,
                                        option));
  };
  if (const auto *itemValue =
          valueFor(FunctionalConfigurationOptionOwnerKind::Item, item))
    return itemValue->value;
  if (option == FunctionalConfigurationOptionKind::AtLeast ||
      option == FunctionalConfigurationOptionKind::AutoBinMax)
    if (const auto *groupValue =
            valueFor(FunctionalConfigurationOptionOwnerKind::Group, type))
      return groupValue->value;
  return fallback;
}

Status DatabaseValidator::checkConfigurationOptions() {
  auto optionAllowed = [](FunctionalConfigurationOptionKind option,
                          FunctionalOptionScopeKind scope, bool group,
                          FunctionalItemKind itemKind, uint32_t language) {
    bool typeScope = scope == FunctionalOptionScopeKind::Type;
    switch (option) {
    case FunctionalConfigurationOptionKind::Name:
      return false;
    case FunctionalConfigurationOptionKind::PerInstance:
    case FunctionalConfigurationOptionKind::GetInstCoverage:
      return !typeScope && group;
    case FunctionalConfigurationOptionKind::Strobe:
    case FunctionalConfigurationOptionKind::MergeInstances:
    case FunctionalConfigurationOptionKind::DistributeFirst:
      return typeScope && group;
    case FunctionalConfigurationOptionKind::Weight:
    case FunctionalConfigurationOptionKind::Goal:
    case FunctionalConfigurationOptionKind::Comment:
      return true;
    case FunctionalConfigurationOptionKind::AtLeast:
      return !typeScope;
    case FunctionalConfigurationOptionKind::AutoBinMax:
    case FunctionalConfigurationOptionKind::DetectOverlap:
      return !typeScope &&
             (group || itemKind == FunctionalItemKind::Coverpoint);
    case FunctionalConfigurationOptionKind::CrossNumPrintMissing:
      return !typeScope && (group || itemKind == FunctionalItemKind::Cross);
    case FunctionalConfigurationOptionKind::RealInterval:
      return language >= 2023 && typeScope &&
             (group || itemKind == FunctionalItemKind::Coverpoint);
    case FunctionalConfigurationOptionKind::CrossRetainAutoBins:
      return language >= 2023 && !typeScope &&
             (group || itemKind == FunctionalItemKind::Cross);
    }
    return false;
  };
  auto optionValueKind = [](FunctionalConfigurationOptionKind option) {
    switch (option) {
    case FunctionalConfigurationOptionKind::Name:
    case FunctionalConfigurationOptionKind::Comment:
      return FunctionalConfigurationValueKind::String;
    case FunctionalConfigurationOptionKind::DetectOverlap:
    case FunctionalConfigurationOptionKind::PerInstance:
    case FunctionalConfigurationOptionKind::MergeInstances:
    case FunctionalConfigurationOptionKind::GetInstCoverage:
    case FunctionalConfigurationOptionKind::DistributeFirst:
    case FunctionalConfigurationOptionKind::Strobe:
    case FunctionalConfigurationOptionKind::CrossRetainAutoBins:
      return FunctionalConfigurationValueKind::Boolean;
    case FunctionalConfigurationOptionKind::RealInterval:
      return FunctionalConfigurationValueKind::RealBits;
    default:
      return FunctionalConfigurationValueKind::Unsigned;
    }
  };
  IndexSet<std::tuple<uint64_t, Digest, uint32_t, uint64_t, uint32_t, uint32_t>>
      configurationOptionKeys;
  for (const auto &option : db.functionalConfigurationOptions) {
    bool group =
        option.ownerKind == FunctionalConfigurationOptionOwnerKind::Group;
    auto item =
        resolvedItems.find({option.type, option.configuration, option.owner});
    const FunctionalType *type = findFunctionalType(option.type);
    FunctionalItemKind itemKind = item == resolvedItems.end()
                                      ? FunctionalItemKind::Coverpoint
                                      : item->second->kind;
    bool ownerValid =
        group ? option.owner == option.type : item != resolvedItems.end();
    bool stringKind =
        option.valueKind == FunctionalConfigurationValueKind::String;
    if (!hasConfiguration(option.type, option.configuration) || !type ||
        !ownerValid ||
        !enumBetween(option.ownerKind,
                     FunctionalConfigurationOptionOwnerKind::Group,
                     FunctionalConfigurationOptionOwnerKind::Item) ||
        !enumBetween(option.scope, FunctionalOptionScopeKind::Instance,
                     FunctionalOptionScopeKind::Type) ||
        !enumBetween(option.option, FunctionalConfigurationOptionKind::Goal,
                     FunctionalConfigurationOptionKind::CrossRetainAutoBins) ||
        !enumBetween(option.valueKind,
                     FunctionalConfigurationValueKind::Unsigned,
                     FunctionalConfigurationValueKind::RealBits) ||
        !optionAllowed(option.option, option.scope, group, itemKind,
                       type->languageVersion) ||
        option.valueKind != optionValueKind(option.option) ||
        !text(option.stringValue) ||
        (!stringKind && !option.stringValue.empty()) ||
        (stringKind && option.value) ||
        (option.valueKind == FunctionalConfigurationValueKind::Boolean &&
         option.value > 1) ||
        (option.valueKind == FunctionalConfigurationValueKind::RealBits &&
         (!std::isfinite(decodeReal(option.value)) ||
          decodeReal(option.value) <= 0.0)) ||
        (option.option == FunctionalConfigurationOptionKind::Goal &&
         option.value > 100) ||
        (option.option == FunctionalConfigurationOptionKind::Weight &&
         option.value > UINT32_MAX) ||
        (option.option ==
             FunctionalConfigurationOptionKind::CrossNumPrintMissing &&
         option.value > INT32_MAX) ||
        option.flags != 0 ||
        !configurationOptionKeys
             .emplace(option.type, option.configuration,
                      static_cast<uint32_t>(option.ownerKind), option.owner,
                      static_cast<uint32_t>(option.scope),
                      static_cast<uint32_t>(option.option))
             .second)
      return fail(Status::InvalidReference, "functional_configuration_option");
  }
  if (!std::is_sorted(db.functionalConfigurationOptions.begin(),
                      db.functionalConfigurationOptions.end(),
                      [](const auto &a, const auto &b) {
                        return std::tie(a.type, a.configuration, a.ownerKind,
                                        a.owner, a.scope, a.option) <
                               std::tie(b.type, b.configuration, b.ownerKind,
                                        b.owner, b.scope, b.option);
                      }))
    return fail(Status::UnsortedOrDuplicate,
                "functional_configuration_option_order");
  for (const auto &configuration : db.functionalConfigurations)
    for (const auto &plan : lookupRows(optionPlansByType, configuration.type)) {
      if (plan.option == FunctionalConfigurationOptionKind::Name)
        continue;
      const FunctionalItem *templateOwner =
          plan.ownerKind == FunctionalConfigurationOptionOwnerKind::Item
              ? findItem(plan.owner)
              : nullptr;
      uint64_t owner = configuration.type;
      if (templateOwner) {
        if (templateOwner->type != configuration.type)
          continue;
        const auto *resolvedOwner = lookupRecord(
            resolvedItemsByTemplate,
            std::make_tuple(configuration.type, configuration.configuration,
                            plan.owner));
        if (!resolvedOwner)
          return fail(Status::InvalidReference,
                      "functional_configuration_option.owner");
        owner = resolvedOwner->id;
      } else if (plan.owner != configuration.type) {
        continue;
      }
      if (!configurationOptionKeys.count(
              {configuration.type, configuration.configuration,
               static_cast<uint32_t>(plan.ownerKind), owner,
               static_cast<uint32_t>(plan.scope),
               static_cast<uint32_t>(plan.option)}))
        return fail(Status::InvalidReference,
                    "functional_configuration_option.completeness");
    }
  using TypeOptionValue =
      std::tuple<FunctionalConfigurationValueKind, uint64_t, std::string>;
  using TypeOptionKey = std::tuple<FunctionalConfigurationOptionOwnerKind,
                                   uint64_t, FunctionalConfigurationOptionKind>;
  IndexMap<uint64_t, size_t> typeConfigurationCounts;
  for (const auto &configuration : db.functionalConfigurations)
    ++typeConfigurationCounts[configuration.type];
  IndexMap<std::pair<uint64_t, TypeOptionKey>,
           std::pair<TypeOptionValue, size_t>>
      typeProfiles;
  for (const auto &option : db.functionalConfigurationOptions) {
    // Unlike scoring options, distribute_first is captured by each constructor
    // (19.5.1.1) and may change procedurally between constructions (19.7.1).
    if (option.scope != FunctionalOptionScopeKind::Type ||
        option.option == FunctionalConfigurationOptionKind::DistributeFirst)
      continue;
    uint64_t templateOwner = option.type;
    if (option.ownerKind == FunctionalConfigurationOptionOwnerKind::Item) {
      auto owner =
          resolvedItems.find({option.type, option.configuration, option.owner});
      if (owner == resolvedItems.end())
        return fail(Status::InvalidReference,
                    "functional_configuration_option.type_owner");
      templateOwner = owner->second->templateItem;
    }
    TypeOptionKey optionKey{option.ownerKind, templateOwner, option.option};
    TypeOptionValue value{option.valueKind, option.value, option.stringValue};
    auto [profile, inserted] =
        typeProfiles.try_emplace(std::make_pair(option.type, optionKey),
                                 std::make_pair(value, size_t{0}));
    if (!inserted && profile->second.first != value)
      return fail(Status::InvalidReference,
                  "functional_configuration_option.type_consistency");
    ++profile->second.second;
  }
  // IEEE 19.7.1 type options have one static profile, including defaults for
  // omitted rows. Counting explicit values avoids a configurations x options
  // product when the wire representation is sparse.
  for (const auto &[key, profile] : typeProfiles) {
    const auto option = std::get<2>(key.second);
    TypeOptionValue fallback{optionValueKind(option), 0, {}};
    if (option == FunctionalConfigurationOptionKind::Goal)
      std::get<1>(fallback) = 100;
    else if (option == FunctionalConfigurationOptionKind::Weight)
      std::get<1>(fallback) = 1;
    if (profile.first != fallback &&
        profile.second != typeConfigurationCounts.at(key.first))
      return fail(Status::InvalidReference,
                  "functional_configuration_option.type_consistency");
  }
  for (const auto &option : db.functionalConfigurationOptions) {
    if (option.ownerKind != FunctionalConfigurationOptionOwnerKind::Item)
      continue;
    auto item =
        resolvedItems.find({option.type, option.configuration, option.owner});
    if (item == resolvedItems.end())
      continue;
    if (option.scope == FunctionalOptionScopeKind::Instance &&
        ((option.option == FunctionalConfigurationOptionKind::Goal &&
          item->second->goal != option.value) ||
         (option.option == FunctionalConfigurationOptionKind::Weight &&
          item->second->weight != option.value)))
      return fail(Status::InvalidReference,
                  "functional_configuration_option.item_value");
    if (option.scope == FunctionalOptionScopeKind::Instance &&
        option.option == FunctionalConfigurationOptionKind::AtLeast)
      for (const auto &bin :
           lookupRows(resolvedBinsByItem,
                      std::make_tuple(option.type, option.configuration,
                                      option.owner)))
        if (bin.type == option.type &&
            bin.configuration == option.configuration &&
            bin.item == option.owner && bin.atLeast != option.value)
          return fail(Status::InvalidReference,
                      "functional_configuration_option.bin_value");
  }
  for (const auto &item : db.resolvedFunctionalItems) {
    if (item.goal != effectiveUnsignedOption(
                         item.type, item.configuration, item.id,
                         FunctionalConfigurationOptionKind::Goal, 100) ||
        item.weight != effectiveUnsignedOption(
                           item.type, item.configuration, item.id,
                           FunctionalConfigurationOptionKind::Weight, 1))
      return fail(Status::InvalidReference,
                  "functional_configuration_option.item_effective");
  }
  for (const auto &bin : db.resolvedFunctionalBins)
    if (bin.atLeast !=
        effectiveUnsignedOption(bin.type, bin.configuration, bin.item,
                                FunctionalConfigurationOptionKind::AtLeast, 1))
      return fail(Status::InvalidReference,
                  "functional_configuration_option.bin_effective");
  return Status::Ok;
}

Status DatabaseValidator::checkResolvedValueSets() {
  IndexSet<std::tuple<uint64_t, Digest, uint32_t, uint64_t, uint32_t, uint32_t,
                      uint64_t>>
      resolvedValueSetLogicalKeys;

  size_t resolvedAtomCursor = 0;
  size_t resolvedLimbCursor = 0;
  for (const auto &set : db.resolvedFunctionalValueSets) {
    auto owner = resolvedItems.find({set.type, set.configuration, set.item});
    const FunctionalType *resolvedType = findFunctionalType(set.type);
    const FunctionalValueSet *templateSet = findValueSet(set.templateValueSet);
    uint32_t kind = static_cast<uint32_t>(set.kind);
    auto ownerBin =
        resolvedBins.find({set.type, set.configuration, set.ownerBin});
    auto ownerSelector = nodesByID.find(set.ownerSelector);
    bool stateRole = set.role == ResolvedFunctionalValueSetRole::StateBin;
    bool transitionRole =
        set.role == ResolvedFunctionalValueSetRole::TransitionStep;
    bool selectorRole =
        set.role == ResolvedFunctionalValueSetRole::SelectorIntersection;
    bool tupleRole = set.role == ResolvedFunctionalValueSetRole::TupleComponent;
    bool predicateRole =
        set.role == ResolvedFunctionalValueSetRole::PredicateValue;
    auto predicate =
        predicateValues.find({set.ownerSelector, set.ownerOrdinal});
    bool matchesRole = set.role == ResolvedFunctionalValueSetRole::MatchesCount;
    const auto *matches =
        ownerSelector == nodesByID.end()
            ? nullptr
            : findExpression(ownerSelector->second->matchesExpression);
    bool ownerValid =
        ((stateRole || transitionRole) && set.ownerBin && !set.ownerSelector &&
         ownerBin != resolvedBins.end() &&
         ((stateRole && ownerBin->second->kind == FunctionalBinKind::State) ||
          (transitionRole &&
           ownerBin->second->kind == FunctionalBinKind::Transition))) ||
        ((selectorRole || tupleRole || predicateRole || matchesRole) &&
         !set.ownerBin && set.ownerSelector &&
         ownerSelector != nodesByID.end());
    bool templateRequired =
        transitionRole || selectorRole ||
        (stateRole && ownerBin != resolvedBins.end() &&
         !(ownerBin->second->flags &
           (FunctionalBinAutomatic | FunctionalBinDefault)));
    if (!hasConfiguration(set.type, set.configuration) || !set.id ||
        owner == resolvedItems.end() ||
        (owner->second->kind != ((predicateRole || matchesRole)
                                     ? FunctionalItemKind::Cross
                                     : FunctionalItemKind::Coverpoint)) ||
        !ownerValid ||
        (!stateRole && !transitionRole && !selectorRole && !tupleRole &&
         !predicateRole && !matchesRole) ||
        (predicateRole &&
         (set.templateValueSet || set.ownerSubordinal || set.atomCount != 1 ||
          set.kind != FunctionalValueSetKind::Integral ||
          predicate == predicateValues.end() ||
          predicate->second->bitWidth != set.bitWidth ||
          predicate->second->signedness != set.signedness ||
          ownerSelector->second->cross != owner->second->templateItem)) ||
        (matchesRole &&
         (set.templateValueSet || set.ownerOrdinal || set.ownerSubordinal ||
          set.atomCount != 1 || set.bitWidth <= 64 ||
          set.kind != FunctionalValueSetKind::Integral || !matches ||
          matches->bitWidth != set.bitWidth ||
          matches->signedness != set.signedness ||
          ownerSelector->second->cross != owner->second->templateItem ||
          ownerSelector->second->matchesPolicy != CrossMatchesPolicy::Count)) ||
        (templateRequired && !templateSet) ||
        (templateSet && (templateSet->item != owner->second->templateItem ||
                         set.kind != templateSet->kind ||
                         set.bitWidth != templateSet->bitWidth ||
                         set.signedness != templateSet->signedness)) ||
        (stateRole && set.ownerSubordinal != 0) ||
        (stateRole && ownerBin != resolvedBins.end() &&
         set.ownerOrdinal != ownerBin->second->expansionOrdinal) ||
        (selectorRole && (set.ownerOrdinal || set.ownerSubordinal)) ||
        (selectorRole && ownerSelector != nodesByID.end() &&
         (ownerSelector->second->target != owner->second->templateItem ||
          ownerSelector->second->valueSet != set.templateValueSet)) ||
        !knownValueSetKind(kind) || set.flags != 0 ||
        (set.kind == FunctionalValueSetKind::Real &&
         (!resolvedType || resolvedType->languageVersion < 2023)) ||
        (set.kind == FunctionalValueSetKind::Integral &&
         (!set.bitWidth || (set.signedness != CoverageSignedness::Unsigned &&
                            set.signedness != CoverageSignedness::Signed))) ||
        (set.kind == FunctionalValueSetKind::Real &&
         (set.bitWidth != 64 ||
          set.signedness != CoverageSignedness::NotApplicable)) ||
        set.firstAtom != resolvedAtomCursor ||
        !checkedRange(set.firstAtom, set.atomCount,
                      db.resolvedFunctionalValueAtoms.size()) ||
        !resolvedValueSets
             .emplace(std::make_tuple(set.type, set.configuration, set.id),
                      &set)
             .second ||
        !resolvedValueSetLogicalKeys
             .emplace(
                 set.type, set.configuration, static_cast<uint32_t>(set.role),
                 set.ownerBin ? set.ownerBin : set.ownerSelector,
                 set.ownerOrdinal, set.ownerSubordinal, set.templateValueSet)
             .second)
      return fail(Status::InvalidReference, "resolved_functional_value_set");
    if (predicateRole)
      resolvedPredicateValues.emplace(
          std::make_tuple(set.type, set.configuration, set.ownerSelector,
                          set.ownerOrdinal),
          &set);
    if (matchesRole)
      resolvedMatchesValues.emplace(
          std::make_tuple(set.type, set.configuration, set.ownerSelector),
          &set);
    bool hasHighCountLimb = false;
    for (uint32_t atomIndex = 0; atomIndex != set.atomCount; ++atomIndex) {
      const ResolvedFunctionalValueAtom &atom =
          db.resolvedFunctionalValueAtoms[set.firstAtom + atomIndex];
      if ((predicateRole || matchesRole) &&
          atom.kind != FunctionalValueAtomKind::IntegralValue)
        return fail(Status::InvalidReference, "cross_predicate_value");
      bool integralAtom = atom.kind == FunctionalValueAtomKind::IntegralValue ||
                          atom.kind == FunctionalValueAtomKind::IntegralRange;
      const uint32_t unboundedFlags =
          atom.flags & (FunctionalValueAtomLowerUnbounded |
                        FunctionalValueAtomUpperUnbounded);
      const uint64_t expectedLimbs =
          (uint64_t{set.bitWidth} + uint64_t{63}) / uint64_t{64};
      if (atom.valueSet != set.id || atom.ordinal != atomIndex ||
          !knownValueAtomKind(static_cast<uint32_t>(atom.kind)) ||
          (atom.flags & ~(FunctionalValueAtomLowerInclusive |
                          FunctionalValueAtomUpperInclusive |
                          FunctionalValueAtomLowerUnbounded |
                          FunctionalValueAtomUpperUnbounded |
                          FunctionalValueAtomRealRange)) != 0 ||
          unboundedFlags == (FunctionalValueAtomLowerUnbounded |
                             FunctionalValueAtomUpperUnbounded) ||
          ((unboundedFlags & FunctionalValueAtomLowerUnbounded) &&
           !(atom.flags & FunctionalValueAtomLowerInclusive)) ||
          ((unboundedFlags & FunctionalValueAtomUpperUnbounded) &&
           !(atom.flags & FunctionalValueAtomUpperInclusive)) ||
          atom.firstLimb != resolvedLimbCursor ||
          !checkedRange(atom.firstLimb, atom.limbCount,
                        db.resolvedFunctionalValueLimbs.size()) ||
          (integralAtom != (set.kind == FunctionalValueSetKind::Integral)) ||
          (integralAtom && atom.flags != (FunctionalValueAtomLowerInclusive |
                                          FunctionalValueAtomUpperInclusive)) ||
          ((atom.flags & FunctionalValueAtomRealRange) && integralAtom) ||
          (integralAtom && (atom.realLowBits || atom.realHighBits ||
                            uint64_t{atom.limbCount} != expectedLimbs)) ||
          (!integralAtom && atom.limbCount != 0) ||
          (!integralAtom && !(atom.flags & FunctionalValueAtomRealRange) &&
           (unboundedFlags ||
            decodeReal(atom.realLowBits) != decodeReal(atom.realHighBits))) ||
          (!integralAtom &&
           (((unboundedFlags & FunctionalValueAtomLowerUnbounded) &&
             atom.realLowBits) ||
            ((unboundedFlags & FunctionalValueAtomUpperUnbounded) &&
             atom.realHighBits))))
        return fail(Status::InvalidReference, "resolved_functional_value_atom");
      for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex) {
        const ResolvedFunctionalValueLimb &limb =
            db.resolvedFunctionalValueLimbs[atom.firstLimb + limbIndex];
        if (limb.wildcardMask)
          resolvedWildcardValueSets.emplace(set.type, set.configuration,
                                            set.id);
        bool wildcardOwner = (stateRole || transitionRole) &&
                             ownerBin != resolvedBins.end() &&
                             (ownerBin->second->flags & FunctionalBinWildcard);
        if (limb.valueSet != set.id || limb.atomOrdinal != atomIndex ||
            limb.ordinal != limbIndex ||
            (wildcardOwner && (limb.wildcardMask != limb.lowBval ||
                               limb.wildcardMask != limb.highBval ||
                               (limb.lowAval & limb.wildcardMask) ||
                               (limb.highAval & limb.wildcardMask))) ||
            ((selectorRole || tupleRole || predicateRole || matchesRole) &&
             limb.wildcardMask) ||
            (stateRole && ownerBin != resolvedBins.end() &&
             (ownerBin->second->flags & FunctionalBinAutomatic) &&
             (limb.lowBval || limb.highBval || limb.wildcardMask)))
          return fail(Status::InvalidReference,
                      "resolved_functional_value_limb");
        if (matchesRole) {
          if (limb.lowBval || limb.highBval ||
              (limbIndex + 1 == atom.limbCount &&
               set.signedness == CoverageSignedness::Signed &&
               ((limb.lowAval >> ((set.bitWidth - 1) % 64)) & 1)))
            return fail(Status::InvalidReference,
                        "resolved_cross_matches_value");
          hasHighCountLimb |= limbIndex != 0 && limb.lowAval != 0;
        }
        if (atom.kind == FunctionalValueAtomKind::IntegralValue &&
            (limb.lowAval != limb.highAval || limb.lowBval != limb.highBval))
          return fail(Status::InvalidReference,
                      "resolved_functional_value_limb.scalar_range");
        if (limbIndex + 1 == atom.limbCount && set.bitWidth % 64) {
          uint64_t valid = (uint64_t{1} << (set.bitWidth % 64)) - 1;
          if (((limb.lowAval | limb.lowBval | limb.highAval | limb.highBval |
                limb.wildcardMask) &
               ~valid) != 0)
            return fail(Status::InvalidReference,
                        "resolved_functional_value_limb.unused_bits");
        }
      }
      if (atom.kind == FunctionalValueAtomKind::IntegralRange) {
        bool knownRange = true;
        for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex) {
          const auto &limb =
              db.resolvedFunctionalValueLimbs[atom.firstLimb + limbIndex];
          knownRange &=
              limb.lowBval == 0 && limb.highBval == 0 && limb.wildcardMask == 0;
        }
        if (!knownRange || !integralRangeOrdered(
                               db.resolvedFunctionalValueLimbs, atom.firstLimb,
                               atom.limbCount, set.bitWidth, set.signedness))
          return fail(Status::InvalidReference,
                      "resolved_functional_value_atom.range");
      }
      if (!integralAtom) {
        double low = decodeReal(atom.realLowBits);
        double high = decodeReal(atom.realHighBits);
        const bool lowerUnbounded =
            atom.flags & FunctionalValueAtomLowerUnbounded;
        const bool upperUnbounded =
            atom.flags & FunctionalValueAtomUpperUnbounded;
        if ((!lowerUnbounded && !std::isfinite(low)) ||
            (!upperUnbounded && !std::isfinite(high)) ||
            (!lowerUnbounded && !upperUnbounded &&
             (low > high ||
              (low == high && (atom.flags & ~FunctionalValueAtomRealRange) !=
                                  (FunctionalValueAtomLowerInclusive |
                                   FunctionalValueAtomUpperInclusive)))))
          return fail(Status::InvalidReference,
                      "resolved_functional_value_atom.real");
      }
      resolvedLimbCursor += atom.limbCount;
    }
    if (matchesRole && !hasHighCountLimb)
      return fail(Status::InvalidReference, "resolved_cross_matches_value");
    resolvedAtomCursor += set.atomCount;
  }
  auto resolvedValueSetOrderKey = [&](const ResolvedFunctionalValueSet &set) {
    auto item = resolvedItems.find({set.type, set.configuration, set.item});
    auto bin = resolvedBins.find({set.type, set.configuration, set.ownerBin});
    const FunctionalBin *templateBin =
        bin == resolvedBins.end() ? nullptr : findBin(bin->second->templateBin);
    return std::make_tuple(
        set.type, set.configuration, set.templateValueSet,
        static_cast<uint32_t>(set.role),
        item == resolvedItems.end() ? uint64_t{0} : item->second->templateItem,
        templateBin ? templateBin->id : uint64_t{0},
        bin == resolvedBins.end() ? uint32_t{0} : bin->second->expansionOrdinal,
        set.ownerSelector, set.ownerOrdinal, set.ownerSubordinal);
  };
  if (resolvedAtomCursor != db.resolvedFunctionalValueAtoms.size() ||
      resolvedLimbCursor != db.resolvedFunctionalValueLimbs.size() ||
      !std::is_sorted(db.resolvedFunctionalValueSets.begin(),
                      db.resolvedFunctionalValueSets.end(),
                      [&](const auto &a, const auto &b) {
                        return resolvedValueSetOrderKey(a) <
                               resolvedValueSetOrderKey(b);
                      }))
    return fail(Status::InvalidReference, "resolved_functional_value_ranges");

  for (const auto &[key, item] : resolvedItems)
    if (findItem(item->id))
      return fail(Status::InvalidReference,
                  "resolved_functional_item.id_namespace");
  for (const auto &[key, bin] : resolvedBins)
    if (findBin(bin->id))
      return fail(Status::InvalidReference,
                  "resolved_functional_bin.id_namespace");
  for (const auto &[key, set] : resolvedValueSets)
    if (findValueSet(set->id))
      return fail(Status::InvalidReference,
                  "resolved_functional_value_set.id_namespace");
  return Status::Ok;
}

Status DatabaseValidator::checkResolvedBinPlans() {
  for (const auto &plan : db.resolvedFunctionalBinPlans) {
    auto bin = resolvedBins.find({plan.type, plan.configuration, plan.bin});
    const FunctionalBinPlan *templatePlan = nullptr;
    if (bin != resolvedBins.end() && bin->second->templateBin &&
        binPlans.count(bin->second->templateBin))
      templatePlan = binPlans.at(bin->second->templateBin);
    auto valueSet =
        resolvedValueSets.find({plan.type, plan.configuration, plan.valueSet});
    bool state = bin != resolvedBins.end() &&
                 bin->second->kind == FunctionalBinKind::State;
    bool transition = bin != resolvedBins.end() &&
                      bin->second->kind == FunctionalBinKind::Transition;
    bool generatedAutomatic = state && !bin->second->templateBin &&
                              (bin->second->flags & FunctionalBinAutomatic);
    bool scalar = plan.arrayMode == FunctionalBinArrayMode::Scalar;
    bool unsized = plan.arrayMode == FunctionalBinArrayMode::Unsized;
    bool fixed = plan.arrayMode == FunctionalBinArrayMode::Fixed;
    bool stateNeedsSet =
        state && (!(bin->second->flags & FunctionalBinDefault) || !scalar);
    bool wildcardEncodingValid = true;
    if (bin != resolvedBins.end() &&
        (bin->second->flags & FunctionalBinWildcard) &&
        valueSet != resolvedValueSets.end())
      for (uint32_t atomIndex = 0; atomIndex != valueSet->second->atomCount;
           ++atomIndex) {
        const auto &atom =
            db.resolvedFunctionalValueAtoms[valueSet->second->firstAtom +
                                            atomIndex];
        for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex) {
          const auto &limb =
              db.resolvedFunctionalValueLimbs[atom.firstLimb + limbIndex];
          wildcardEncodingValid &= limb.wildcardMask == limb.lowBval &&
                                   limb.wildcardMask == limb.highBval &&
                                   !(limb.lowAval & limb.wildcardMask) &&
                                   !(limb.highAval & limb.wildcardMask);
        }
      }
    if (!hasConfiguration(plan.type, plan.configuration) ||
        bin == resolvedBins.end() || (!state && !transition) ||
        (!templatePlan && !generatedAutomatic) ||
        (templatePlan &&
         (templatePlan->iffExpression != plan.iffExpression ||
          templatePlan->cardinalityExpression != plan.cardinalityExpression ||
          templatePlan->arrayMode != plan.arrayMode ||
          templatePlan->distribution != plan.distribution)) ||
        (generatedAutomatic &&
         (plan.iffExpression || plan.cardinalityExpression ||
          plan.arrayMode != FunctionalBinArrayMode::Fixed ||
          plan.distribution != FunctionalBinDistributionKind::Uniform)) ||
        (stateNeedsSet != (plan.valueSet != 0)) ||
        (plan.valueSet &&
         (valueSet == resolvedValueSets.end() ||
          valueSet->second->item != bin->second->item ||
          valueSet->second->templateValueSet !=
              (templatePlan ? templatePlan->valueSet : uint64_t{0}) ||
          valueSet->second->role != ResolvedFunctionalValueSetRole::StateBin ||
          valueSet->second->ownerBin != plan.bin ||
          (resolvedWildcardValueSets.count(
               {plan.type, plan.configuration, plan.valueSet}) &&
           !(bin->second->flags & FunctionalBinWildcard)))) ||
        (state && plan.valueSet && !valueSet->second->atomCount &&
         !(bin->second->flags & FunctionalBinEmpty)) ||
        !wildcardEncodingValid || (!scalar && !unsized && !fixed) ||
        (transition && fixed) ||
        (transition && (bin->second->flags & FunctionalBinDefaultSequence) &&
         !scalar) ||
        (scalar && plan.arrayCardinality) ||
        ((unsized || fixed) && !plan.arrayCardinality) || plan.flags != 0 ||
        !resolvedBinPlans
             .emplace(std::make_tuple(plan.type, plan.configuration, plan.bin),
                      &plan)
             .second)
      return fail(Status::InvalidReference, "resolved_functional_bin_plan");
    if (plan.valueSet)
      ++resolvedValueSetConsumers[{plan.type, plan.configuration,
                                   plan.valueSet}];
  }
  if (!std::is_sorted(db.resolvedFunctionalBinPlans.begin(),
                      db.resolvedFunctionalBinPlans.end(),
                      [](const auto &a, const auto &b) {
                        return std::tie(a.type, a.configuration, a.bin) <
                               std::tie(b.type, b.configuration, b.bin);
                      }))
    return fail(Status::UnsortedOrDuplicate,
                "resolved_functional_bin_plan_order");
  for (const auto &[key, bin] : resolvedBins)
    if ((bin->kind != FunctionalBinKind::Cross) !=
        (resolvedBinPlans.count(key) != 0))
      return fail(Status::InvalidReference,
                  "resolved_functional_bin_plan.completeness");
  return Status::Ok;
}

bool DatabaseValidator::resolvedSetIsConcreteSingleton(
    const ResolvedFunctionalValueSet &set) {
  if (set.atomCount != 1)
    return false;
  const auto &atom = db.resolvedFunctionalValueAtoms[set.firstAtom];
  if (set.kind == FunctionalValueSetKind::Real)
    return !(atom.flags & (FunctionalValueAtomLowerUnbounded |
                           FunctionalValueAtomUpperUnbounded)) &&
           decodeReal(atom.realLowBits) == decodeReal(atom.realHighBits);
  for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex) {
    const auto &limb =
        db.resolvedFunctionalValueLimbs[atom.firstLimb + limbIndex];
    if (limb.lowAval != limb.highAval || limb.lowBval != limb.highBval ||
        limb.wildcardMask)
      return false;
  }
  return true;
}

Status DatabaseValidator::checkResolvedBinGroups() {
  IndexSet<std::tuple<uint64_t, Digest, uint64_t>> groupedBins;
  IndexMap<std::pair<uint64_t, Digest>, uint32_t> groupBinCursors;
  IndexMap<std::pair<uint64_t, Digest>, uint32_t> nonCrossBinEnds;
  for (uint32_t index = 0; index != db.resolvedFunctionalBins.size(); ++index) {
    const auto &bin = db.resolvedFunctionalBins[index];
    auto key = std::make_pair(bin.type, bin.configuration);
    groupBinCursors.try_emplace(key, index);
    if (bin.kind != FunctionalBinKind::Cross)
      nonCrossBinEnds[key] = index + 1;
  }
  size_t binCursor = 0;
  for (const auto &configuration : db.functionalConfigurations) {
    const auto key =
        std::make_pair(configuration.type, configuration.configuration);
    while (binCursor != db.resolvedFunctionalBins.size() &&
           std::make_pair(db.resolvedFunctionalBins[binCursor].type,
                          db.resolvedFunctionalBins[binCursor].configuration) <
               key)
      ++binCursor;
    groupBinCursors.try_emplace(key, static_cast<uint32_t>(binCursor));
  }
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>, uint32_t>
      expectedResolvedBinOrdinal;
  std::optional<std::tuple<uint64_t, Digest, uint32_t, uint32_t, uint64_t>>
      previousBinGroupOrder;
  for (const auto &group : db.resolvedFunctionalBinGroups) {
    auto item =
        resolvedItems.find({group.type, group.configuration, group.item});
    const FunctionalBin *templateBin =
        group.templateBin ? findBin(group.templateBin) : nullptr;
    const FunctionalBinPlan *templatePlan =
        group.templateBin && binPlans.count(group.templateBin)
            ? binPlans.at(group.templateBin)
            : nullptr;
    bool generatedAutomatic =
        !group.templateBin && group.kind == FunctionalBinKind::State &&
        item != resolvedItems.end() &&
        item->second->kind == FunctionalItemKind::Coverpoint;
    bool automaticCardinalityValid = true;
    if (generatedAutomatic) {
      const FunctionalExpression *sample =
          sampleExpressionFor(item->second->templateItem);
      if (sample) {
        uint64_t maximum = effectiveUnsignedOption(
            group.type, group.configuration, group.item,
            FunctionalConfigurationOptionKind::AutoBinMax, 64);
        uint64_t expected =
            sample->bitWidth < 32
                ? std::min(uint64_t{1} << sample->bitWidth, maximum)
                : maximum;
        automaticCardinalityValid =
            sample->resultKind == FunctionalExpressionResultKind::Integral &&
            expected <= UINT32_MAX && group.binCount == expected;
      }
    }
    uint32_t templateOrdinal = templateBin ? templateBin->ordinal : UINT32_MAX;
    uint32_t itemOrdinal =
        item == resolvedItems.end() ? UINT32_MAX : item->second->ordinal;
    auto orderKey =
        std::make_tuple(group.type, group.configuration, itemOrdinal,
                        templateOrdinal, group.templateBin);
    bool scalar = group.arrayMode == FunctionalBinArrayMode::Scalar;
    bool unsized = group.arrayMode == FunctionalBinArrayMode::Unsized;
    bool fixed = group.arrayMode == FunctionalBinArrayMode::Fixed;
    if (!hasConfiguration(group.type, group.configuration) ||
        item == resolvedItems.end() || group.flags != 0 ||
        group.kind == FunctionalBinKind::Cross ||
        (!templateBin && !generatedAutomatic) ||
        (templateBin &&
         (templateBin->item != item->second->templateItem ||
          templateBin->kind != group.kind || !templatePlan ||
          templatePlan->arrayMode != group.arrayMode ||
          templatePlan->distribution != group.distribution ||
          (templatePlan->arrayMode == FunctionalBinArrayMode::Fixed &&
           !templatePlan->cardinalityExpression &&
           templatePlan->arrayCardinality != group.arrayCardinality) ||
          (templatePlan->arrayMode == FunctionalBinArrayMode::Fixed &&
           templatePlan->cardinalityExpression && !group.arrayCardinality))) ||
        (generatedAutomatic &&
         (group.arrayMode != FunctionalBinArrayMode::Fixed ||
          group.distribution != FunctionalBinDistributionKind::Uniform ||
          !automaticCardinalityValid)) ||
        (!scalar && !unsized && !fixed) ||
        (group.kind == FunctionalBinKind::Transition && fixed) ||
        (scalar &&
         (group.binCount != 1 || group.arrayCardinality != 0 ||
          group.distribution != FunctionalBinDistributionKind::None)) ||
        (unsized &&
         (group.binCount != group.arrayCardinality ||
          group.distribution != FunctionalBinDistributionKind::PerValue)) ||
        (fixed &&
         ((!group.arrayCardinality && !generatedAutomatic) ||
          group.binCount != group.arrayCardinality ||
          group.distribution != FunctionalBinDistributionKind::Uniform)) ||
        group.firstBin != groupBinCursors[{group.type, group.configuration}] ||
        !checkedRange(group.firstBin, group.binCount,
                      db.resolvedFunctionalBins.size()) ||
        !binGroups
             .emplace(ResolvedBinGroupKey{group.type, group.configuration,
                                          group.item, group.templateBin},
                      &group)
             .second ||
        (previousBinGroupOrder && !(*previousBinGroupOrder < orderKey)))
      return fail(Status::InvalidReference, "resolved_functional_bin_group");
    previousBinGroupOrder = orderKey;
    for (uint32_t ordinal = 0; ordinal != group.binCount; ++ordinal) {
      const auto &bin = db.resolvedFunctionalBins[group.firstBin + ordinal];
      auto plan =
          resolvedBinPlans.find({group.type, group.configuration, bin.id});
      if (bin.type != group.type || bin.configuration != group.configuration ||
          bin.item != group.item || bin.templateBin != group.templateBin ||
          bin.kind != group.kind || bin.expansionOrdinal != ordinal ||
          bin.ordinal != expectedResolvedBinOrdinal[{
                             bin.type, bin.configuration, bin.item}]++ ||
          plan == resolvedBinPlans.end() ||
          plan->second->arrayMode != group.arrayMode ||
          plan->second->arrayCardinality != group.arrayCardinality ||
          plan->second->distribution != group.distribution ||
          !groupedBins.emplace(bin.type, bin.configuration, bin.id).second)
        return fail(Status::InvalidReference,
                    "resolved_functional_bin_group.member");
    }
    groupBinCursors[{group.type, group.configuration}] += group.binCount;
  }
  for (const auto &[key, end] : nonCrossBinEnds)
    if (groupBinCursors[key] != end)
      return fail(Status::InvalidReference,
                  "resolved_functional_bin_group.range");
  for (const auto &[key, bin] : resolvedBins)
    if (bin->kind != FunctionalBinKind::Cross && !groupedBins.count(key))
      return fail(Status::InvalidReference,
                  "resolved_functional_bin_group.coverage");
  for (const auto &configuration : db.functionalConfigurations) {
    for (const auto &templateBin : lookupRows(binsByType, configuration.type)) {
      if (templateBin.kind == FunctionalBinKind::Cross)
        continue;
      const FunctionalItem *staticItem = findItem(templateBin.item);
      if (!staticItem || staticItem->type != configuration.type)
        continue;
      const auto *item = lookupRecord(
          resolvedItemsByTemplate,
          std::make_tuple(configuration.type, configuration.configuration,
                          staticItem->id));
      if (!item ||
          !binGroups.count({configuration.type, configuration.configuration,
                            item->id, templateBin.id}))
        return fail(Status::InvalidReference,
                    "resolved_functional_bin_group.completeness");
    }
    for (const auto &item :
         configurationIndex.get(configuration.type, configuration.configuration)
             .resolvedFunctionalItems) {
      if (item.type != configuration.type ||
          item.configuration != configuration.configuration ||
          item.kind != FunctionalItemKind::Coverpoint)
        continue;
      const auto kinds = templateBinKinds.find(item.templateItem);
      const bool hasNormalBin =
          kinds != templateBinKinds.end() && kinds->second.first;
      bool hasAutomaticGroup = binGroups.count(
          {configuration.type, configuration.configuration, item.id, 0});
      const bool hasStaticAutomatic =
          kinds != templateBinKinds.end() && kinds->second.second;
      if (hasNormalBin ? (hasAutomaticGroup || hasStaticAutomatic)
                       : (hasAutomaticGroup == hasStaticAutomatic))
        return fail(Status::InvalidReference,
                    "resolved_functional_bin_group.automatic");
    }
  }
  // Non-cross inventories are represented authoritatively by bin groups,
  // including explicit zero-cardinality unsized resolutions. Cross bins are
  // scalar and intentionally remain outside those groups.
  for (const auto &configuration : db.functionalConfigurations) {
    for (const auto &templateBin : lookupRows(binsByType, configuration.type)) {
      if (templateBin.kind != FunctionalBinKind::Cross)
        continue;
      const FunctionalItem *templateItem = findItem(templateBin.item);
      if (!templateItem || templateItem->type != configuration.type)
        continue;
      std::vector<const ResolvedFunctionalBin *> mirrors;
      for (const auto &bin : lookupRows(
               resolvedBinsByTemplate,
               std::make_tuple(configuration.type, configuration.configuration,
                               templateBin.id)))
        if (bin.type == configuration.type &&
            bin.configuration == configuration.configuration &&
            bin.templateBin == templateBin.id)
          mirrors.push_back(&bin);
      if (mirrors.size() != 1 || mirrors.front()->expansionOrdinal != 0 ||
          mirrors.front()->ordinal != templateBin.ordinal)
        return fail(Status::InvalidReference,
                    "resolved_functional_bin.cross_inventory");
    }
  }

  auto resolvedSetIsUnsizedArrayItem =
      [&](const ResolvedFunctionalValueSet &set) {
        if (set.kind != FunctionalValueSetKind::Real)
          return resolvedSetIsConcreteSingleton(set);
        return set.atomCount == 1 &&
               db.resolvedFunctionalValueAtoms[set.firstAtom].kind ==
                   FunctionalValueAtomKind::RealInterval;
      };
  IndexMap<std::tuple<uint64_t, Digest, uint64_t, uint64_t>,
           std::vector<const ResolvedFunctionalBin *>>
      stateBinGroups;
  for (const auto &[key, bin] : resolvedBins)
    if (bin->kind == FunctionalBinKind::State)
      stateBinGroups[{bin->type, bin->configuration, bin->item,
                      bin->templateBin}]
          .push_back(bin);
  for (auto &[groupKey, group] : stateBinGroups) {
    sortByKey(group.begin(), group.end(),
              [](const auto *a) { return a->expansionOrdinal; });
    const auto *plan = resolvedBinPlans.at(
        {group.front()->type, group.front()->configuration, group.front()->id});
    for (uint32_t index = 0; index != group.size(); ++index) {
      const auto *bin = group[index];
      const auto *other =
          resolvedBinPlans.at({bin->type, bin->configuration, bin->id});
      if (bin->expansionOrdinal != index ||
          other->arrayMode != plan->arrayMode ||
          other->arrayCardinality != plan->arrayCardinality ||
          other->distribution != plan->distribution ||
          other->iffExpression != plan->iffExpression ||
          other->cardinalityExpression != plan->cardinalityExpression)
        return fail(Status::InvalidReference, "resolved_state_bin.plan_group");
    }
    if (plan->arrayMode == FunctionalBinArrayMode::Scalar &&
        (group.size() != 1 || group.front()->expansionOrdinal != 0))
      return fail(Status::InvalidReference, "resolved_state_bin.scalar");
    if ((plan->arrayMode == FunctionalBinArrayMode::Unsized ||
         plan->arrayMode == FunctionalBinArrayMode::Fixed) &&
        group.size() != plan->arrayCardinality)
      return fail(Status::InvalidReference,
                  "resolved_state_bin.array_cardinality");
    if (plan->arrayMode == FunctionalBinArrayMode::Unsized)
      for (const auto *bin : group) {
        const auto *binPlan =
            resolvedBinPlans.at({bin->type, bin->configuration, bin->id});
        auto set = resolvedValueSets.find(
            {bin->type, bin->configuration, binPlan->valueSet});
        if (set == resolvedValueSets.end())
          return fail(Status::InvalidReference, "resolved_state_bin.unsized");
        const bool empty = !set->second->atomCount;
        if ((empty ? !(bin->flags & FunctionalBinEmpty)
                   : !resolvedSetIsUnsizedArrayItem(*set->second)) ||
            (!empty && (bin->flags & FunctionalBinWildcard) &&
             (resolvedWildcardValueSets.count(
                  {bin->type, bin->configuration, binPlan->valueSet}) ||
              [&] {
                const auto &atom =
                    db.resolvedFunctionalValueAtoms[set->second->firstAtom];
                for (uint32_t limbIndex = 0; limbIndex != atom.limbCount;
                     ++limbIndex)
                  if (db.resolvedFunctionalValueLimbs[atom.firstLimb +
                                                      limbIndex]
                          .lowBval)
                    return true;
                return false;
              }())))
          return fail(Status::InvalidReference, "resolved_state_bin.unsized");
      }
    if (plan->arrayMode == FunctionalBinArrayMode::Fixed)
      for (const auto *bin : group) {
        const auto *binPlan =
            resolvedBinPlans.at({bin->type, bin->configuration, bin->id});
        auto set = resolvedValueSets.find(
            {bin->type, bin->configuration, binPlan->valueSet});
        if (set == resolvedValueSets.end() ||
            (!set->second->atomCount && !(bin->flags & FunctionalBinEmpty)))
          return fail(Status::InvalidReference,
                      "resolved_state_bin.fixed_empty");
      }
  }
  return Status::Ok;
}

Status DatabaseValidator::checkResolvedTransitions() {
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>, uint32_t>
      nextAlternativeOrdinal;
  IndexSet<std::tuple<uint64_t, Digest, uint64_t>> alternativeIDs;
  IndexSet<std::tuple<uint64_t, Digest, uint64_t, uint32_t, uint32_t>>
      expansionKeys;
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>, uint32_t> alternativesByBin;
  IndexMap<std::tuple<uint64_t, Digest, uint64_t, uint32_t>, IndexSet<uint32_t>>
      expansionOrdinals;
  IndexMap<std::tuple<uint64_t, Digest, uint64_t, uint32_t>, uint64_t>
      expectedExpansionCounts;
  IndexSet<std::tuple<uint64_t, Digest, uint64_t, uint32_t>> expansionGroupKeys;
  std::optional<std::tuple<uint64_t, Digest, uint32_t, uint32_t, uint32_t>>
      previousExpansionGroupOrder;
  size_t expansionAlternativeCursor = 0;
  IndexMap<ResolvedBinGroupKey, uint64_t> transitionExpansionTotals;
  for (const auto &group : db.resolvedTransitionExpansionGroups) {
    auto item =
        resolvedItems.find({group.type, group.configuration, group.item});
    const FunctionalBin *templateBin = findBin(group.templateBin);
    auto binGroup = binGroups.find(
        {group.type, group.configuration, group.item, group.templateBin});
    const auto *program =
        lookupRecord(transitionProgramsByBin, group.templateBin);
    const TransitionAlternative *templateAlternative = nullptr;
    if (program != nullptr &&
        group.templateAlternativeOrdinal < program->alternativeCount)
      templateAlternative =
          &db.transitionAlternatives[program->firstAlternative +
                                     group.templateAlternativeOrdinal];
    uint32_t itemOrdinal =
        item == resolvedItems.end() ? UINT32_MAX : item->second->ordinal;
    auto orderKey =
        std::make_tuple(group.type, group.configuration, itemOrdinal,
                        templateBin ? templateBin->ordinal : UINT32_MAX,
                        group.templateAlternativeOrdinal);
    if (!hasConfiguration(group.type, group.configuration) ||
        item == resolvedItems.end() || !templateBin ||
        templateBin->kind != FunctionalBinKind::Transition ||
        templateBin->item != item->second->templateItem ||
        binGroup == binGroups.end() ||
        binGroup->second->kind != FunctionalBinKind::Transition ||
        !templateAlternative || group.flags != 0 ||
        group.firstAlternative != expansionAlternativeCursor ||
        group.alternativeCount != group.expansionCount ||
        !checkedRange(group.firstAlternative, group.alternativeCount,
                      db.resolvedTransitionAlternatives.size()) ||
        !expansionGroupKeys
             .emplace(group.type, group.configuration, group.templateBin,
                      group.templateAlternativeOrdinal)
             .second ||
        (previousExpansionGroupOrder &&
         !(*previousExpansionGroupOrder < orderKey)))
      return fail(Status::InvalidReference,
                  "resolved_transition_expansion_group");
    previousExpansionGroupOrder = orderKey;
    auto expansionKey =
        std::make_tuple(group.type, group.configuration, group.templateBin,
                        group.templateAlternativeOrdinal);
    expectedExpansionCounts.emplace(expansionKey, group.expansionCount);
    auto &total = transitionExpansionTotals[{group.type, group.configuration,
                                             group.item, group.templateBin}];
    if (group.expansionCount > UINT64_MAX - total)
      return fail(Status::IntegerOverflow,
                  "resolved_transition_expansion_group.expansion_count");
    total += group.expansionCount;
    for (uint32_t ordinal = 0; ordinal != group.alternativeCount; ++ordinal) {
      const auto &alternative =
          db.resolvedTransitionAlternatives[group.firstAlternative + ordinal];
      auto bin =
          resolvedBins.find({group.type, group.configuration, alternative.bin});
      if (alternative.type != group.type ||
          alternative.configuration != group.configuration ||
          bin == resolvedBins.end() || bin->second->item != group.item ||
          bin->second->templateBin != group.templateBin ||
          alternative.templateAlternativeOrdinal !=
              group.templateAlternativeOrdinal ||
          alternative.expansionOrdinal != ordinal)
        return fail(Status::InvalidReference,
                    "resolved_transition_expansion_group.member");
    }
    expansionAlternativeCursor += group.alternativeCount;
  }
  if (expansionAlternativeCursor != db.resolvedTransitionAlternatives.size())
    return fail(Status::InvalidReference,
                "resolved_transition_expansion_group.range");
  for (const auto &configuration : db.functionalConfigurations)
    for (const auto &program : lookupRows(programsByType, configuration.type)) {
      const FunctionalItem *staticItem = findItem(program.item);
      if (!staticItem || staticItem->type != configuration.type)
        continue;
      const auto *item = lookupRecord(
          resolvedItemsByTemplate,
          std::make_tuple(configuration.type, configuration.configuration,
                          staticItem->id));
      if (!item)
        return fail(Status::InvalidReference,
                    "resolved_transition_expansion_group.item");
      auto resolvedGroup =
          binGroups.find({configuration.type, configuration.configuration,
                          item->id, program.bin});
      if (resolvedGroup == binGroups.end())
        return fail(Status::InvalidReference,
                    "resolved_transition_expansion_group.bin_group");
      for (uint32_t ordinal = 0; ordinal != program.alternativeCount; ++ordinal)
        if (!expansionGroupKeys.count({configuration.type,
                                       configuration.configuration, program.bin,
                                       ordinal}))
          return fail(Status::InvalidReference,
                      "resolved_transition_expansion_group.completeness");
      if (resolvedGroup->second->arrayMode == FunctionalBinArrayMode::Unsized &&
          transitionExpansionTotals[{
              configuration.type, configuration.configuration, item->id,
              program.bin}] != resolvedGroup->second->arrayCardinality)
        return fail(Status::InvalidReference,
                    "resolved_transition_expansion_group.cardinality");
      uint64_t total = transitionExpansionTotals[{configuration.type,
                                                  configuration.configuration,
                                                  item->id, program.bin}];
      if (resolvedGroup->second->arrayMode == FunctionalBinArrayMode::Scalar) {
        const auto &bin =
            db.resolvedFunctionalBins[resolvedGroup->second->firstBin];
        if (!total && !(bin.flags & FunctionalBinDefaultSequence) &&
            !(bin.flags & FunctionalBinEmpty))
          return fail(Status::InvalidReference,
                      "resolved_transition_expansion_group.empty");
      }
    }
  size_t resolvedStepCursor = 0;
  for (const auto &alternative : db.resolvedTransitionAlternatives) {
    auto resolvedBin = resolvedBins.find(
        {alternative.type, alternative.configuration, alternative.bin});
    const FunctionalBinPlan *templatePlan = nullptr;
    const TransitionProgram *program = nullptr;
    if (resolvedBin != resolvedBins.end()) {
      program = lookupRecord(transitionProgramsByBin,
                             resolvedBin->second->templateBin);
      if (binPlans.count(resolvedBin->second->templateBin))
        templatePlan = binPlans.at(resolvedBin->second->templateBin);
    }
    const TransitionAlternative *templateAlternative = nullptr;
    if (program &&
        alternative.templateAlternativeOrdinal < program->alternativeCount)
      templateAlternative =
          &db.transitionAlternatives[program->firstAlternative +
                                     alternative.templateAlternativeOrdinal];
    auto key = std::make_tuple(alternative.type, alternative.configuration,
                               alternative.bin);
    if (!hasConfiguration(alternative.type, alternative.configuration) ||
        !alternative.id || resolvedBin == resolvedBins.end() ||
        resolvedBin->second->kind != FunctionalBinKind::Transition ||
        !templatePlan || !templateAlternative ||
        alternative.ordinal != nextAlternativeOrdinal[key]++ ||
        alternative.firstStep != resolvedStepCursor ||
        (templatePlan->arrayMode == FunctionalBinArrayMode::Scalar
             ? alternative.stepCount != templateAlternative->stepCount
             : alternative.stepCount < templateAlternative->stepCount) ||
        !checkedRange(alternative.firstStep, alternative.stepCount,
                      db.resolvedTransitionSteps.size()) ||
        alternative.flags != 0 ||
        !alternativeIDs
             .emplace(alternative.type, alternative.configuration,
                      alternative.id)
             .second ||
        !expansionKeys
             .emplace(alternative.type, alternative.configuration,
                      resolvedBin->second->templateBin,
                      alternative.templateAlternativeOrdinal,
                      alternative.expansionOrdinal)
             .second)
      return fail(Status::InvalidReference, "resolved_transition_alternative");
    bool hasZeroLengthExpansion = alternative.stepCount == 1;
    uint32_t templateOrdinal = 0;
    for (uint32_t stepOrdinal = 0; stepOrdinal != alternative.stepCount;
         ++stepOrdinal) {
      const auto &step =
          db.resolvedTransitionSteps[alternative.firstStep + stepOrdinal];
      auto resolvedSet = resolvedValueSets.find(
          {step.type, step.configuration, step.valueSet});
      // Consecutive rows of one template step unroll its repetition.
      if (stepOrdinal != 0) {
        const auto &previous =
            db.transitionSteps[templateAlternative->firstStep +
                               templateOrdinal];
        bool unrolled =
            alternative.stepCount != templateAlternative->stepCount &&
            resolvedSet != resolvedValueSets.end() &&
            resolvedSet->second->templateValueSet == previous.valueSet;
        if (unrolled &&
            (previous.repetition != TransitionRepetitionKind::Consecutive ||
             step.lowerBound != 1 ||
             db.resolvedTransitionSteps[alternative.firstStep + stepOrdinal - 1]
                     .lowerBound != 1))
          return fail(Status::InvalidReference, "resolved_transition_step");
        if (!unrolled && ++templateOrdinal == templateAlternative->stepCount)
          return fail(Status::InvalidReference, "resolved_transition_step");
      }
      const auto &templateStep =
          db.transitionSteps[templateAlternative->firstStep + templateOrdinal];
      bool variableLength =
          templateStep.repetition == TransitionRepetitionKind::Goto ||
          templateStep.repetition == TransitionRepetitionKind::Nonconsecutive ||
          step.upperBound == TransitionUnbounded;
      bool arrayed = templatePlan->arrayMode != FunctionalBinArrayMode::Scalar;
      hasZeroLengthExpansion &= hasLengthZeroTransition(
          templateStep.repetition, step.lowerBound, step.upperBound);
      if (step.type != alternative.type ||
          step.configuration != alternative.configuration ||
          step.bin != alternative.bin || step.alternative != alternative.id ||
          step.ordinal != stepOrdinal ||
          resolvedSet == resolvedValueSets.end() ||
          resolvedSet->second->templateValueSet != templateStep.valueSet ||
          resolvedSet->second->role !=
              ResolvedFunctionalValueSetRole::TransitionStep ||
          resolvedSet->second->ownerBin != alternative.bin ||
          resolvedSet->second->ownerOrdinal != alternative.ordinal ||
          resolvedSet->second->ownerSubordinal != stepOrdinal ||
          !resolvedSet->second->atomCount ||
          (arrayed && (!resolvedSetIsConcreteSingleton(*resolvedSet->second) ||
                       step.lowerBound != step.upperBound)) ||
          (arrayed &&
           templateStep.repetition != TransitionRepetitionKind::Once &&
           templateStep.repetition != TransitionRepetitionKind::Consecutive) ||
          (arrayed && (resolvedBin->second->flags & FunctionalBinWildcard) &&
           [&] {
             const auto &atom =
                 db.resolvedFunctionalValueAtoms[resolvedSet->second
                                                     ->firstAtom];
             for (uint32_t limbIndex = 0; limbIndex != atom.limbCount;
                  ++limbIndex)
               if (db.resolvedFunctionalValueLimbs[atom.firstLimb + limbIndex]
                       .lowBval)
                 return true;
             return false;
           }()) ||
          step.lowerBound < 1 || step.upperBound < step.lowerBound ||
          (templateStep.repetition == TransitionRepetitionKind::Once &&
           (step.lowerBound != 1 || step.upperBound != 1)) ||
          (templateStep.repetition == TransitionRepetitionKind::Consecutive &&
           step.upperBound == TransitionUnbounded) ||
          (variableLength &&
           ((resolvedBin->second->flags &
             (FunctionalBinIgnore | FunctionalBinIllegal)) ||
            templatePlan->arrayMode != FunctionalBinArrayMode::Scalar)) ||
          (resolvedWildcardValueSets.count(
               {step.type, step.configuration, step.valueSet}) &&
           !(resolvedBin->second->flags & FunctionalBinWildcard)) ||
          step.flags != 0)
        return fail(Status::InvalidReference, "resolved_transition_step");
      ++resolvedValueSetConsumers[{step.type, step.configuration,
                                   step.valueSet}];
    }
    if (templateOrdinal + 1 != templateAlternative->stepCount)
      return fail(Status::InvalidReference, "resolved_transition_step");
    if (hasZeroLengthExpansion)
      return fail(Status::InvalidReference,
                  "resolved_transition_alternative.length");
    ++alternativesByBin[key];
    expansionOrdinals[{alternative.type, alternative.configuration,
                       resolvedBin->second->templateBin,
                       alternative.templateAlternativeOrdinal}]
        .insert(alternative.expansionOrdinal);
    resolvedStepCursor += alternative.stepCount;
  }
  if (resolvedStepCursor != db.resolvedTransitionSteps.size() ||
      !std::is_sorted(
          db.resolvedTransitionAlternatives.begin(),
          db.resolvedTransitionAlternatives.end(),
          [&](const auto &a, const auto &b) {
            auto key = [&](const auto &alternative) {
              const auto *bin =
                  resolvedBins.at({alternative.type, alternative.configuration,
                                   alternative.bin});
              const auto *item =
                  resolvedItems.at({bin->type, bin->configuration, bin->item});
              const FunctionalBin *templateBin = findBin(bin->templateBin);
              return std::make_tuple(
                  alternative.type, alternative.configuration, item->ordinal,
                  templateBin ? templateBin->ordinal : UINT32_MAX,
                  alternative.templateAlternativeOrdinal,
                  alternative.expansionOrdinal);
            };
            return key(a) < key(b);
          }))
    return fail(Status::UnsortedOrDuplicate,
                "resolved_transition_alternative_order");
  for (const auto &[key, bin] : resolvedBins) {
    if (bin->kind != FunctionalBinKind::Transition)
      continue;
    const auto *plan = resolvedBinPlans.at(key);
    uint32_t count = alternativesByBin[key];
    if ((bin->flags & FunctionalBinDefaultSequence) && count != 0)
      return fail(Status::InvalidReference,
                  "resolved_transition_alternative.default_sequence");
    if (plan->arrayMode == FunctionalBinArrayMode::Unsized && count != 1)
      return fail(Status::InvalidReference,
                  "resolved_transition_alternative.unsized");
  }
  for (const auto &[expansionKey, ordinals] : expansionOrdinals)
    if (ordinals.empty() || *ordinals.begin() != 0 ||
        uint64_t(*ordinals.rbegin()) + 1 != ordinals.size() ||
        ordinals.size() != expectedExpansionCounts.at(expansionKey))
      return fail(Status::InvalidReference,
                  "resolved_transition_alternative.expansion_order");
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
           std::vector<const ResolvedFunctionalBin *>>
      transitionBinGroups;
  for (const auto &[key, bin] : resolvedBins)
    if (bin->kind == FunctionalBinKind::Transition)
      transitionBinGroups[{bin->type, bin->configuration, bin->templateBin}]
          .push_back(bin);
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
           std::vector<std::pair<uint32_t, uint32_t>>>
      expectedSequencesByGroup;
  for (const auto &[expansionKey, ordinals] : expansionOrdinals)
    for (uint32_t expansion : ordinals)
      expectedSequencesByGroup[{std::get<0>(expansionKey),
                                std::get<1>(expansionKey),
                                std::get<2>(expansionKey)}]
          .emplace_back(std::get<3>(expansionKey), expansion);
  for (auto &[groupKey, group] : transitionBinGroups) {
    sortByKey(group.begin(), group.end(),
              [](const auto *a) { return a->expansionOrdinal; });
    for (uint32_t index = 0; index != group.size(); ++index)
      if (group[index]->expansionOrdinal != index)
        return fail(Status::InvalidReference,
                    "resolved_transition_bin.expansion_order");
    auto firstKey = std::make_tuple(
        group.front()->type, group.front()->configuration, group.front()->id);
    const auto *plan = resolvedBinPlans.at(firstKey);
    for (const auto *bin : group) {
      const auto *other =
          resolvedBinPlans.at({bin->type, bin->configuration, bin->id});
      if (other->arrayMode != plan->arrayMode ||
          other->arrayCardinality != plan->arrayCardinality ||
          other->distribution != plan->distribution ||
          other->iffExpression != plan->iffExpression ||
          other->cardinalityExpression != plan->cardinalityExpression)
        return fail(Status::InvalidReference,
                    "resolved_transition_bin.plan_mismatch");
    }
    const auto &expectedSequences = expectedSequencesByGroup[groupKey];
    std::vector<std::pair<uint32_t, uint32_t>> assignedSequences;
    for (const auto *bin : group)
      for (const auto &alternative :
           lookupRows(alternativesByResolvedBin,
                      std::make_tuple(bin->type, bin->configuration, bin->id)))
        if (alternative.type == bin->type &&
            alternative.configuration == bin->configuration &&
            alternative.bin == bin->id)
          assignedSequences.emplace_back(alternative.templateAlternativeOrdinal,
                                         alternative.expansionOrdinal);
    if (assignedSequences != expectedSequences)
      return fail(Status::InvalidReference,
                  "resolved_transition_bin.partition_order");
    if (plan->arrayMode == FunctionalBinArrayMode::Scalar && group.size() != 1)
      return fail(Status::InvalidReference,
                  "resolved_transition_bin.scalar_count");
    if (plan->arrayMode == FunctionalBinArrayMode::Unsized &&
        (group.size() != expectedSequences.size() ||
         group.size() != plan->arrayCardinality))
      return fail(Status::InvalidReference,
                  "resolved_transition_bin.unsized_count");
    {
      const uint64_t templateBin = group.front()->templateBin;
      const auto *program = lookupRecord(transitionProgramsByBin, templateBin);
      if (program != nullptr)
        for (uint32_t templateOrdinal = 0;
             templateOrdinal != program->alternativeCount; ++templateOrdinal)
          if (!expansionGroupKeys.count(
                  {group.front()->type, group.front()->configuration,
                   group.front()->templateBin, templateOrdinal}))
            return fail(Status::InvalidReference,
                        "resolved_transition_bin.completeness");
    }
  }
  return Status::Ok;
}

Status DatabaseValidator::checkResolvedCrossPlans() {
  size_t automaticBinCountLimbCursor = 0;
  for (const auto &plan : db.resolvedCrossPlans) {
    auto cross =
        resolvedItems.find({plan.type, plan.configuration, plan.cross});
    if (!hasConfiguration(plan.type, plan.configuration) ||
        cross == resolvedItems.end() ||
        cross->second->kind != FunctionalItemKind::Cross ||
        (plan.retainAutoPolicy != CrossRetainAutoPolicy::Discard &&
         plan.retainAutoPolicy != CrossRetainAutoPolicy::Retain) ||
        plan.flags ||
        plan.firstAutomaticBinCountLimb != automaticBinCountLimbCursor ||
        !checkedRange(plan.firstAutomaticBinCountLimb,
                      plan.automaticBinCountLimbCount,
                      db.resolvedCrossAutomaticBinCountLimbs.size()) ||
        (plan.automaticBinCountLimbCount &&
         !db.resolvedCrossAutomaticBinCountLimbs
              [plan.firstAutomaticBinCountLimb +
               plan.automaticBinCountLimbCount - 1]) ||
        (plan.retainAutoPolicy == CrossRetainAutoPolicy::Discard &&
         (plan.automaticBinCountLimbCount || plan.rootNode)) ||
        (plan.retainAutoPolicy == CrossRetainAutoPolicy::Retain &&
         ((plan.automaticBinCountLimbCount == 0) != (plan.rootNode == 0))))
      return fail(Status::InvalidReference, "resolved_cross_plan");
    automaticBinCountLimbCursor += plan.automaticBinCountLimbCount;
  }
  if (automaticBinCountLimbCursor !=
      db.resolvedCrossAutomaticBinCountLimbs.size())
    return fail(Status::InvalidReference,
                "resolved_cross_plan.automatic_bin_count_range");
  if (!std::is_sorted(db.resolvedCrossPlans.begin(),
                      db.resolvedCrossPlans.end(),
                      [](const auto &a, const auto &b) {
                        return std::tie(a.type, a.configuration, a.cross) <
                               std::tie(b.type, b.configuration, b.cross);
                      }) ||
      std::adjacent_find(db.resolvedCrossPlans.begin(),
                         db.resolvedCrossPlans.end(),
                         [](const auto &a, const auto &b) {
                           return std::tie(a.type, a.configuration, a.cross) ==
                                  std::tie(b.type, b.configuration, b.cross);
                         }) != db.resolvedCrossPlans.end())
    return fail(Status::UnsortedOrDuplicate, "resolved_cross_plan_order");
  for (const auto &[key, item] : resolvedItems) {
    const auto resolvedKey = key;
    if ((item->kind == FunctionalItemKind::Cross) !=
        (crossPlansByKey.count(resolvedKey) != 0))
      return fail(Status::InvalidReference, "resolved_cross_plan.completeness");
  }

  using ResolvedCrossKey = std::tuple<uint64_t, Digest, uint64_t>;
  IndexMap<ResolvedCrossKey, const ResolvedCrossPlan *> resolvedCrossPlanMap;
  for (const auto &plan : db.resolvedCrossPlans)
    resolvedCrossPlanMap.emplace(
        std::make_tuple(plan.type, plan.configuration, plan.cross), &plan);
  for (const auto &node : db.resolvedCrossAutomaticNodes)
    if (!node.id ||
        !automaticNodesByID
             .emplace(ResolvedCrossNodeKey{node.type, node.configuration,
                                           node.cross, node.id},
                      &node)
             .second)
      return fail(Status::UnsortedOrDuplicate,
                  "resolved_cross_automatic_node.id");
  if (!std::is_sorted(db.resolvedCrossAutomaticNodes.begin(),
                      db.resolvedCrossAutomaticNodes.end(),
                      [](const auto &a, const auto &b) {
                        return std::tie(a.type, a.configuration, a.cross,
                                        a.id) <
                               std::tie(b.type, b.configuration, b.cross, b.id);
                      }))
    return fail(Status::UnsortedOrDuplicate,
                "resolved_cross_automatic_node.order");
  size_t automaticEdgeCursor = 0;
  IndexMap<ResolvedCrossKey, std::vector<const ResolvedCrossAutomaticNode *>>
      automaticNodesByCross;
  for (const auto &node : db.resolvedCrossAutomaticNodes) {
    ResolvedCrossKey key{node.type, node.configuration, node.cross};
    auto plan = resolvedCrossPlanMap.find(key);
    auto cross = resolvedItems.find(key);
    auto staticTargets = cross == resolvedItems.end()
                             ? targetsByCross.end()
                             : targetsByCross.find(cross->second->templateItem);
    if (plan == resolvedCrossPlanMap.end() ||
        plan->second->retainAutoPolicy != CrossRetainAutoPolicy::Retain ||
        staticTargets == targetsByCross.end() ||
        node.targetOrdinal >= staticTargets->second.size() || !node.edgeCount ||
        node.firstEdge != automaticEdgeCursor ||
        !checkedRange(node.firstEdge, node.edgeCount,
                      db.resolvedCrossAutomaticEdges.size()) ||
        node.flags)
      return fail(Status::InvalidReference, "resolved_cross_automatic_node");
    uint64_t targetTemplate = staticTargets->second[node.targetOrdinal];
    const auto *target = lookupRecord(
        resolvedItemsByTemplate,
        std::make_tuple(node.type, node.configuration, targetTemplate));
    if (!target || target->kind != FunctionalItemKind::Coverpoint)
      return fail(Status::InvalidReference,
                  "resolved_cross_automatic_node.target");
    std::string previousName;
    bool firstEdge = true;
    for (uint32_t ordinal = 0; ordinal != node.edgeCount; ++ordinal) {
      const auto &edge =
          db.resolvedCrossAutomaticEdges[node.firstEdge + ordinal];
      automaticEdgesByKey.emplace(
          AutomaticEdgeKey{node.type, node.configuration, node.cross, node.id,
                           edge.bin},
          &edge);
      auto bin = resolvedBins.find({node.type, node.configuration, edge.bin});
      auto child = automaticNodesByID.find(
          {node.type, node.configuration, node.cross, edge.child});
      bool finalTarget = node.targetOrdinal + 1 == staticTargets->second.size();
      if (edge.node != node.id || edge.ordinal != ordinal || edge.flags ||
          bin == resolvedBins.end() || bin->second->item != target->id ||
          (bin->second->flags &
           (FunctionalBinDefault | FunctionalBinDefaultSequence |
            FunctionalBinIgnore | FunctionalBinIllegal | FunctionalBinEmpty)) ||
          (finalTarget != (edge.child == 0)) ||
          (edge.child &&
           (child == automaticNodesByID.end() ||
            child->second->type != node.type ||
            child->second->configuration != node.configuration ||
            child->second->cross != node.cross ||
            child->second->targetOrdinal != node.targetOrdinal + 1)) ||
          (!firstEdge && previousName >= bin->second->name))
        return fail(Status::InvalidReference, "resolved_cross_automatic_edge");
      firstEdge = false;
      previousName = bin->second->name;
    }
    automaticEdgeCursor += node.edgeCount;
    automaticNodesByCross[key].push_back(&node);
  }
  if (automaticEdgeCursor != db.resolvedCrossAutomaticEdges.size())
    return fail(Status::InvalidReference,
                "resolved_cross_automatic_edge.range");

  for (const auto &plan : db.resolvedCrossPlans) {
    ResolvedCrossKey key{plan.type, plan.configuration, plan.cross};
    const auto &nodes = automaticNodesByCross[key];
    if (!plan.rootNode) {
      if (!nodes.empty())
        return fail(Status::InvalidReference,
                    "resolved_cross_automatic_node.empty");
      continue;
    }
    auto root = automaticNodesByID.find(
        {plan.type, plan.configuration, plan.cross, plan.rootNode});
    if (root == automaticNodesByID.end() || root->second->targetOrdinal != 0)
      return fail(Status::InvalidReference, "resolved_cross_plan.root_node");
    std::vector<const ResolvedCrossAutomaticNode *> reverseNodes = nodes;
    sortByKey(reverseNodes.begin(), reverseNodes.end(), [](const auto *a) {
      return std::make_tuple(~a->targetOrdinal, ~a->id);
    });
    IndexMap<uint64_t, WideUnsigned> pathCounts;
    IndexMap<uint64_t, uint64_t> canonicalClasses;
    IndexMap<std::pair<uint32_t, std::vector<std::pair<uint64_t, uint64_t>>>,
             uint64_t>
        canonicalNodes;
    uint64_t nextClass = 1;
    for (const auto *node : reverseNodes) {
      WideUnsigned count;
      std::vector<std::pair<uint64_t, uint64_t>> signature;
      for (uint32_t ordinal = 0; ordinal != node->edgeCount; ++ordinal) {
        const auto &edge =
            db.resolvedCrossAutomaticEdges[node->firstEdge + ordinal];
        if (edge.child) {
          auto childCount = pathCounts.find(edge.child);
          auto childClass = canonicalClasses.find(edge.child);
          if (childCount == pathCounts.end() ||
              childClass == canonicalClasses.end())
            return fail(Status::InvalidReference,
                        "resolved_cross_automatic_edge.child_order");
          addWide(count, childCount->second);
          signature.emplace_back(edge.bin, childClass->second);
        } else {
          addWide(count, WideUnsigned{1});
          signature.emplace_back(edge.bin, 0);
        }
      }
      auto [position, inserted] = canonicalNodes.emplace(
          std::make_pair(node->targetOrdinal, std::move(signature)), nextClass);
      if (!inserted)
        return fail(Status::InvalidReference,
                    "resolved_cross_automatic_node.not_reduced");
      canonicalClasses.emplace(node->id, nextClass++);
      pathCounts.emplace(node->id, std::move(count));
    }
    IndexSet<uint64_t> reachable;
    std::vector<uint64_t> worklist{plan.rootNode};
    while (!worklist.empty()) {
      uint64_t id = worklist.back();
      worklist.pop_back();
      if (!reachable.insert(id).second)
        continue;
      const auto *node = automaticNodesByID.at(
          {plan.type, plan.configuration, plan.cross, id});
      for (uint32_t ordinal = 0; ordinal != node->edgeCount; ++ordinal) {
        uint64_t child =
            db.resolvedCrossAutomaticEdges[node->firstEdge + ordinal].child;
        if (child)
          worklist.push_back(child);
      }
    }
    if (reachable.size() != nodes.size() ||
        !equalWideRange(pathCounts.at(plan.rootNode),
                        db.resolvedCrossAutomaticBinCountLimbs,
                        plan.firstAutomaticBinCountLimb,
                        plan.automaticBinCountLimbCount))
      return fail(Status::InvalidReference,
                  "resolved_cross_automatic_node.path_count");
  }
  return Status::Ok;
}

Status DatabaseValidator::checkResolvedTupleSetsAndBindings() {
  IndexMap<std::tuple<uint64_t, Digest, uint64_t>,
           const ResolvedFunctionalTupleSet *>
      resolvedTupleSets;
  IndexSet<std::tuple<uint64_t, Digest, uint64_t>> resolvedTupleIDs;
  IndexSet<std::tuple<uint64_t, Digest, uint64_t>> resolvedTupleSelectors;
  size_t resolvedTupleCursor = 0;
  size_t resolvedTupleComponentCursor = 0;
  for (const auto &set : db.resolvedFunctionalTupleSets) {
    auto cross = resolvedItems.find({set.type, set.configuration, set.cross});
    auto node = nodesByID.find(set.selector);
    const FunctionalTupleSet *templateSet = nullptr;
    if (set.templateTupleSet) {
      auto found = tupleSetsByID.find(set.templateTupleSet);
      if (found != tupleSetsByID.end())
        templateSet = found->second;
    }
    if (!hasConfiguration(set.type, set.configuration) || !set.id ||
        cross == resolvedItems.end() ||
        cross->second->kind != FunctionalItemKind::Cross ||
        node == nodesByID.end() ||
        node->second->cross != cross->second->templateItem ||
        (set.templateTupleSet &&
         (!templateSet || templateSet->cross != node->second->cross ||
          templateSet->selector != set.selector ||
          templateSet->elementMode != set.elementMode)) ||
        (!set.templateTupleSet && !node->second->constructionExpression &&
         !node->second->withExpression) ||
        (node->second->withExpression &&
         ((node->second->flags & CrossSelectorScalarWith) ||
          set.templateTupleSet ||
          set.elementMode != FunctionalTupleElementMode::ValueTuple ||
          set.tupleCount > MaxFunctionalCrossWithCandidates)) ||
        set.firstTuple != resolvedTupleCursor ||
        !checkedRange(set.firstTuple, set.tupleCount,
                      db.resolvedFunctionalTupleSetTuples.size()) ||
        !enumBetween(set.elementMode, FunctionalTupleElementMode::BinTuple,
                     FunctionalTupleElementMode::ValueTuple) ||
        set.flags != 0 ||
        !resolvedTupleSelectors
             .emplace(set.type, set.configuration, set.selector)
             .second ||
        !resolvedTupleSets
             .emplace(std::make_tuple(set.type, set.configuration, set.id),
                      &set)
             .second)
      return fail(Status::InvalidReference, "resolved_functional_tuple_set");
    auto staticTargets = targetsByCross.find(node->second->cross);
    if (staticTargets == targetsByCross.end())
      return fail(Status::InvalidReference,
                  "resolved_functional_tuple_set.cross");
    std::vector<uint64_t> resolvedTargets;
    std::vector<const FunctionalExpression *> resolvedTargetSamples;
    for (uint64_t target : staticTargets->second) {
      const auto *resolvedTarget =
          lookupRecord(resolvedItemsByTemplate,
                       std::make_tuple(set.type, set.configuration, target));
      if (!resolvedTarget)
        return fail(Status::InvalidReference,
                    "resolved_functional_tuple_set.target");
      resolvedTargets.push_back(resolvedTarget->id);
      const FunctionalExpression *sample = nullptr;
      if (node->second->withExpression ||
          node->second->constructionExpression) {
        sample = sampleExpressionFor(target);
        if (!sample)
          return fail(Status::InvalidReference,
                      "resolved_functional_tuple_set.target_expression");
      }
      resolvedTargetSamples.push_back(sample);
    }
    for (uint32_t tupleOrdinal = 0; tupleOrdinal != set.tupleCount;
         ++tupleOrdinal) {
      const auto &tuple =
          db.resolvedFunctionalTupleSetTuples[set.firstTuple + tupleOrdinal];
      if (!tuple.id || tuple.tupleSet != set.id ||
          tuple.ordinal != tupleOrdinal ||
          tuple.firstComponent != resolvedTupleComponentCursor ||
          tuple.componentCount != resolvedTargets.size() ||
          !checkedRange(tuple.firstComponent, tuple.componentCount,
                        db.resolvedFunctionalTupleSetComponents.size()) ||
          tuple.flags != 0 ||
          !resolvedTupleIDs.emplace(set.type, set.configuration, tuple.id)
               .second)
        return fail(Status::InvalidReference, "resolved_functional_tuple");
      for (uint32_t componentOrdinal = 0;
           componentOrdinal != tuple.componentCount; ++componentOrdinal) {
        const auto &component =
            db.resolvedFunctionalTupleSetComponents[tuple.firstComponent +
                                                    componentOrdinal];
        bool binMode = set.elementMode == FunctionalTupleElementMode::BinTuple;
        auto bin =
            resolvedBins.find({set.type, set.configuration, component.bin});
        auto valueSet = resolvedValueSets.find(
            {set.type, set.configuration, component.valueSet});
        uint64_t expectedTarget = resolvedTargets[componentOrdinal];
        if (component.tuple != tuple.id || component.target != expectedTarget ||
            component.ordinal != componentOrdinal || component.flags != 0 ||
            (binMode != (component.bin != 0)) ||
            (binMode == (component.valueSet != 0)) ||
            (binMode && (bin == resolvedBins.end() ||
                         bin->second->item != expectedTarget ||
                         (bin->second->flags &
                          (FunctionalBinDefault | FunctionalBinDefaultSequence |
                           FunctionalBinIgnore | FunctionalBinIllegal |
                           FunctionalBinEmpty)))) ||
            (!binMode &&
             (valueSet == resolvedValueSets.end() ||
              valueSet->second->item != expectedTarget ||
              valueSet->second->role !=
                  ResolvedFunctionalValueSetRole::TupleComponent ||
              valueSet->second->ownerSelector != set.selector ||
              valueSet->second->ownerOrdinal != tupleOrdinal ||
              valueSet->second->ownerSubordinal != componentOrdinal ||
              ((node->second->withExpression ||
                node->second->constructionExpression) &&
               ((resolvedTargetSamples[componentOrdinal]->resultKind ==
                         FunctionalExpressionResultKind::Integral
                     ? valueSet->second->kind !=
                           FunctionalValueSetKind::Integral
                     : valueSet->second->kind !=
                           FunctionalValueSetKind::Real) ||
                valueSet->second->bitWidth !=
                    (isRealResultKind(
                         resolvedTargetSamples[componentOrdinal]->resultKind)
                         ? 64
                         : resolvedTargetSamples[componentOrdinal]->bitWidth) ||
                valueSet->second->signedness !=
                    resolvedTargetSamples[componentOrdinal]->signedness)) ||
              !resolvedSetIsConcreteSingleton(*valueSet->second))))
          return fail(Status::InvalidReference,
                      "resolved_functional_tuple_component");
        if (component.valueSet)
          ++resolvedValueSetConsumers[{set.type, set.configuration,
                                       component.valueSet}];
      }
      resolvedTupleComponentCursor += tuple.componentCount;
    }
    resolvedTupleCursor += set.tupleCount;
  }
  if (resolvedTupleCursor != db.resolvedFunctionalTupleSetTuples.size() ||
      resolvedTupleComponentCursor !=
          db.resolvedFunctionalTupleSetComponents.size())
    return fail(Status::InvalidReference, "resolved_functional_tuple_ranges");
  if (!std::is_sorted(db.resolvedFunctionalTupleSets.begin(),
                      db.resolvedFunctionalTupleSets.end(),
                      [](const auto &a, const auto &b) {
                        return std::tie(a.type, a.configuration, a.id) <
                               std::tie(b.type, b.configuration, b.id);
                      }))
    return fail(Status::UnsortedOrDuplicate,
                "resolved_functional_tuple_set_order");

  IndexSet<std::tuple<uint64_t, Digest, uint64_t, uint64_t>> bindingKeys;
  for (const auto &binding : db.resolvedCrossSelectorBindings) {
    auto node = nodesByID.find(binding.node);
    auto set = resolvedValueSets.find(
        {binding.type, binding.configuration, binding.valueSet});
    auto cross = resolvedItems.find(
        {binding.type, binding.configuration, binding.cross});
    auto tupleSet = resolvedTupleSets.find(
        {binding.type, binding.configuration, binding.tupleSet});
    bool hasMatchSubject =
        node != nodesByID.end() &&
        (node->second->withExpression || node->second->predicateRoot ||
         node->second->constructionExpression || node->second->tupleSet);
    bool wideMatches = binding.flags & ResolvedCrossSelectorWideMatches;
    auto wideValue = resolvedMatchesValues.find(
        {binding.type, binding.configuration, binding.node});
    bool validMatches =
        (binding.matchesPolicy == CrossMatchesPolicy::None &&
         binding.matchesCount == 0 && !hasMatchSubject && !wideMatches) ||
        (binding.matchesPolicy == CrossMatchesPolicy::Count &&
         hasMatchSubject &&
         (wideMatches ? !binding.matchesCount : binding.matchesCount != 0)) ||
        (binding.matchesPolicy == CrossMatchesPolicy::All &&
         binding.matchesCount == 0 && hasMatchSubject && !wideMatches);
    bool needsTuple =
        node != nodesByID.end() &&
        ((node->second->withExpression &&
          !(node->second->flags & CrossSelectorScalarWith)) ||
         node->second->constructionExpression || node->second->tupleSet);
    bool needsValueSet = node != nodesByID.end() && node->second->valueSet &&
                         (findValueSet(node->second->valueSet)->flags &
                          FunctionalValueSetNeedsResolution);
    if (!hasConfiguration(binding.type, binding.configuration) ||
        cross == resolvedItems.end() ||
        cross->second->kind != FunctionalItemKind::Cross ||
        node == nodesByID.end() ||
        node->second->cross != cross->second->templateItem ||
        (needsValueSet != (binding.valueSet != 0)) ||
        (binding.valueSet &&
         (set == resolvedValueSets.end() ||
          set->second->templateValueSet != node->second->valueSet ||
          set->second->role !=
              ResolvedFunctionalValueSetRole::SelectorIntersection ||
          set->second->ownerSelector != binding.node)) ||
        (needsTuple != (binding.tupleSet != 0)) ||
        (binding.tupleSet && tupleSet == resolvedTupleSets.end()) ||
        (binding.tupleSet && tupleSet->second->selector != binding.node) ||
        binding.withExpression != node->second->withExpression ||
        !validMatches ||
        (wideMatches != (wideValue != resolvedMatchesValues.end())) ||
        (wideMatches && wideValue->second->item != binding.cross) ||
        (node->second->matchesPolicy == CrossMatchesPolicy::Count &&
         !node->second->matchesExpression &&
         (binding.matchesPolicy != CrossMatchesPolicy::Count ||
          binding.matchesCount != node->second->matchesCount)) ||
        (node->second->matchesPolicy == CrossMatchesPolicy::All &&
         binding.matchesPolicy != CrossMatchesPolicy::All) ||
        (binding.flags &
         ~(ResolvedCrossSelectorScalarWith | ResolvedCrossSelectorScalarTrue |
           ResolvedCrossSelectorSymbolicWith |
           ResolvedCrossSelectorWideMatches)) ||
        (bool(binding.flags & ResolvedCrossSelectorSymbolicWith) !=
         bool(node->second->predicateRoot)) ||
        (bool(binding.flags & ResolvedCrossSelectorScalarWith) !=
         bool(node->second->flags & CrossSelectorScalarWith)) ||
        ((binding.flags & ResolvedCrossSelectorScalarTrue) &&
         !(binding.flags & ResolvedCrossSelectorScalarWith)) ||
        !bindingKeys
             .emplace(binding.type, binding.configuration, binding.cross,
                      binding.node)
             .second)
      return fail(Status::InvalidReference, "resolved_cross_selector_binding");
    if (wideMatches)
      ++resolvedValueSetConsumers[{binding.type, binding.configuration,
                                   wideValue->second->id}];
    if (binding.valueSet)
      ++resolvedValueSetConsumers[{binding.type, binding.configuration,
                                   binding.valueSet}];
    if (binding.flags & ResolvedCrossSelectorSymbolicWith) {
      auto leaves = predicateLeaves.find(binding.node);
      if (leaves != predicateLeaves.end())
        for (const auto *leaf : leaves->second) {
          auto value =
              resolvedPredicateValues.find({binding.type, binding.configuration,
                                            binding.node, leaf->ordinal});
          if (value == resolvedPredicateValues.end() ||
              value->second->item != binding.cross)
            return fail(Status::InvalidReference,
                        "resolved_cross_predicate_value.completeness");
          ++resolvedValueSetConsumers[{binding.type, binding.configuration,
                                       value->second->id}];
        }
    }
  }
  if (!std::is_sorted(
          db.resolvedCrossSelectorBindings.begin(),
          db.resolvedCrossSelectorBindings.end(),
          [](const auto &a, const auto &b) {
            return std::tie(a.type, a.configuration, a.cross, a.node) <
                   std::tie(b.type, b.configuration, b.cross, b.node);
          }) ||
      std::adjacent_find(
          db.resolvedCrossSelectorBindings.begin(),
          db.resolvedCrossSelectorBindings.end(),
          [](const auto &a, const auto &b) {
            return std::tie(a.type, a.configuration, a.cross, a.node) ==
                   std::tie(b.type, b.configuration, b.cross, b.node);
          }) != db.resolvedCrossSelectorBindings.end())
    return fail(Status::UnsortedOrDuplicate,
                "resolved_cross_selector_binding_order");
  for (const auto &[key, cross] : resolvedItems) {
    if (cross->kind != FunctionalItemKind::Cross)
      continue;
    for (const auto &node : lookupRows(nodesByCross, cross->templateItem)) {
      if (node.cross != cross->templateItem)
        continue;
      const FunctionalValueSet *set =
          node.valueSet ? findValueSet(node.valueSet) : nullptr;
      bool needsBinding =
          node.withExpression || node.predicateRoot ||
          node.constructionExpression || node.tupleSet ||
          node.matchesExpression ||
          (set && (set->flags & FunctionalValueSetNeedsResolution));
      if (needsBinding != (bindingKeys.count({cross->type, cross->configuration,
                                              cross->id, node.id}) != 0))
        return fail(Status::InvalidReference,
                    "resolved_cross_selector_binding.completeness");
    }
  }

  for (const auto &[key, set] : resolvedValueSets)
    if (resolvedValueSetConsumers[key] != 1)
      return fail(Status::InvalidReference,
                  "resolved_functional_value_set.consumer");

  for (const auto &configuration : db.functionalConfigurations)
    if (computeConfigurationBundleDigest(
            db, configurationIndex, configuration.type,
            configuration.configuration,
            /*includeResolvedIDs=*/false) != configuration.configuration)
      return fail(Status::FingerprintMismatch,
                  "functional_configuration.digest",
                  "type " + std::to_string(configuration.type));
  return Status::Ok;
}

Status DatabaseValidator::checkSparseCrossTuples() {
  using SparseKey = std::tuple<UUID, uint64_t, uint64_t, std::vector<uint64_t>>;
  std::optional<SparseKey> previousSparseKey;
  IndexMap<std::tuple<UUID, uint64_t, uint64_t>, uint64_t>
      sparseAutomaticTupleCounts;
  size_t sparseComponentCursor = 0;
  for (const auto &tuple : db.sparseCrossTuples) {
    auto instance = instances.find({tuple.run, tuple.instance});
    const FunctionalItem *cross = findItem(tuple.cross);
    auto targets = targetsByCross.find(tuple.cross);
    const auto *resolvedCross =
        instance == instances.end()
            ? nullptr
            : lookupRecord(resolvedItemsByTemplate,
                           std::make_tuple(instance->second->type,
                                           instance->second->configuration,
                                           tuple.cross));
    const auto *resolvedPlan =
        !resolvedCross
            ? nullptr
            : lookupRecord(crossPlansByKey,
                           std::make_tuple(instance->second->type,
                                           instance->second->configuration,
                                           resolvedCross->id));
    if (instance == instances.end() || !cross ||
        cross->kind != FunctionalItemKind::Cross ||
        cross->type != instance->second->type || !resolvedCross ||
        !resolvedPlan ||
        resolvedPlan->retainAutoPolicy != CrossRetainAutoPolicy::Retain ||
        !resolvedPlan->automaticBinCountLimbCount ||
        targets == targetsByCross.end() ||
        tuple.firstComponent != sparseComponentCursor ||
        tuple.componentCount != targets->second.size() ||
        !checkedRange(tuple.firstComponent, tuple.componentCount,
                      db.sparseCrossTupleComponents.size()) ||
        (tuple.flags & ~SparseCrossTupleOverflow) != 0)
      return fail(Status::InvalidReference, "sparse_cross_tuple");
    std::vector<uint64_t> components;
    components.reserve(tuple.componentCount);
    for (uint32_t ordinal = 0; ordinal != tuple.componentCount; ++ordinal) {
      uint64_t binID =
          db.sparseCrossTupleComponents[tuple.firstComponent + ordinal];
      auto bin = resolvedBins.find(
          {instance->second->type, instance->second->configuration, binID});
      const auto *expectedTarget =
          lookupRecord(resolvedItemsByTemplate,
                       std::make_tuple(instance->second->type,
                                       instance->second->configuration,
                                       targets->second[ordinal]));
      if (bin == resolvedBins.end() || !expectedTarget ||
          bin->second->item != expectedTarget->id ||
          (bin->second->flags &
           (FunctionalBinDefault | FunctionalBinDefaultSequence |
            FunctionalBinIgnore | FunctionalBinIllegal | FunctionalBinEmpty)))
        return fail(Status::InvalidReference, "sparse_cross_tuple.component");
      components.push_back(binID);
    }
    uint64_t automaticNode = resolvedPlan->rootNode;
    for (uint32_t ordinal = 0; ordinal != components.size(); ++ordinal) {
      auto node = automaticNodesByID.find({instance->second->type,
                                           instance->second->configuration,
                                           resolvedPlan->cross, automaticNode});
      if (node == automaticNodesByID.end())
        return fail(Status::InvalidReference,
                    "sparse_cross_tuple.automatic_membership");
      const auto *edge = lookupRecord(
          automaticEdgesByKey,
          AutomaticEdgeKey{instance->second->type,
                           instance->second->configuration, resolvedPlan->cross,
                           automaticNode, components[ordinal]});
      bool finalComponent = ordinal + 1 == components.size();
      if (!edge || (finalComponent != (edge->child == 0)))
        return fail(Status::InvalidReference,
                    "sparse_cross_tuple.automatic_membership");
      automaticNode = edge->child;
    }
    SparseKey key{tuple.run, tuple.instance, tuple.cross,
                  std::move(components)};
    if (previousSparseKey && !(*previousSparseKey < key))
      return fail(Status::UnsortedOrDuplicate, "sparse_cross_tuple.order");
    previousSparseKey = std::move(key);
    ++sparseAutomaticTupleCounts[{tuple.run, tuple.instance, tuple.cross}];
    sparseComponentCursor += tuple.componentCount;
  }
  if (sparseComponentCursor != db.sparseCrossTupleComponents.size())
    return fail(Status::InvalidReference, "sparse_cross_tuple.component_range");
  for (const auto &[key, count] : sparseAutomaticTupleCounts) {
    auto instance = instances.find({std::get<0>(key), std::get<1>(key)});
    const auto *resolvedCross = lookupRecord(
        resolvedItemsByTemplate,
        std::make_tuple(instance->second->type, instance->second->configuration,
                        std::get<2>(key)));
    const auto *plan = lookupRecord(
        crossPlansByKey,
        std::make_tuple(instance->second->type, instance->second->configuration,
                        resolvedCross->id));
    if (plan->automaticBinCountLimbCount == 1 &&
        count > db.resolvedCrossAutomaticBinCountLimbs
                    [plan->firstAutomaticBinCountLimb])
      return fail(Status::InvalidReference,
                  "sparse_cross_tuple.automatic_membership");
  }
  return Status::Ok;
}

Status DatabaseValidator::checkCountersAndIllegalBins() {
  IndexSet<std::tuple<UUID, uint32_t, uint64_t, uint64_t, uint32_t>>
      counterKeys;
  for (const auto &v : db.counters) {
    const auto *toggle = v.metric == MetricKind::Toggle
                             ? lookupRecord(toggleObjectsByID, v.entity)
                             : nullptr;
    bool validFunctionalInstance = false;
    if (v.metric == MetricKind::Functional) {
      auto instance = instances.find({v.run, v.instance});
      if (instance != instances.end()) {
        auto bin =
            resolvedBins.find({instance->second->type,
                               instance->second->configuration, v.entity});
        validFunctionalInstance = bin != resolvedBins.end();
      }
    }
    uint64_t requiredRunFlag =
        v.metric == MetricKind::Line         ? RunContainsLine
        : v.metric == MetricKind::Toggle     ? RunContainsToggle
        : v.metric == MetricKind::Functional ? RunContainsFunctional
        : v.metric == MetricKind::Assertion  ? RunContainsAssertion
        : v.metric == MetricKind::FSM        ? RunContainsFSM
                                             : uint64_t{0};
    if (!knownMetric(static_cast<uint32_t>(v.metric)) || !runs.count(v.run) ||
        !(runFlags.at(v.run) & requiredRunFlag) ||
        (v.metric != MetricKind::Functional &&
         !entityFor(v.metric, v.entity)) ||
        ((v.metric == MetricKind::Line || v.metric == MetricKind::Assertion ||
          v.metric == MetricKind::FSM) &&
         (v.subindex != 0 || v.instance != 0)) ||
        (v.metric == MetricKind::Toggle &&
         (!toggle || toggle->bitWidth > UINT32_MAX / 4 ||
          v.subindex >= toggle->bitWidth * 4 || v.instance != 0)) ||
        (v.metric == MetricKind::Functional &&
         (v.subindex != 0 || !v.instance || !validFunctionalInstance)) ||
        (v.flags & ~uint32_t{1}) != 0)
      return fail(Status::InvalidReference, "counter");
    if (!counterKeys
             .emplace(v.run, static_cast<uint32_t>(v.metric), v.entity,
                      v.instance, v.subindex)
             .second)
      return fail(Status::UnsortedOrDuplicate, "counter");
  }
  if (!std::is_sorted(
          db.counters.begin(), db.counters.end(),
          [](const auto &a, const auto &b) {
            return std::tie(a.run, a.metric, a.entity, a.instance, a.subindex) <
                   std::tie(b.run, b.metric, b.entity, b.instance, b.subindex);
          }))
    return fail(Status::UnsortedOrDuplicate, "counter_order");
  IndexSet<std::tuple<UUID, uint64_t, uint64_t, uint64_t>> illegalKeys;
  for (const auto &v : db.illegalBinDiagnostics) {
    auto instance = instances.find({v.run, v.instance});
    const ResolvedFunctionalBin *bin = nullptr;
    if (instance != instances.end()) {
      auto found = resolvedBins.find(
          {instance->second->type, instance->second->configuration, v.bin});
      if (found != resolvedBins.end())
        bin = found->second;
    }
    if (!runs.count(v.run) || !v.instance || !bin ||
        !(bin->flags & FunctionalBinIllegal) || !v.count || !text(v.message) ||
        (v.flags & ~IllegalBinDiagnosticOverflow) != 0 ||
        !illegalKeys.emplace(v.run, v.instance, v.bin, v.simulationTime).second)
      return fail(Status::InvalidReference, "illegal_bin");
  }
  if (!std::is_sorted(
          db.illegalBinDiagnostics.begin(), db.illegalBinDiagnostics.end(),
          [](const auto &a, const auto &b) {
            return std::tie(a.run, a.instance, a.bin, a.simulationTime) <
                   std::tie(b.run, b.instance, b.bin, b.simulationTime);
          }))
    return fail(Status::UnsortedOrDuplicate, "illegal_bin_order");
  return Status::Ok;
}

Status DatabaseValidator::checkSchemaFingerprint() {
  Digest actual = computeSchemaFingerprint(db);
  Digest zero{};
  if (db.schemaFingerprint != zero && db.schemaFingerprint != actual)
    return fail(Status::FingerprintMismatch, "schema_fingerprint");
  return Status::Ok;
}

Status DatabaseValidator::run() {
  collectTemplateBinKinds();
  if (Status status = checkHeaderAndSourceFiles(); status != Status::Ok)
    return status;
  if (Status status = checkScopes(); status != Status::Ok)
    return status;
  if (Status status = checkCodeCoverage(); status != Status::Ok)
    return status;
  if (Status status = checkFunctionalTypes(); status != Status::Ok)
    return status;
  if (Status status = checkValueSets(); status != Status::Ok)
    return status;
  if (Status status = checkTypeDescriptors(); status != Status::Ok)
    return status;
  if (Status status = checkFormalsAndExpressions(); status != Status::Ok)
    return status;
  if (Status status = checkBinAndOptionPlans(); status != Status::Ok)
    return status;
  if (Status status = checkTransitionPrograms(); status != Status::Ok)
    return status;
  if (Status status = checkCrossPlans(); status != Status::Ok)
    return status;
  if (Status status = checkCrossSelectors(); status != Status::Ok)
    return status;
  if (Status status = checkTupleSetsAndSourceRanges(); status != Status::Ok)
    return status;
  if (Status status = checkExclusionsRunsAndInstances(); status != Status::Ok)
    return status;
  if (Status status = checkResolvedInstanceOptions(); status != Status::Ok)
    return status;
  if (Status status = checkResolvedItemsAndBins(); status != Status::Ok)
    return status;
  if (Status status = checkConfigurationOptions(); status != Status::Ok)
    return status;
  if (Status status = checkResolvedValueSets(); status != Status::Ok)
    return status;
  if (Status status = checkResolvedBinPlans(); status != Status::Ok)
    return status;
  if (Status status = checkResolvedBinGroups(); status != Status::Ok)
    return status;
  if (Status status = checkResolvedTransitions(); status != Status::Ok)
    return status;
  if (Status status = checkResolvedCrossPlans(); status != Status::Ok)
    return status;
  if (Status status = checkResolvedTupleSetsAndBindings(); status != Status::Ok)
    return status;
  if (Status status = checkSparseCrossTuples(); status != Status::Ok)
    return status;
  if (Status status = checkCountersAndIllegalBins(); status != Status::Ok)
    return status;
  if (Status status = checkSchemaFingerprint(); status != Status::Ok)
    return status;
  if (diagnostic)
    *diagnostic = {};
  return Status::Ok;
}

} // namespace

Status validate(const Database &db, Diagnostic *diagnostic) {
  return DatabaseValidator(db, diagnostic).run();
}

} // namespace talos::coverage
