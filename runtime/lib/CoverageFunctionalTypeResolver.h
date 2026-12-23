//===- CoverageFunctionalTypeResolver.h - Static type resolver --*- C++ -*-===//
//
// FunctionalTypeResolver resolves one static functional coverage type for an
// instance's construction values; its sections are defined in
// CoverageFunctionalTypeResolver.cpp, CoverageFunctionalBins.cpp and
// CoverageFunctionalCrosses.cpp. This header also declares what only those
// files share.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_COVERAGEFUNCTIONALTYPERESOLVER_H
#define TALOS_RUNTIME_LIB_COVERAGEFUNCTIONALTYPERESOLVER_H

#include "CoverageShared.h"

namespace talos::runtime::coverage {

// Resolves one static functional coverage type for the construction
// expressions of an instance: run() builds the resolved item, bin, value-set,
// transition, cross and tuple rows, fingerprints the configuration, and
// publishes the rows into `destination` unless that configuration is already
// there. With `prepared`, it records the selection index instead.
class FunctionalTypeResolver {
public:
  FunctionalTypeResolver(talos_rt_context *context,
                         talos::coverage::Database &destination,
                         uint64_t typeID,
                         const talos_rt_functional_value_v1 *expressions,
                         uint64_t expressionCount,
                         talos::coverage::Digest &resolvedConfiguration,
                         const FunctionalCoverageConstructionSchemas &templates,
                         PreparedFunctionalConstruction *prepared,
                         const talos::coverage::Database *sourceSchema)
      : context(context), destination(destination), typeID(typeID),
        expressions(expressions), expressionCount(expressionCount),
        resolvedConfiguration(resolvedConfiguration), prepared(prepared),
        schema(sourceSchema ? *sourceSchema : destination),
        itemIDs{templates.itemIDs, {}}, binIDs{templates.binIDs, {}},
        valueSetIDs{templates.valueSetIDs, {}} {}
  talos_rt_status run();

private:
  // The sections of run(), in order.

  // The type's template items and bins, the construction expression values, and
  // the schema rows by ID.
  talos_rt_status indexTemplates();
  // The type and item options, with procedural option overrides.
  talos_rt_status resolveOptions();
  // The template bins: their expansions, value sets, transition programs and
  // array plans.
  talos_rt_status resolveBins();
  // One template bin: a cross bin, a transition bin, or a state bin with its
  // expansions and value sets.
  talos_rt_status resolveBin(const talos::coverage::FunctionalBin *bin);
  // A transition bin: its alternatives, their expansions and value sets.
  talos_rt_status
  resolveTransitionBin(const talos::coverage::FunctionalBin *bin,
                       IndexMap<uint64_t, uint64_t>::iterator item);
  // Default bin arrays, over their owners' value-set domains.
  talos_rt_status resolveDefaultArrays();
  // Automatic bins of the coverpoints without user-defined bins.
  talos_rt_status addAutomaticBins();
  // Point bins packed by group in item and declaration order; cross bins after
  // them.
  talos_rt_status packBinGroups();
  // Cross selector bindings and tuple sets.
  talos_rt_status resolveCrossSelectors();
  // Value sets with their atoms and limbs, in canonical order.
  talos_rt_status packValueSets();
  // The zero-key bundle: the resolved rows over the schema, its set queries,
  // and the statically empty bins.
  talos_rt_status fingerprintRows();
  // With `prepared`: hands it the bundle and its set queries, with the bins by
  // item and the match counts a selection needs.
  talos_rt_status recordPreparedConstruction();
  // Cross bins over the point bins, cross plans and automatic cross nodes.
  talos_rt_status resolveCrosses();
  // The configuration fingerprint; the rows go into `destination` unless it has
  // that configuration.
  talos_rt_status publish();

  talos_rt_context *context;
  talos::coverage::Database &destination;
  uint64_t typeID;
  const talos_rt_functional_value_v1 *expressions;
  uint64_t expressionCount;
  talos::coverage::Digest &resolvedConfiguration;
  PreparedFunctionalConstruction *prepared;

  // The schema, the type's template bins and schema rows by ID, the
  // construction expressions, and the resolved rows that later sections fill.
  const talos::coverage::Database &schema;
  FunctionalIdentityReservations itemIDs, binIDs, valueSetIDs;
  std::vector<talos::coverage::ResolvedFunctionalItem> resolvedItemRows;
  IndexMap<uint64_t, size_t> resolvedItemPositions;
  IndexMap<uint64_t, uint64_t> resolvedItems;
  std::vector<const talos::coverage::FunctionalBin *> templateBins;
  struct PendingSet {
    talos::coverage::ResolvedFunctionalValueSet set;
    std::vector<talos::coverage::ResolvedFunctionalValueAtom> atoms;
    std::vector<talos::coverage::ResolvedFunctionalValueLimb> limbs;
  };
  struct PendingAtom {
    talos::coverage::ResolvedFunctionalValueAtom atom;
    std::vector<talos::coverage::ResolvedFunctionalValueLimb> limbs;
  };
  struct PendingDefaultArray {
    const talos::coverage::FunctionalBin *bin = nullptr;
    const talos::coverage::FunctionalBinPlan *plan = nullptr;
    uint64_t item = 0;
    uint64_t firstBinID = 0;
    uint32_t groupIndex = 0;
  };
  std::vector<talos::coverage::ResolvedFunctionalBin> resolvedBinRows;
  std::vector<talos::coverage::ResolvedFunctionalBin> resolvedCrossBinRows;
  std::vector<talos::coverage::ResolvedFunctionalBinPlan> resolvedPlanRows;
  std::vector<talos::coverage::ResolvedFunctionalBinGroup> resolvedGroupRows;
  std::vector<talos::coverage::ResolvedTransitionStep>
      resolvedTransitionStepRows;
  std::vector<talos::coverage::ResolvedTransitionAlternative>
      resolvedTransitionAlternativeRows;
  std::vector<talos::coverage::ResolvedTransitionExpansionGroup>
      resolvedTransitionExpansionGroupRows;
  std::vector<PendingSet> pendingSets;
  std::vector<PendingDefaultArray> pendingDefaultArrays;
  IndexMap<uint64_t, uint32_t> nextResolvedBinOrdinal;
  IndexSet<uint64_t> transitionAlternativeIDs;
  IndexMap<uint64_t, const talos_rt_functional_value_v1 *> expressionValues;
  IndexMap<uint64_t, const talos::coverage::FunctionalExpression *>
      expressionSchemas;
  IndexMap<uint64_t, const talos::coverage::FunctionalExpression *>
      coverpointSamples;
  IndexMap<uint64_t, std::vector<const talos::coverage::FunctionalExpression *>>
      binWithExpressions;
  IndexMap<uint64_t, const talos::coverage::CrossPlan *> templateCrossPlans;
  IndexMap<uint64_t, const talos::coverage::FunctionalBinPlan *> binPlans;
  IndexMap<uint64_t, const talos::coverage::TransitionProgram *>
      transitionPrograms;
  IndexMap<uint64_t, const talos::coverage::FunctionalValueSet *> valueSets;
  IndexSet<uint64_t> suppressAutomaticBins;

  // Configuration options, per item and for the group.
  std::vector<talos::coverage::FunctionalConfigurationOption>
      configurationOptionRows;
  IndexMap<uint64_t, uint64_t> itemAtLeast;
  IndexMap<uint64_t, uint64_t> itemAutoBinMax;
  IndexMap<uint64_t, bool> itemCrossRetainAutoBins;
  IndexMap<uint64_t, double> itemRealInterval;
  std::optional<uint64_t> groupAtLeast;
  std::optional<uint64_t> groupAutoBinMax;
  std::optional<bool> groupCrossRetainAutoBins;
  bool groupDistributeFirst = false;
  double groupRealInterval = 1.0;

  // The bin record limit.
  static constexpr uint64_t binRecordLimit =
      std::min<uint64_t>(UINT32_MAX, talos::coverage::ParseLimits{}.maxRecords);

  // Resolved cross selector bindings and tuple sets.
  std::vector<talos::coverage::ResolvedCrossSelectorBinding>
      resolvedSelectorBindingRows;
  std::vector<talos::coverage::ResolvedFunctionalTupleSet> resolvedTupleSetRows;
  std::vector<talos::coverage::ResolvedFunctionalTuple> resolvedTupleRows;
  std::vector<talos::coverage::ResolvedFunctionalTupleComponent>
      resolvedTupleComponentRows;

  // Resolved value sets, atoms and limbs.
  std::vector<talos::coverage::ResolvedFunctionalValueSet> resolvedSetRows;
  std::vector<talos::coverage::ResolvedFunctionalValueAtom> resolvedAtomRows;
  std::vector<talos::coverage::ResolvedFunctionalValueLimb> resolvedLimbRows;

  // The zero-key bundle the configuration fingerprint is derived over, where
  // each resolved table starts in it, its set queries and transition
  // exclusions.
  talos::coverage::Database fingerprintLocal;
  std::unique_ptr<talos::coverage::Database> fingerprintOwned;
  talos::coverage::Database *fingerprintInput = nullptr;
  uint32_t binBase;
  uint32_t atomBase;
  uint32_t limbBase;
  uint32_t transitionStepBase;
  uint32_t transitionAlternativeBase;
  uint32_t tupleBase;
  uint32_t tupleComponentBase;
  std::unique_ptr<FunctionalCoverageSetQueryIndex> queryStorage;
  FunctionalCoverageSetQueryIndex *setQueries = nullptr;
  std::unordered_set<uint64_t> suppressedTransitionAlternatives;

  // Resolved cross plans and automatic cross nodes, and where they start in the
  // bundle.
  std::vector<talos::coverage::ResolvedCrossPlan> resolvedCrossPlanRows;
  std::vector<uint64_t> resolvedCrossCountLimbs;
  std::vector<talos::coverage::ResolvedCrossAutomaticNode>
      resolvedCrossNodeRows;
  std::vector<talos::coverage::ResolvedCrossAutomaticEdge>
      resolvedCrossEdgeRows;
  uint32_t crossCountBase;
  uint32_t crossEdgeBase;

  // Lookups, effective options and pending-set packing that several sections
  // use.
  template <typename Index> static auto lookup(const Index &index, uint64_t id);
  const talos_rt_functional_value_v1 *expressionValue(uint64_t id) const;
  const talos::coverage::FunctionalExpression *
  expressionSchema(uint64_t id) const;
  std::optional<double>
  decodeRealBound(const talos_rt_functional_value_v1 &value,
                  uint64_t expressionID, bool &hasUnknown) const;
  uint64_t effectiveAtLeast(uint64_t item) const;
  uint64_t effectiveAutoBinMax(uint64_t item) const;
  bool effectiveCrossRetainAutoBins(uint64_t item) const;
  double effectiveRealInterval(uint64_t item) const;
  static PendingSet packPendingSet(const PendingSet &base,
                                   const std::vector<PendingAtom> &atoms,
                                   uint64_t setID, uint64_t binID,
                                   uint32_t expansionOrdinal);

  // Value-set and transition helpers of the bins.
  static std::vector<PendingAtom> unpackPendingAtoms(const PendingSet &pending);
  bool decodeTransitionBound(uint64_t expressionID, uint64_t &bound) const;
  /// Whether the step is well formed. `positive` tells whether its bounds are a
  /// range of positive numbers.
  bool resolveTransitionBounds(const talos::coverage::TransitionStep &step,
                               uint64_t &lowerBound, uint64_t &upperBound,
                               bool &positive) const;
  talos_rt_status
  resolveTransitionAtom(const talos::coverage::FunctionalValueAtom &atom,
                        const talos::coverage::FunctionalValueSet &set,
                        bool wildcard, std::vector<PendingAtom> &result) const;
};

template <typename Index>
auto FunctionalTypeResolver::lookup(const Index &index, uint64_t id) {
  auto entry = index.find(id);
  return entry == index.end() ? nullptr : entry->second;
}

} // namespace talos::runtime::coverage

#endif // TALOS_RUNTIME_LIB_COVERAGEFUNCTIONALTYPERESOLVER_H
