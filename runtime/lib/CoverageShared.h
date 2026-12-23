//===- CoverageShared.h - Shared coverage declarations ----------*- C++ -*-===//
//
// Coverage.cpp is split into topic files (Coverage<Topic>.cpp); the types,
// constants and functions that more than one of them uses are declared here,
// in namespace talos::runtime::coverage (alias coverage). A topic file
// defines the functions it shares by their qualified name (coverage::name).
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_COVERAGESHARED_H
#define TALOS_RUNTIME_LIB_COVERAGESHARED_H

#include "ContainerStorageInternal.h"
#include "RuntimeInternal.h"

#include "../../lib/Coverage/CoverageCountProjectionIndex.h"
#include "../../lib/Coverage/CoverageDecisionIndex.h"
#include "../../lib/Coverage/CoverageIndex.h"
#include "../../lib/Coverage/CoveragePredicateIndex.h"
#include "../../lib/Coverage/CoverageTransitionIndex.h"
#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "talos/Runtime/StableHash.h"

#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iterator>
#include <limits>
#include <numeric>
#include <set>
#include <stdexcept>
#include <thread>

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif

// Sampling retains only the immutable label graph and numeric bin ordinals.
// Constructor query indexes and temporary value projections can be released.
struct FunctionalCoverageCrossSelection {
  using Graph = talos::coverage::detail::DecisionIndex;
  using Index = talos::coverage::detail::IndexMap<uint64_t, uint32_t>;
  std::shared_ptr<const Graph> graph;
  std::vector<Index> bins;
  std::vector<std::pair<uint32_t, uint32_t>> variables;
  bool matches(Graph::Root root, const std::vector<uint64_t> &tuple) const {
    if (tuple.size() != bins.size())
      return false;
    std::vector<uint32_t> ordinals(tuple.size());
    for (size_t axis = 0; axis != tuple.size(); ++axis) {
      auto bin = bins[axis].find(tuple[axis]);
      if (bin == bins[axis].end())
        return false;
      ordinals[axis] = bin->second;
    }
    while (root > 1) {
      const auto [axis, bit] = variables[graph->variable(root)];
      if (axis >= ordinals.size())
        return false;
      root = graph->child(root, (ordinals[axis] >> bit) & 1);
    }
    return root == 1;
  }
};

// Templates are partitioned once. A constructor then touches only its type's
// static rows and its newly resolved bundle, independent of earlier instances.
struct FunctionalCoverageConstructionSchemas {
  talos::coverage::Digest schemaFingerprint{};
  talos::coverage::detail::TypeHierarchyIndex hierarchy;
  talos::coverage::detail::IndexMap<
      uint64_t, std::shared_ptr<const talos::coverage::Database>>
      types;
  talos::coverage::detail::IndexMap<uint64_t,
                                    talos::coverage::FunctionalContainerType>
      containerTypes;
  talos::coverage::detail::IndexMap<uint64_t,
                                    talos::coverage::FunctionalAggregateType>
      aggregateTypes;
  talos::coverage::detail::IndexMap<uint64_t,
                                    talos::coverage::FunctionalClassType>
      classTypes;
  talos::coverage::detail::IndexMap<uint64_t, uint64_t> virtualInterfaceTypes;
  talos::coverage::detail::IndexMap<uint64_t, uint64_t> virtualInterfaceScopes;
  talos::coverage::detail::IndexMap<uint64_t, uint64_t> formalValueTypes;
  talos::coverage::detail::IndexSet<uint64_t> itemIDs, binIDs, valueSetIDs;
  talos::coverage::detail::IndexMap<uint64_t, talos::coverage::FunctionalItem>
      items;
  using TypeProfile = talos::coverage::detail::IndexMap<
      std::tuple<talos::coverage::FunctionalConfigurationOptionOwnerKind,
                 uint64_t, talos::coverage::FunctionalConfigurationOptionKind>,
      std::tuple<talos::coverage::FunctionalConfigurationValueKind, uint64_t,
                 std::string>>;
  talos::coverage::detail::IndexMap<uint64_t, TypeProfile> loadedTypeProfiles;
};

struct FunctionalCoverageConfigurationSchemas {
  const talos::coverage::Database *source = nullptr;
  talos::coverage::detail::IndexMap<
      FunctionalCoverageTypeKey,
      std::shared_ptr<const talos::coverage::Database>>
      configurations;
};

/// Coverpoint width identifies the length of an exact key. The usual
/// one- and two-limb samples need no buffer allocation.
struct FunctionalExactValueKey {
  explicit FunctionalExactValueKey(uint32_t width)
      : size(1 + 2 * ((uint64_t(width) + 63) / 64)) {
    if (size > inlineWords.size())
      wideWords.resize(size);
    words()[0] = width;
  }

  void setLimb(size_t index, uint64_t aval, uint64_t bval) {
    words()[1 + 2 * index] = aval;
    words()[2 + 2 * index] = bval;
  }

  const uint64_t *begin() const {
    return wideWords.empty() ? inlineWords.data() : wideWords.data();
  }
  const uint64_t *end() const { return begin() + size; }

private:
  uint64_t *words() {
    return wideWords.empty() ? inlineWords.data() : wideWords.data();
  }

  size_t size;
  std::array<uint64_t, 5> inlineWords{};
  std::vector<uint64_t> wideWords;
};

namespace talos::coverage::detail {
template <> struct IndexKey<::FunctionalExactValueKey> {
  template <typename Bytes>
  static void append(Bytes &bytes, const ::FunctionalExactValueKey &key) {
    for (uint64_t word : key)
      IndexKey<uint64_t>::append(bytes, word);
  }
};
} // namespace talos::coverage::detail

/// How step `ordinal` of a resolved transition repeats. The steps of one that
/// unrolls the repetitions of its definition repeat a fixed number of times.
inline talos::coverage::TransitionRepetitionKind resolvedTransitionRepetition(
    const std::vector<talos::coverage::TransitionStep> &steps,
    const talos::coverage::TransitionAlternative &definition,
    const talos::coverage::ResolvedTransitionAlternative &alternative,
    uint32_t ordinal) {
  if (alternative.stepCount != definition.stepCount)
    return talos::coverage::TransitionRepetitionKind::Consecutive;
  return steps[definition.firstStep + ordinal].repetition;
}

struct FunctionalCoverageQueryMetadata {
  struct SampleTransition {
    const talos::coverage::ResolvedTransitionAlternative *resolved = nullptr;
    const talos::coverage::TransitionAlternative *definition = nullptr;
    size_t bin = 0;
    size_t activeSlot = 0;
  };
  struct SampleItem {
    uint64_t transitionLengthLimit = 0;
    size_t value = SIZE_MAX;
    size_t iff = SIZE_MAX;
    std::vector<SampleTransition> transitions;
    talos::coverage::detail::IndexMap<FunctionalExactValueKey,
                                      std::vector<size_t>> exactStateBins;
    std::vector<size_t> otherStateBins;
    std::vector<size_t> defaultTransitionBins;
  };
  size_t transitionSlotCount = 0;
  struct ConstructionOptions {
    uint64_t autoBinMax = 64;
    bool detectOverlap = false;
    bool crossRetainAutoBins = true;
    bool perInstance = false;
  };
  std::shared_ptr<const FunctionalCoverageConstructionSchemas> templates;
  ConstructionOptions groupOptions;
  std::vector<ConstructionOptions> itemOptions;
  std::vector<talos::coverage::ResolvedFunctionalItem> items;
  std::vector<talos::coverage::ResolvedFunctionalBin> bins;
  talos::coverage::detail::IndexMap<uint64_t, size_t> itemPositions;
  talos::coverage::detail::IndexMap<uint64_t, size_t> templateItemPositions;
  /// Same-name inherited selectors follow the effective aggregating item.
  /// SIZE_MAX marks ambiguity without a linear scan at every field read.
  talos::coverage::detail::IndexMap<std::pair<std::string, uint32_t>, size_t>
      inheritedItemPositions;
  talos::coverage::detail::IndexMap<uint64_t, size_t> binPositions;
  talos::coverage::detail::IndexMap<uint64_t, size_t> crossPositions;
  std::vector<std::vector<size_t>> itemBins;
  talos::coverage::detail::IndexSet<uint64_t> explicitAtLeastItems;
  /// Sample ordinals are frozen with the configuration. Optional defaults
  /// occupy their own slots even when omitted from a particular ABI batch.
  std::vector<const talos::coverage::FunctionalExpression *> sampleExpressions;
  std::vector<SampleItem> sampleItems;
  std::vector<size_t> binIffs;
  std::vector<const talos::coverage::ResolvedFunctionalValueSet *> binValueSets;
  talos::coverage::detail::IndexMap<
      uint64_t, const talos::coverage::ResolvedFunctionalValueSet *>
      valueSets;
};

struct FunctionalCoverageDiagnosticIndex {
  /// Live rows refer to the current run and instances, which enter the
  /// persisted schema only when a snapshot is assembled. Keeping them here
  /// leaves coverage_load's input database valid after an illegal-bin hit.
  std::vector<talos::coverage::IllegalBinDiagnostic> rows;
  size_t indexed = 0;
  talos::coverage::detail::IndexMap<
      std::tuple<talos::coverage::UUID, uint64_t, uint64_t, uint64_t>, size_t>
      positions;
};

struct FunctionalCoverageLoadedData {
  struct Instance {
    uint64_t typeID = 0;
    talos::coverage::Digest configuration{};
    talos::coverage::detail::IndexMap<uint64_t, uint64_t> counts;
    // Cross identities here are template IDs, shared by all configurations.
    talos::coverage::detail::IndexMap<
        uint64_t, talos::coverage::detail::IndexMap<
                      std::vector<uint64_t>, FunctionalCoverageCrossTupleState>>
        crossTuples;
    std::vector<talos::coverage::ResolvedInstanceOption> options;
    // The persisted profile is immutable until the next database load. Point
    // queries borrow this full profile using their original item ordinal.
    mutable std::shared_ptr<const FunctionalCoverageInstanceState> profile;
  };
  const talos::coverage::Database *source = nullptr;
  talos::coverage::detail::IndexMap<FunctionalCoverageTypeKey,
                                    std::vector<Instance>>
      configurations;
};

namespace talos::runtime::coverage {

inline bool isFunctionalRealValueKind(uint32_t kind) {
  return kind == TALOS_RT_FUNCTIONAL_VALUE_REAL ||
         kind == TALOS_RT_FUNCTIONAL_VALUE_SHORTREAL;
}

inline std::optional<double>
functionalRealValue(const talos_rt_functional_value_v1 &value) {
  if (!value.value || value.unknown)
    return std::nullopt;
  if (value.kind == TALOS_RT_FUNCTIONAL_VALUE_REAL && value.bit_width == 64 &&
      value.value_size == sizeof(double)) {
    double real;
    std::memcpy(&real, value.value, sizeof(real));
    return real;
  }
  if (value.kind == TALOS_RT_FUNCTIONAL_VALUE_SHORTREAL &&
      value.bit_width == 32 && value.value_size == sizeof(float)) {
    float real;
    std::memcpy(&real, value.value, sizeof(real));
    return static_cast<double>(real);
  }
  return std::nullopt;
}
using talos::coverage::detail::IndexMap;
using talos::coverage::detail::IndexSet;
using talos::coverage::detail::sortByKey;

inline int32_t saturateI32(uint64_t value) {
  return value > static_cast<uint64_t>(INT32_MAX) ? INT32_MAX
                                                  : static_cast<int32_t>(value);
}

inline uint64_t saturatingAdd(uint64_t left, uint64_t right) {
  return right > UINT64_MAX - left ? UINT64_MAX : left + right;
}

inline CoverageState *coverageState(talos_rt_context *context, bool create) {
  if (!context->coverage && create)
    context->coverage = std::make_unique<CoverageState>();
  return context->coverage.get();
}

struct CrossSelectorTerm {
  const talos::coverage::CrossSelectorNode *condition = nullptr;
  bool negated = false;
};

using CrossSelectorConjunction = std::vector<CrossSelectorTerm>;
using CrossSelectorDNF = std::vector<CrossSelectorConjunction>;

talos_rt_status
decodeCrossSelectorDNF(const talos::coverage::Database &schema,
                       const talos::coverage::CrossSelectorNode &root,
                       uint64_t alternativeLimit, CrossSelectorDNF &result,
                       bool substituteSetsWithFalse = false);

inline bool bit(const uint8_t *data, uint64_t index) {
  return (data[index / 8] >> (index % 8)) & 1;
}

talos_rt_status copyManagedCoverageString(talos_rt_string_v1 value,
                                          std::string &result);

talos::coverage::UUID makeRunUUID(talos_rt_context *context,
                                  CoverageState &coverage);

inline talos_rt_status mapCoverageStatus(talos::coverage::Status status) {
  switch (status) {
  case talos::coverage::Status::Ok:
    return TALOS_RT_OK;
  case talos::coverage::Status::OutOfMemory:
    return TALOS_RT_OUT_OF_MEMORY;
  case talos::coverage::Status::IoError:
    return TALOS_RT_IO_ERROR;
  default:
    return TALOS_RT_INVALID_DESIGN;
  }
}

using CoverageResult = FunctionalCoverageQueryResult;

struct FunctionalCoverageSetQueryIndex;
talos_rt_status
markStaticallyEmptyStateBins(talos::coverage::Database &schema, uint64_t typeID,
                             const talos::coverage::Digest &configuration,
                             FunctionalCoverageSetQueryIndex &setQueries);
talos_rt_status
deriveTransitionExclusions(const talos::coverage::Database &schema,
                           uint64_t typeID,
                           const talos::coverage::Digest &configuration,
                           std::unordered_set<uint64_t> &suppressedAlternatives,
                           std::unordered_set<uint64_t> &emptyBins,
                           FunctionalCoverageSetQueryIndex &setQueries);
bool functionalBooleanTrue(const talos_rt_functional_value_v1 &value);

struct FunctionalIdentityReservations {
  const IndexSet<uint64_t> &templates;
  IndexSet<uint64_t> resolved;

  size_t count(uint64_t id) const {
    return templates.count(id) || resolved.count(id);
  }
  void insert(uint64_t id) { resolved.insert(id); }
};

template <typename Reservations>
uint64_t resolvedFunctionalID(const char *nameSpace, uint64_t typeID,
                              uint64_t templateID, uint32_t ordinal,
                              const Reservations &occupied) {
  uint64_t hash = TALOS_STABLE_HASH_OFFSET_BASIS;
  hash = talos_stable_hash_append(hash, nameSpace, std::strlen(nameSpace));
  hash = talos_stable_hash_append_byte(hash, 0);
  hash = talos_stable_hash_append_uint_le(hash, typeID, 8);
  hash = talos_stable_hash_append_uint_le(hash, templateID, 8);
  hash = talos_stable_hash_append_uint_le(hash, ordinal, 4);
  // Stable identities are never repaired with a physical-table ordinal: a
  // collision is an invalid design, exactly like a compiler stable-ID
  // collision.  This keeps the identity invariant under unrelated insertion.
  return hash && !occupied.count(hash) ? hash : 0;
}

struct FunctionalInteger {
  bool negative = false;
  std::vector<uint64_t> magnitude;
};

inline int compareMagnitude(const std::vector<uint64_t> &left,
                            const std::vector<uint64_t> &right) {
  if (left.size() != right.size())
    return left.size() < right.size() ? -1 : 1;
  for (size_t reverse = left.size(); reverse != 0; --reverse) {
    size_t index = reverse - 1;
    if (left[index] != right[index])
      return left[index] < right[index] ? -1 : 1;
  }
  return 0;
}

int compareFunctionalInteger(const FunctionalInteger &left,
                             const FunctionalInteger &right);

inline uint64_t readLittleEndianLimb(const void *plane, uint64_t size,
                                     uint32_t ordinal) {
  uint64_t offset = uint64_t{ordinal} * 8;
  if (!plane || offset >= size)
    return 0;
  const auto *bytes = static_cast<const uint8_t *>(plane);
  uint64_t value = 0;
  for (uint32_t byte = 0; byte != 8 && offset + byte < size; ++byte)
    value |= uint64_t{bytes[offset + byte]} << (byte * 8);
  return value;
}

inline uint64_t lowBitsMask(uint64_t bitCount) {
  return bitCount >= 64 ? UINT64_MAX : (uint64_t{1} << bitCount) - uint64_t{1};
}

inline uint32_t functionalLimbCount(uint32_t bitWidth) {
  return static_cast<uint32_t>((uint64_t{bitWidth} + 63) / 64);
}

FunctionalInteger
functionalIntegerFromBits(std::vector<uint64_t> bits, uint32_t bitWidth,
                          talos::coverage::CoverageSignedness signedness);

bool decodeFunctionalInteger(const talos_rt_functional_value_v1 &descriptor,
                             talos::coverage::CoverageSignedness signedness,
                             FunctionalInteger &result, bool &hasUnknown);

struct FunctionalWildcardCube {
  uint32_t bitWidth = 0;
  talos::coverage::CoverageSignedness signedness =
      talos::coverage::CoverageSignedness::NotApplicable;
  std::vector<uint64_t> aval;
  std::vector<uint64_t> wildcard;
};

inline void setCubeBit(std::vector<uint64_t> &plane, uint32_t index,
                       bool value) {
  uint64_t mask = uint64_t{1} << (index % 64);
  if (value)
    plane[index / 64] |= mask;
  else
    plane[index / 64] &= ~mask;
}

bool decodeFunctionalWildcardCube(
    const talos_rt_functional_value_v1 &descriptor,
    talos::coverage::CoverageSignedness signedness,
    FunctionalWildcardCube &result);

FunctionalInteger wildcardCubeExtreme(const FunctionalWildcardCube &cube,
                                      bool maximum);

bool functionalIntegerRepresentable(
    const FunctionalInteger &value, uint32_t bitWidth,
    talos::coverage::CoverageSignedness signedness);

std::vector<FunctionalWildcardCube> castFunctionalWildcardCube(
    const FunctionalWildcardCube &source, uint32_t targetWidth,
    talos::coverage::CoverageSignedness targetSignedness);

FunctionalInteger functionalPowerOfTwo(uint32_t exponent, bool negative);

FunctionalInteger functionalMaximum(uint32_t bitWidth, bool isSigned);

std::vector<uint64_t> encodeFunctionalInteger(const FunctionalInteger &value,
                                              uint32_t bitWidth);

bool functionalIntegerFromReal(double source, FunctionalInteger &result);

using FunctionalMagnitude = std::vector<uint64_t>;

inline void normalizeFunctionalMagnitude(FunctionalMagnitude &value) {
  while (!value.empty() && value.back() == 0)
    value.pop_back();
}

FunctionalMagnitude addFunctionalMagnitudes(const FunctionalMagnitude &left,
                                            const FunctionalMagnitude &right);

inline uint64_t
saturatingFunctionalMagnitude(const FunctionalMagnitude &value) {
  return value.size() > 1 ? UINT64_MAX : value.empty() ? 0 : value.front();
}

long double floatingFunctionalMagnitude(const FunctionalMagnitude &value);

struct FunctionalCrossProfile {
  uint64_t atLeast = 1;
  uint64_t type = 0;
  talos::coverage::Digest configuration{};
  uint64_t cross = 0;
  uint64_t root = 0;
  uint32_t targetCount = 0;

  bool operator==(const FunctionalCrossProfile &other) const {
    return atLeast == other.atLeast && type == other.type &&
           configuration == other.configuration && cross == other.cross &&
           root == other.root && targetCount == other.targetCount;
  }
};

bool countFunctionalCrossProfileUnion(
    const talos::coverage::Database &schema,
    const std::vector<FunctionalCrossProfile> &profiles,
    FunctionalMagnitude &result);

inline bool
functionalCrossProfileContains(const talos::coverage::Database &schema,
                               const FunctionalCrossProfile &profile,
                               const std::vector<std::string> &components) {
  using namespace talos::coverage;
  if (!profile.root || profile.targetCount != components.size())
    return false;
  uint64_t nodeID = profile.root;
  for (uint32_t target = 0; target != components.size(); ++target) {
    auto node = std::find_if(schema.resolvedCrossAutomaticNodes.begin(),
                             schema.resolvedCrossAutomaticNodes.end(),
                             [&](const ResolvedCrossAutomaticNode &candidate) {
                               return candidate.type == profile.type &&
                                      candidate.configuration ==
                                          profile.configuration &&
                                      candidate.cross == profile.cross &&
                                      candidate.id == nodeID;
                             });
    if (node == schema.resolvedCrossAutomaticNodes.end() ||
        node->targetOrdinal != target ||
        uint64_t{node->firstEdge} + node->edgeCount >
            schema.resolvedCrossAutomaticEdges.size())
      return false;
    const ResolvedCrossAutomaticEdge *selected = nullptr;
    for (uint32_t ordinal = 0; ordinal != node->edgeCount; ++ordinal) {
      const ResolvedCrossAutomaticEdge &edge =
          schema.resolvedCrossAutomaticEdges[node->firstEdge + ordinal];
      auto bin = std::find_if(schema.resolvedFunctionalBins.begin(),
                              schema.resolvedFunctionalBins.end(),
                              [&](const ResolvedFunctionalBin &candidate) {
                                return candidate.type == profile.type &&
                                       candidate.configuration ==
                                           profile.configuration &&
                                       candidate.id == edge.bin;
                              });
      if (bin != schema.resolvedFunctionalBins.end() &&
          bin->name == components[target]) {
        if (selected)
          return false;
        selected = &edge;
      }
    }
    if (!selected)
      return false;
    const bool finalTarget = target + 1 == components.size();
    if (finalTarget != (selected->child == 0))
      return false;
    nodeID = selected->child;
  }
  return true;
}

FunctionalMagnitude
subtractFunctionalMagnitudes(const FunctionalMagnitude &left,
                             const FunctionalMagnitude &right);

FunctionalMagnitude divideFunctionalMagnitude(const FunctionalMagnitude &value,
                                              uint32_t divisor,
                                              uint32_t &remainder);

inline bool functionalMagnitudeFitsU32(const FunctionalMagnitude &value) {
  return value.size() <= 1 && (value.empty() || value.front() <= UINT32_MAX);
}

inline uint32_t functionalMagnitudeAsU32(const FunctionalMagnitude &value) {
  return value.empty() ? 0 : static_cast<uint32_t>(value.front());
}

inline bool functionalMagnitudeBit(const FunctionalMagnitude &value,
                                   uint32_t index) {
  return index / 64 < value.size() && ((value[index / 64] >> (index % 64)) & 1);
}

inline uint32_t functionalMagnitudeBitWidth(const FunctionalMagnitude &value) {
  if (value.empty())
    return 0;
  uint64_t top = value.back();
  uint32_t bits = 0;
  while (top) {
    ++bits;
    top >>= 1;
  }
  return static_cast<uint32_t>((value.size() - 1) * 64 + bits);
}

inline uint32_t
functionalMagnitudeTrailingZeros(const FunctionalMagnitude &value) {
  for (size_t index = 0; index != value.size(); ++index) {
    uint64_t limb = value[index];
    if (!limb)
      continue;
    uint32_t count = 0;
    while (!(limb & 1)) {
      ++count;
      limb >>= 1;
    }
    return static_cast<uint32_t>(index * 64 + count);
  }
  return UINT32_MAX;
}

inline FunctionalMagnitude functionalPowerOfTwoMagnitude(uint32_t exponent) {
  FunctionalMagnitude result(exponent / 64 + 1);
  result[exponent / 64] = uint64_t{1} << (exponent % 64);
  return result;
}

std::string functionalMagnitudeDecimal(FunctionalMagnitude value);

inline void toggleFunctionalSignBias(FunctionalMagnitude &value,
                                     uint32_t bitWidth) {
  value[(bitWidth - 1) / 64] ^= uint64_t{1} << ((bitWidth - 1) % 64);
}

struct IntegralCoverageShape {
  bool interval = false;
  std::vector<uint64_t> low;
  std::vector<uint64_t> high;
  std::vector<uint64_t> value;
  std::vector<uint64_t> wildcard;
};

bool makeIntegralCoverageShape(
    const talos::coverage::Database &schema,
    const talos::coverage::ResolvedFunctionalValueAtom &atom, uint32_t bitWidth,
    talos::coverage::CoverageSignedness signedness,
    IntegralCoverageShape &shape);

bool coverageShapeIntersectsPrefix(const IntegralCoverageShape &shape,
                                   const std::vector<uint64_t> &prefix,
                                   int64_t remainingBit, uint32_t bitWidth);

talos_rt_status
enumerateIntegralShapeUnion(const std::vector<IntegralCoverageShape> &shapes,
                            uint32_t bitWidth, uint64_t maxValues,
                            std::vector<FunctionalMagnitude> &values);

struct StateCoverageInterval {
  // Most-significant limb first, so the radix key and numeric order agree.
  std::vector<uint64_t> low;
  std::vector<uint64_t> high;
  size_t bin = SIZE_MAX;
  bool empty = false;
};

bool advanceStateCoverageEndpoint(std::vector<uint64_t> &endpoint,
                                  bool increment);

bool makeStateCoverageInterval(
    const talos::coverage::Database &schema,
    const talos::coverage::ResolvedFunctionalValueSet &set,
    const talos::coverage::ResolvedFunctionalValueAtom &atom, bool shortReal,
    StateCoverageInterval &interval);

void mergeStateCoverageIntervals(std::vector<StateCoverageInterval> &intervals);

/// All references use ordinals: constructor staging may append schema rows.
/// Numeric selectors share a canonical exclusion union and endpoint indexes.
/// General cubes share decision graphs, grouped by their exact B plane so
/// wildcard 0/1 expansion cannot accidentally consume constrained X/Z values.
struct FunctionalCoverageSetQueryIndex {
  using Set = talos::coverage::ResolvedFunctionalValueSet;
  using Bin = talos::coverage::ResolvedFunctionalBin;
  using Graph = talos::coverage::detail::DecisionIndex;
  using Root = Graph::Root;
  using DomainKey = std::tuple<uint32_t, uint32_t, uint32_t, bool>;
  struct CompiledSet {
    DomainKey domain;
    Graph *graph = nullptr;
    std::vector<uint64_t> sources;
    bool numeric = true;
    bool prepared = false;
    std::vector<StateCoverageInterval> intervals;
    IndexMap<std::vector<uint64_t>, size_t> endpoints;
    IndexMap<std::vector<uint64_t>, Root> groups;
    const StateCoverageInterval *
    containing(const std::vector<uint64_t> &value) const {
      auto position = endpoints.upper_bound(value);
      if (position == endpoints.begin())
        return nullptr;
      const auto &interval = intervals[(--position)->second];
      return value <= interval.high ? &interval : nullptr;
    }
    void indexEndpoints() {
      for (size_t ordinal = 0; ordinal != intervals.size(); ++ordinal)
        endpoints.emplace(intervals[ordinal].low, ordinal);
    }
  };

  const talos::coverage::Database &schema;
  uint64_t type;
  talos::coverage::Digest configuration;
  talos_rt_status status = TALOS_RT_OK;
  IndexMap<uint64_t, size_t> bins, sets, items, templateItems, plans, selectors,
      crossPlans, tupleSets;
  IndexMap<std::pair<uint64_t, uint64_t>, size_t> bindings, targetOrdinals;
  IndexMap<uint64_t, std::vector<size_t>> alternatives;
  IndexMap<uint64_t, std::vector<const talos::coverage::CrossPredicateNode *>>
      predicatePrograms;
  IndexMap<std::pair<uint64_t, uint32_t>, const Set *> predicateValues;
  IndexMap<uint64_t, FunctionalMagnitude> wideMatches;
  IndexSet<uint64_t> indexTargets;
  FunctionalMagnitude
  matchCount(const talos::coverage::ResolvedCrossSelectorBinding &binding) {
    if (!(binding.flags & talos::coverage::ResolvedCrossSelectorWideMatches))
      return binding.matchesCount ? FunctionalMagnitude{binding.matchesCount}
                                  : FunctionalMagnitude{};
    auto value = wideMatches.find(binding.node);
    if (value == wideMatches.end()) {
      status = TALOS_RT_INVALID_DESIGN;
      return {};
    }
    return value->second;
  }
  IndexMap<uint64_t, std::vector<uint64_t>> exclusionSets;
  IndexSet<uint64_t> shortRealItems, transitionValueItems;
  IndexMap<DomainKey, std::unique_ptr<Graph>> graphs;
  IndexMap<std::pair<bool, std::vector<uint64_t>>, std::shared_ptr<CompiledSet>>
      compiled;
  IndexMap<uint64_t, std::shared_ptr<CompiledSet>> binSets, masks;
  IndexMap<std::pair<DomainKey, Root>, std::shared_ptr<CompiledSet>>
      transitionSets;
  IndexMap<std::tuple<uint64_t, uint64_t, bool>, std::shared_ptr<CompiledSet>>
      selections;

  FunctionalCoverageSetQueryIndex(const talos::coverage::Database &schema,
                                  uint64_t type,
                                  const talos::coverage::Digest &configuration)
      : schema(schema), type(type), configuration(configuration) {
    using namespace talos::coverage;
    auto indexRows = [&](const auto &rows, auto &index) {
      for (size_t ordinal = 0; ordinal != rows.size(); ++ordinal)
        if (rows[ordinal].type == type &&
            rows[ordinal].configuration == configuration)
          index.emplace(rows[ordinal].id, ordinal);
    };
    indexRows(schema.resolvedFunctionalBins, bins);
    indexRows(schema.resolvedFunctionalValueSets, sets);
    indexRows(schema.resolvedFunctionalItems, items);
    indexRows(schema.resolvedFunctionalTupleSets, tupleSets);
    IndexMap<uint64_t, const CrossPredicateNode *> predicateNodes;
    std::vector<uint64_t> pendingIndices;
    for (const auto &node : schema.crossPredicateNodes) {
      predicatePrograms[node.selector].push_back(&node);
      predicateNodes.emplace(node.id, &node);
      if (node.kind == CrossPredicateKind::ElementSelect ||
          node.kind == CrossPredicateKind::RangeSelect ||
          (node.kind >= CrossPredicateKind::ShiftLeft &&
           node.kind <= CrossPredicateKind::ArithmeticShiftRight))
        pendingIndices.push_back(
            schema.crossPredicateOperands[node.firstOperand + 1]);
      else if (node.kind == CrossPredicateKind::Conditional)
        for (uint32_t i = 0; i != node.operandCount - 2; ++i)
          pendingIndices.push_back(
              schema.crossPredicateOperands[node.firstOperand + i]);
    }
    // Index operands precede data operands in the variable order. Otherwise
    // ordinary variable addressing can require an exponential Boolean
    // graph. Visit each index-subtree node once, including shared operands.
    IndexSet<uint64_t> visitedIndices;
    while (!pendingIndices.empty()) {
      uint64_t id = pendingIndices.back();
      pendingIndices.pop_back();
      if (!visitedIndices.insert(id).second)
        continue;
      auto found = predicateNodes.find(id);
      if (found == predicateNodes.end())
        continue;
      const auto &node = *found->second;
      if (node.kind == CrossPredicateKind::Target)
        indexTargets.insert(node.target);
      for (uint32_t i = 0; i != node.operandCount; ++i)
        pendingIndices.push_back(
            schema.crossPredicateOperands[node.firstOperand + i]);
    }
    for (const auto &[id, ordinal] : sets) {
      const auto &set = schema.resolvedFunctionalValueSets[ordinal];
      if (set.role == ResolvedFunctionalValueSetRole::PredicateValue)
        predicateValues.emplace(
            std::make_pair(set.ownerSelector, set.ownerOrdinal), &set);
      if (set.role == ResolvedFunctionalValueSetRole::MatchesCount) {
        const auto &atom = schema.resolvedFunctionalValueAtoms[set.firstAtom];
        FunctionalMagnitude count;
        for (uint32_t limb = 0; limb != atom.limbCount; ++limb)
          count.push_back(
              schema.resolvedFunctionalValueLimbs[atom.firstLimb + limb]
                  .lowAval);
        normalizeFunctionalMagnitude(count);
        wideMatches.emplace(set.ownerSelector, std::move(count));
      }
    }
    for (const auto &[id, ordinal] : items)
      templateItems.emplace(
          schema.resolvedFunctionalItems[ordinal].templateItem, ordinal);
    for (size_t ordinal = 0;
         ordinal != schema.resolvedFunctionalBinPlans.size(); ++ordinal) {
      const auto &plan = schema.resolvedFunctionalBinPlans[ordinal];
      if (plan.type == type && plan.configuration == configuration)
        plans.emplace(plan.bin, ordinal);
    }
    for (size_t ordinal = 0; ordinal != schema.crossSelectorNodes.size();
         ++ordinal)
      selectors.emplace(schema.crossSelectorNodes[ordinal].id, ordinal);
    for (size_t ordinal = 0; ordinal != schema.crossPlans.size(); ++ordinal)
      crossPlans.emplace(schema.crossPlans[ordinal].item, ordinal);
    for (const auto &target : schema.crossTargets) {
      targetOrdinals.emplace(std::make_pair(target.cross, target.target),
                             target.ordinal);
      auto item = templateItems.find(target.target);
      if (item != templateItems.end())
        transitionValueItems.insert(
            schema.resolvedFunctionalItems[item->second].id);
    }
    for (size_t ordinal = 0;
         ordinal != schema.resolvedCrossSelectorBindings.size(); ++ordinal) {
      const auto &binding = schema.resolvedCrossSelectorBindings[ordinal];
      if (binding.type == type && binding.configuration == configuration)
        bindings.emplace(std::make_pair(binding.cross, binding.node), ordinal);
    }
    for (size_t ordinal = 0;
         ordinal != schema.resolvedTransitionAlternatives.size(); ++ordinal) {
      const auto &alternative = schema.resolvedTransitionAlternatives[ordinal];
      if (alternative.type == type &&
          alternative.configuration == configuration)
        alternatives[alternative.bin].push_back(ordinal);
    }
    IndexSet<uint64_t> shortTemplates;
    for (const auto &expression : schema.functionalExpressions)
      if (expression.role == FunctionalExpressionRole::CoverpointSample &&
          expression.resultKind == FunctionalExpressionResultKind::ShortReal)
        shortTemplates.insert(expression.owner);
    for (const auto &[id, ordinal] : items)
      if (shortTemplates.count(
              schema.resolvedFunctionalItems[ordinal].templateItem))
        shortRealItems.insert(id);
    for (const auto &[id, ordinal] : bins) {
      const auto &bin = schema.resolvedFunctionalBins[ordinal];
      if (bin.kind != FunctionalBinKind::State ||
          !(bin.flags & (FunctionalBinIgnore | FunctionalBinIllegal)) ||
          (bin.flags & FunctionalBinEmpty))
        continue;
      auto plan = plans.find(id);
      if (plan != plans.end())
        exclusionSets[bin.item].push_back(
            schema.resolvedFunctionalBinPlans[plan->second].valueSet);
    }
  }

  template <typename Record>
  static const Record *lookup(const IndexMap<uint64_t, size_t> &index,
                              const std::vector<Record> &rows, uint64_t id) {
    auto found = index.find(id);
    return found == index.end() ? nullptr : &rows[found->second];
  }
  const Bin *bin(uint64_t id) const {
    return lookup(bins, schema.resolvedFunctionalBins, id);
  }
  const Set *valueSet(uint64_t id) const {
    return lookup(sets, schema.resolvedFunctionalValueSets, id);
  }
  const talos::coverage::ResolvedCrossSelectorBinding *
  binding(uint64_t cross, uint64_t node) const {
    auto found = bindings.find({cross, node});
    return found == bindings.end()
               ? nullptr
               : &schema.resolvedCrossSelectorBindings[found->second];
  }

  Graph &graphFor(const DomainKey &domain) {
    auto found = graphs.find(domain);
    if (found == graphs.end()) {
      bool real =
          std::get<0>(domain) ==
          static_cast<uint32_t>(talos::coverage::FunctionalValueSetKind::Real);
      uint32_t width =
          real ? (std::get<3>(domain) ? 32 : 64) : std::get<1>(domain);
      found = graphs.emplace(domain, std::make_unique<Graph>(width)).first;
    }
    return *found->second;
  }

  bool needsTransitionValues(uint64_t item) const {
    return transitionValueItems.count(item);
  }

  void setTransitionValues(uint64_t bin, uint32_t width,
                           talos::coverage::CoverageSignedness signedness,
                           Root root) {
    DomainKey domain = {static_cast<uint32_t>(
                            talos::coverage::FunctionalValueSetKind::Integral),
                        width, static_cast<uint32_t>(signedness), false};
    auto key = std::make_pair(domain, root);
    auto found = transitionSets.find(key);
    if (found == transitionSets.end()) {
      auto set = std::make_shared<CompiledSet>();
      set->domain = domain;
      set->graph = &graphFor(domain);
      set->numeric = false;
      set->prepared = true;
      if (root)
        set->groups.emplace(
            std::vector<uint64_t>(functionalLimbCount(width), 0), root);
      found = transitionSets.emplace(key, std::move(set)).first;
    }
    binSets[bin] = found->second;
  }

  std::shared_ptr<CompiledSet> compile(std::vector<uint64_t> sources,
                                       bool shortReal) {
    using namespace talos::coverage;
    detail::sortByKey(sources.begin(), sources.end(),
                      [](uint64_t id) { return id; });
    sources.erase(std::unique(sources.begin(), sources.end()), sources.end());
    auto key = std::make_pair(shortReal, sources);
    auto found = compiled.find(key);
    if (found != compiled.end())
      return found->second;
    auto result = std::make_shared<CompiledSet>();
    result->sources = std::move(sources);
    for (uint64_t id : result->sources) {
      const Set *set = valueSet(id);
      if (!set) {
        status = TALOS_RT_INVALID_DESIGN;
        return nullptr;
      }
      DomainKey domain = {static_cast<uint32_t>(set->kind), set->bitWidth,
                          static_cast<uint32_t>(set->signedness), shortReal};
      if (!result->graph) {
        result->domain = domain;
        result->graph = &graphFor(domain);
      } else if (domain != result->domain) {
        status = TALOS_RT_INVALID_DESIGN;
        return nullptr;
      }
      if (!result->numeric)
        continue;
      for (uint32_t ordinal = 0; ordinal != set->atomCount; ++ordinal) {
        StateCoverageInterval interval;
        if (!makeStateCoverageInterval(
                schema, *set,
                schema.resolvedFunctionalValueAtoms[set->firstAtom + ordinal],
                shortReal, interval)) {
          result->numeric = false;
          result->intervals.clear();
          break;
        }
        result->intervals.push_back(std::move(interval));
      }
    }
    if (result->numeric) {
      mergeStateCoverageIntervals(result->intervals);
      result->indexEndpoints();
    }
    compiled.emplace(std::move(key), result);
    return result;
  }

  bool prepare(CompiledSet &set) {
    using namespace talos::coverage;
    if (set.prepared)
      return status == TALOS_RT_OK;
    set.prepared = true;
    if (!set.graph)
      return true;
    Graph &graph = *set.graph;
    bool real = std::get<0>(set.domain) ==
                static_cast<uint32_t>(FunctionalValueSetKind::Real);
    uint32_t width = std::get<1>(set.domain);
    bool shortReal = std::get<3>(set.domain);
    std::vector<uint64_t> known(real ? 0 : functionalLimbCount(width));
    auto add = [&](const std::vector<uint64_t> &bval, Root root) {
      auto &group = set.groups[bval];
      group = graph.unite(group, root);
    };
    if (set.numeric) {
      for (const auto &interval : set.intervals)
        add(known, graph.interval(interval.low, interval.high));
    } else {
      for (uint64_t id : set.sources) {
        const auto &source = *valueSet(id);
        for (uint32_t ordinal = 0; ordinal != source.atomCount; ++ordinal) {
          const auto &atom =
              schema.resolvedFunctionalValueAtoms[source.firstAtom + ordinal];
          StateCoverageInterval interval;
          if (makeStateCoverageInterval(schema, source, atom, shortReal,
                                        interval)) {
            if (!interval.empty)
              add(known, graph.interval(interval.low, interval.high));
            continue;
          }
          if (atom.kind != FunctionalValueAtomKind::IntegralValue) {
            status = TALOS_RT_INVALID_DESIGN;
            return false;
          }
          std::vector<uint64_t> aval(atom.limbCount), bval(atom.limbCount),
              wildcard(atom.limbCount);
          for (uint32_t limbOrdinal = 0; limbOrdinal != atom.limbCount;
               ++limbOrdinal) {
            const auto &limb =
                schema
                    .resolvedFunctionalValueLimbs[atom.firstLimb + limbOrdinal];
            uint64_t valid = limbOrdinal + 1 == atom.limbCount && width % 64
                                 ? lowBitsMask(width % 64)
                                 : UINT64_MAX;
            wildcard[limbOrdinal] = limb.wildcardMask & valid;
            aval[limbOrdinal] = limb.lowAval & ~wildcard[limbOrdinal] & valid;
            bval[limbOrdinal] = limb.lowBval & ~wildcard[limbOrdinal] & valid;
          }
          if (source.signedness == CoverageSignedness::Signed) {
            uint64_t sign = uint64_t{1} << ((width - 1) % 64);
            aval[(width - 1) / 64] ^= sign & ~wildcard[(width - 1) / 64];
          }
          add(bval, graph.cube(aval, wildcard));
        }
      }
    }
    if (graph.exhausted())
      status = TALOS_RT_OUT_OF_RESOURCES;
    return status == TALOS_RT_OK;
  }

  std::shared_ptr<CompiledSet>
  subject(const Bin &bin,
          const std::unordered_set<uint64_t> &suppressedAlternatives) {
    using namespace talos::coverage;
    auto cached = binSets.find(bin.id);
    if (cached != binSets.end())
      return cached->second;
    std::vector<uint64_t> sources;
    if (bin.kind == FunctionalBinKind::State) {
      auto plan = plans.find(bin.id);
      if (plan == plans.end()) {
        status = TALOS_RT_INVALID_DESIGN;
        return nullptr;
      }
      sources.push_back(
          schema.resolvedFunctionalBinPlans[plan->second].valueSet);
    } else if (bin.kind == FunctionalBinKind::Transition) {
      auto found = alternatives.find(bin.id);
      if (found == alternatives.end()) {
        status = TALOS_RT_INVALID_DESIGN;
        return nullptr;
      }
      for (size_t ordinal : found->second) {
        const auto &alternative =
            schema.resolvedTransitionAlternatives[ordinal];
        if (suppressedAlternatives.count(alternative.id))
          continue;
        if (!alternative.stepCount ||
            uint64_t{alternative.firstStep} + alternative.stepCount >
                schema.resolvedTransitionSteps.size()) {
          status = TALOS_RT_INVALID_DESIGN;
          return nullptr;
        }
        const auto &terminal =
            schema.resolvedTransitionSteps[alternative.firstStep +
                                           alternative.stepCount - 1];
        if (terminal.type != type || terminal.configuration != configuration ||
            terminal.bin != bin.id || terminal.alternative != alternative.id ||
            terminal.ordinal != alternative.stepCount - 1) {
          status = TALOS_RT_INVALID_DESIGN;
          return nullptr;
        }
        sources.push_back(terminal.valueSet);
      }
    } else {
      status = TALOS_RT_INVALID_DESIGN;
      return nullptr;
    }
    auto result = compile(std::move(sources), shortRealItems.count(bin.item));
    binSets.emplace(bin.id, result);
    return result;
  }

  std::shared_ptr<CompiledSet> mask(const Bin &bin) {
    using namespace talos::coverage;
    if (bin.kind != FunctionalBinKind::State)
      return nullptr; // State exclusions do not remove transition values.
    auto found = exclusionSets.find(bin.item);
    if (found == exclusionSets.end())
      return nullptr;
    auto cached = masks.find(bin.item);
    if (cached != masks.end())
      return cached->second;
    auto result = compile(found->second, shortRealItems.count(bin.item));
    masks.emplace(bin.item, result);
    return result;
  }

  bool intersects(uint64_t binID, uint64_t selectionID,
                  const std::unordered_set<uint64_t> &suppressedAlternatives) {
    const Bin *definition = bin(binID);
    if (!definition) {
      status = TALOS_RT_INVALID_DESIGN;
      return false;
    }
    auto left = subject(*definition, suppressedAlternatives);
    auto right = compile({selectionID}, shortRealItems.count(definition->item));
    auto excluded = mask(*definition);
    if (left && excluded && left->domain != excluded->domain)
      status = TALOS_RT_INVALID_DESIGN;
    if (!left || !right || status != TALOS_RT_OK || !left->graph ||
        left->domain != right->domain)
      return false;
    if (left->numeric && right->numeric && (!excluded || excluded->numeric)) {
      auto key = std::make_tuple(definition->item, selectionID,
                                 definition->kind ==
                                     talos::coverage::FunctionalBinKind::State);
      auto cached = selections.find(key);
      if (cached == selections.end()) {
        auto trimmed = std::make_shared<CompiledSet>();
        for (auto interval : right->intervals) {
          if (excluded) {
            if (const auto *range = excluded->containing(interval.low)) {
              interval.low = range->high;
              interval.empty |=
                  !advanceStateCoverageEndpoint(interval.low, true);
            }
            if (const auto *range = excluded->containing(interval.high)) {
              interval.high = range->low;
              interval.empty |=
                  !advanceStateCoverageEndpoint(interval.high, false);
            }
          }
          if (!interval.empty && interval.low <= interval.high)
            trimmed->intervals.push_back(std::move(interval));
        }
        trimmed->indexEndpoints();
        cached = selections.emplace(key, std::move(trimmed)).first;
      }
      const auto &selected = *cached->second;
      for (const auto &interval : left->intervals) {
        auto position = selected.endpoints.upper_bound(interval.low);
        if (position != selected.endpoints.begin()) {
          auto previous = std::prev(position);
          if (selected.intervals[previous->second].high >= interval.low)
            position = previous;
        }
        if (position == selected.endpoints.end())
          continue;
        const auto &candidate = selected.intervals[position->second];
        if (interval.high < candidate.low)
          continue;
        const auto &low = std::max(interval.low, candidate.low);
        const auto &high = std::min(interval.high, candidate.high);
        const auto *removed = excluded ? excluded->containing(low) : nullptr;
        if (!removed)
          return true;
        auto next = removed->high;
        if (advanceStateCoverageEndpoint(next, true) && next <= high)
          return true;
        // A trimmed interval ends in a legal value. If this overlap is
        // wholly excluded, the subject ends before the next selector hull.
      }
      return false;
    }
    if (!prepare(*left) || !prepare(*right) ||
        (excluded && !prepare(*excluded)))
      return false;
    Graph &graph = *left->graph;
    for (const auto &[bval, root] : left->groups) {
      auto selected = right->groups.find(bval);
      if (selected == right->groups.end())
        continue;
      Root remaining = root;
      if (excluded) {
        auto removed = excluded->groups.find(bval);
        if (removed != excluded->groups.end())
          remaining = graph.subtract(root, removed->second);
      }
      Root overlap = graph.intersect(remaining, selected->second);
      if (graph.exhausted()) {
        status = TALOS_RT_OUT_OF_RESOURCES;
        return false;
      }
      if (overlap)
        return true;
    }
    return false;
  }

  uint64_t
  cardinality(uint64_t binID, uint64_t cap,
              const std::unordered_set<uint64_t> &suppressedAlternatives) {
    const Bin *definition = bin(binID);
    if (!definition || !cap) {
      status = !cap ? TALOS_RT_INVALID_ARGUMENT : TALOS_RT_INVALID_DESIGN;
      return 0;
    }
    auto values = subject(*definition, suppressedAlternatives);
    auto excluded = mask(*definition);
    if (values && excluded && values->domain != excluded->domain)
      status = TALOS_RT_INVALID_DESIGN;
    if (!values || status != TALOS_RT_OK || !values->graph ||
        !prepare(*values) || (excluded && !prepare(*excluded)))
      return 0;
    Graph &graph = *values->graph;
    uint64_t result = 0;
    for (const auto &[bval, root] : values->groups) {
      Root remaining = root;
      if (excluded) {
        auto removed = excluded->groups.find(bval);
        if (removed != excluded->groups.end())
          remaining = graph.subtract(root, removed->second);
      }
      uint64_t count = graph.cardinality(remaining, cap);
      if (graph.exhausted()) {
        status = TALOS_RT_OUT_OF_RESOURCES;
        return 0;
      }
      if (count >= cap - result)
        return cap;
      result += count;
    }
    return result;
  }
};

struct PreparedCrossValueIndex;
extern std::atomic<uint64_t> nextCoveragePreparationStamp;
struct PreparedFunctionalConstruction {
  std::unique_ptr<talos::coverage::Database> schema;
  std::unique_ptr<FunctionalCoverageSetQueryIndex> queries;
  const talos::coverage::Database *borrowedSchema = nullptr;
  FunctionalCoverageSetQueryIndex *borrowedQueries = nullptr;
  const talos::coverage::Database &database() const {
    return schema ? *schema : *borrowedSchema;
  }
  FunctionalCoverageSetQueryIndex &query() const {
    return queries ? *queries : *borrowedQueries;
  }
  std::unordered_set<uint64_t> suppressedTransitions;
  IndexMap<uint64_t, std::vector<uint64_t>> binsByItem;
  FunctionalMagnitude maximumMatchCount{1};
  IndexMap<uint64_t, uint64_t> withMatches;
  IndexMap<std::vector<uint64_t>, std::shared_ptr<PreparedCrossValueIndex>>
      crosses;
};

/// A relation between bin labels and their associated values. Keeping labels
/// until after selection preserves correlations; existential value projection
/// deduplicates overlapping bins without enumerating their Cartesian product.
struct PreparedCrossValueIndex {
  using Graph = talos::coverage::detail::DecisionIndex;
  using Image = talos::coverage::detail::DecisionProjectionIndex;
  using CountImage = talos::coverage::detail::DecisionCountProjectionIndex;
  using Root = Graph::Root;
  using CompiledSet = FunctionalCoverageSetQueryIndex::CompiledSet;
  struct Axis {
    uint64_t item = 0;
    uint32_t width = 0, binFirst = 0, binWidth = 0;
    bool fourState = false, indexFirst = false, binaryValues = true;
    std::vector<uint32_t> avalVariables, bvalVariables, valueAvalVariables,
        valueBvalVariables;
    talos::coverage::CoverageSignedness signedness;
    Graph *source = nullptr;
    Root relation = 0;
    std::unique_ptr<Image> avalImage, bvalImage;
    IndexMap<uint64_t, uint32_t> binOrdinals;
    IndexMap<uint64_t, Root> templateBins;
    struct Associated {
      Root root;
      bool binaryValues;
    };
    IndexMap<std::pair<uintptr_t, uintptr_t>, Associated> associated;
  };

  PreparedFunctionalConstruction &prepared;
  std::vector<Axis> axes;
  std::unique_ptr<Graph> relation, values;
  std::unique_ptr<Image> binImage, valueImage, sampleImage;
  std::shared_ptr<Graph> sampleGraph;
  std::shared_ptr<FunctionalCoverageCrossSelection> sampleSelection;
  std::unique_ptr<CountImage> countImage;
  std::unique_ptr<talos::coverage::detail::PredicateDecisionIndex> predicates;
  IndexMap<uint64_t, size_t> targetAxes;
  IndexMap<uint64_t, Root> selectors;
  Root universe = 1;
  talos_rt_status status = TALOS_RT_OK;

  explicit PreparedCrossValueIndex(PreparedFunctionalConstruction &prepared)
      : prepared(prepared) {}

  bool check() {
    if (prepared.query().status != TALOS_RT_OK)
      status = prepared.query().status;
    if ((relation && relation->exhausted()) ||
        (values && values->exhausted()) ||
        (countImage && countImage->exhausted()) ||
        (valueImage && valueImage->exhausted()) ||
        (binImage && binImage->exhausted()) ||
        (sampleImage && sampleImage->exhausted()) ||
        (sampleGraph && sampleGraph->exhausted()) ||
        (predicates && predicates->exhausted()))
      status = TALOS_RT_OUT_OF_RESOURCES;
    return status == TALOS_RT_OK;
  }

  Root label(const Axis &axis, uint32_t ordinal) {
    Root root = 1;
    for (uint32_t bit = 0; bit != axis.binWidth; ++bit)
      root = (ordinal >> bit) & 1
                 ? relation->makeNode(axis.binFirst + axis.binWidth - bit - 1,
                                      0, root)
                 : relation->makeNode(axis.binFirst + axis.binWidth - bit - 1,
                                      root, 0);
    return root;
  }

  Root associated(Axis &axis, const std::shared_ptr<CompiledSet> &set,
                  const std::shared_ptr<CompiledSet> &mask = nullptr,
                  bool *binaryValues = nullptr) {
    auto &queries = prepared.query();
    if (!set || set->graph != axis.source ||
        (mask && mask->domain != set->domain)) {
      status = queries.status == TALOS_RT_OK ? TALOS_RT_INVALID_DESIGN
                                             : queries.status;
      return 0;
    }
    auto key = std::make_pair(reinterpret_cast<uintptr_t>(set.get()),
                              reinterpret_cast<uintptr_t>(mask.get()));
    auto found = axis.associated.find(key);
    if (found != axis.associated.end()) {
      if (binaryValues)
        *binaryValues = found->second.binaryValues;
      return found->second.root;
    }
    if (!queries.prepare(*set) || (mask && !queries.prepare(*mask))) {
      status = queries.status;
      return 0;
    }
    Root result = 0;
    bool binary = true;
    std::vector<uint64_t> fixed((uint64_t{axis.width} + 63) / 64);
    for (const auto &[bval, root] : set->groups) {
      Root remaining = root;
      if (mask) {
        auto excluded = mask->groups.find(bval);
        if (excluded != mask->groups.end())
          remaining = axis.source->subtract(remaining, excluded->second);
      }
      if (!remaining)
        continue;
      binary &= std::all_of(bval.begin(), bval.end(),
                            [](uint64_t limb) { return limb == 0; });
      Root aval = axis.avalImage->project(remaining);
      Root bplane = axis.bvalImage->project(axis.source->cube(bval, fixed));
      result = relation->unite(result, relation->intersect(aval, bplane));
      if (axis.avalImage->exhausted() || axis.bvalImage->exhausted() ||
          !check()) {
        status = TALOS_RT_OUT_OF_RESOURCES;
        return 0;
      }
    }
    axis.associated.emplace(key, Axis::Associated{result, binary});
    if (binaryValues)
      *binaryValues = binary;
    return result;
  }

  bool build(const talos::coverage::CrossPlan &plan) {
    using namespace talos::coverage;
    const auto &schema = prepared.database();
    auto &queries = prepared.query();
    uint64_t relationWidth = 0, valueWidth = 0;
    for (uint32_t ordinal = 0; ordinal != plan.targetCount; ++ordinal) {
      const auto &target = schema.crossTargets[plan.firstTarget + ordinal];
      const auto *item = queries.lookup(
          queries.templateItems, schema.resolvedFunctionalItems, target.target);
      if (!item ||
          target.tupleResultKind != FunctionalExpressionResultKind::Integral ||
          !target.tupleBitWidth) {
        status = TALOS_RT_INVALID_DESIGN;
        return false;
      }
      Axis axis;
      axis.item = item->id;
      axis.width = target.tupleBitWidth;
      axis.signedness = target.tupleSignedness;
      axis.fourState = target.tupleFlags & CrossTargetDomainFourState;
      axis.indexFirst = queries.indexTargets.count(target.target);
      auto bins = prepared.binsByItem.find(axis.item);
      uint64_t last = bins == prepared.binsByItem.end() || bins->second.empty()
                          ? 0
                          : bins->second.size() - 1;
      while (last) {
        ++axis.binWidth;
        last >>= 1;
      }
      if (relationWidth + axis.binWidth + uint64_t{axis.width} * 2 >
              UINT32_MAX ||
          valueWidth + uint64_t{axis.width} * 2 > UINT32_MAX) {
        status = TALOS_RT_OUT_OF_RESOURCES;
        return false;
      }
      relationWidth += axis.binWidth + uint64_t{axis.width} * 2;
      valueWidth += uint64_t{axis.width} * 2;
      FunctionalCoverageSetQueryIndex::DomainKey domain = {
          static_cast<uint32_t>(FunctionalValueSetKind::Integral), axis.width,
          static_cast<uint32_t>(axis.signedness), false};
      axis.source = &queries.graphFor(domain);
      targetAxes.emplace(target.target, axes.size());
      axes.push_back(std::move(axis));
    }
    if (relationWidth > (uint64_t{1} << 18)) {
      status = TALOS_RT_OUT_OF_RESOURCES;
      return false;
    }
    relation = std::make_unique<Graph>(relationWidth);
    values = std::make_unique<Graph>(valueWidth);
    uint32_t labelVariable = 0;
    std::vector<std::pair<uint32_t, uint32_t>> physicalBits;
    for (auto &axis : axes) {
      axis.binFirst = labelVariable;
      labelVariable += axis.binWidth;
      axis.avalVariables.resize(axis.width);
      axis.bvalVariables.resize(axis.width);
      axis.valueAvalVariables.resize(axis.width);
      axis.valueBvalVariables.resize(axis.width);
      for (uint32_t bit = 0; bit != axis.width; ++bit)
        physicalBits.emplace_back(&axis - axes.data(), bit);
    }
    detail::sortByKey(physicalBits.begin(), physicalBits.end(),
                      [&](const auto &bit) {
                        return std::make_tuple(!axes[bit.first].indexFirst,
                                               ~bit.second, bit.first);
                      });
    uint32_t relationVariable = labelVariable, valueVariable = 0;
    for (const auto &physical : physicalBits)
      for (uint32_t plane = 0; plane != 2; ++plane) {
        auto &axis = axes[physical.first];
        const uint32_t bit = physical.second;
        (plane ? axis.avalVariables : axis.bvalVariables)[bit] =
            relationVariable++;
        (plane ? axis.valueAvalVariables : axis.valueBvalVariables)[bit] =
            valueVariable++;
      }
    std::vector<uint32_t> binVariables(relationWidth, UINT32_MAX),
        valueVariables(relationWidth, UINT32_MAX);
    for (auto &axis : axes) {
      std::vector<uint32_t> avalVariables(axis.width),
          bvalVariables(axis.width);
      for (uint32_t bit = 0; bit != axis.width; ++bit) {
        avalVariables[axis.width - bit - 1] = axis.avalVariables[bit];
        bvalVariables[axis.width - bit - 1] = axis.bvalVariables[bit];
        valueVariables[axis.avalVariables[bit]] = axis.valueAvalVariables[bit];
        valueVariables[axis.bvalVariables[bit]] = axis.valueBvalVariables[bit];
      }
      for (uint32_t bit = 0; bit != axis.binWidth; ++bit)
        binVariables[axis.binFirst + bit] = axis.binFirst + bit;
      axis.avalImage = std::make_unique<Image>(*axis.source, *relation,
                                               std::move(avalVariables));
      axis.bvalImage = std::make_unique<Image>(*axis.source, *relation,
                                               std::move(bvalVariables));
      auto bins = prepared.binsByItem.find(axis.item);
      if (bins != prepared.binsByItem.end()) {
        for (uint32_t ordinal = 0; ordinal != bins->second.size(); ++ordinal) {
          const auto *bin = queries.bin(bins->second[ordinal]);
          axis.binOrdinals.emplace(bin->id, ordinal);
          Root binLabel = label(axis, ordinal);
          bool binary = true;
          Root binValues = associated(
              axis, queries.subject(*bin, prepared.suppressedTransitions),
              queries.mask(*bin), &binary);
          axis.binaryValues &= binary;
          axis.relation = relation->unite(
              axis.relation, relation->intersect(binLabel, binValues));
          auto &authored = axis.templateBins[bin->templateBin];
          authored = relation->unite(authored, binLabel);
          if (!check())
            return false;
        }
      }
      universe = relation->intersect(universe, axis.relation);
    }
    binImage = std::make_unique<Image>(*relation, *relation, binVariables);
    countImage = std::make_unique<CountImage>(*relation, *relation,
                                              std::move(binVariables),
                                              prepared.maximumMatchCount);
    valueImage =
        std::make_unique<Image>(*relation, *values, std::move(valueVariables));
    predicates =
        std::make_unique<talos::coverage::detail::PredicateDecisionIndex>(
            *relation);
    return check();
  }

  Root predicate(const talos::coverage::CrossSelectorNode &selector) {
    using namespace talos::coverage;
    using Predicate = detail::PredicateDecisionIndex;
    const auto &schema = prepared.database();
    auto &queries = prepared.query();
    auto program = queries.predicatePrograms.find(selector.id);
    if (program == queries.predicatePrograms.end()) {
      status = TALOS_RT_INVALID_DESIGN;
      return 0;
    }
    return predicates->compile(
        selector.predicateRoot, program->second, schema.crossPredicateOperands,
        [&](const CrossPredicateNode &node) {
          Predicate::Value value;
          if (node.kind == CrossPredicateKind::Target) {
            auto target = targetAxes.find(node.target);
            if (target == targetAxes.end()) {
              status = TALOS_RT_INVALID_DESIGN;
              return value;
            }
            const auto &axis = axes[target->second];
            value.aval.resize(axis.width);
            value.bval.resize(axis.width);
            value.isSigned = axis.signedness == CoverageSignedness::Signed;
            for (uint32_t bit = 0; bit != axis.width; ++bit) {
              value.aval[bit] =
                  relation->makeNode(axis.avalVariables[bit], 0, 1);
              // Iterator values come from the associated bins. Their cached
              // plane summary avoids modeling X/Z absent from every bin.
              value.bval[bit] =
                  axis.fourState && !axis.binaryValues
                      ? relation->makeNode(axis.bvalVariables[bit], 0, 1)
                      : 0;
              if (value.isSigned && bit + 1 == axis.width)
                value.aval[bit] = relation->subtract(1, value.aval[bit]);
            }
            Predicate::resize(value, node.bitWidth, value.isSigned);
          } else {
            auto found =
                queries.predicateValues.find({node.selector, node.ordinal});
            if (found == queries.predicateValues.end()) {
              status = TALOS_RT_INVALID_DESIGN;
              return value;
            }
            const auto &set = *found->second;
            if (set.atomCount != 1 || set.bitWidth != node.bitWidth) {
              status = TALOS_RT_INVALID_DESIGN;
              return value;
            }
            const auto &atom =
                schema.resolvedFunctionalValueAtoms[set.firstAtom];
            value.aval.resize(node.bitWidth);
            value.bval.resize(node.bitWidth);
            for (uint32_t bit = 0; bit != node.bitWidth; ++bit) {
              const auto &limb =
                  schema
                      .resolvedFunctionalValueLimbs[atom.firstLimb + bit / 64];
              value.aval[bit] = (limb.lowAval >> (bit % 64)) & 1;
              value.bval[bit] = (limb.lowBval >> (bit % 64)) & 1;
            }
          }
          return value;
        });
  }

  Root
  matchingBins(Root subject, Root accepted,
               const talos::coverage::ResolvedCrossSelectorBinding &binding) {
    using namespace talos::coverage;
    if (binding.matchesPolicy == CrossMatchesPolicy::All)
      return relation->subtract(
          binImage->project(subject),
          binImage->project(relation->subtract(subject, accepted)));
    auto count = prepared.query().matchCount(binding);
    if (count.empty()) {
      status = TALOS_RT_INVALID_DESIGN;
      return 0;
    }
    Root satisfying = relation->intersect(subject, accepted);
    return count.size() == 1 && count.front() == 1
               ? binImage->project(satisfying)
               : countImage->atLeast(satisfying, std::move(count));
  }

  Root tupleValues(const talos::coverage::ResolvedFunctionalTupleSet &set) {
    const auto &schema = prepared.database();
    auto &queries = prepared.query();
    Root result = 0;
    for (uint32_t ordinal = 0; ordinal != set.tupleCount; ++ordinal) {
      const auto &tuple =
          schema.resolvedFunctionalTupleSetTuples[set.firstTuple + ordinal];
      if (tuple.componentCount != axes.size()) {
        status = TALOS_RT_INVALID_DESIGN;
        return 0;
      }
      Root value = 1;
      for (uint32_t index = 0; index != tuple.componentCount; ++index) {
        const auto &component =
            schema.resolvedFunctionalTupleSetComponents[tuple.firstComponent +
                                                        index];
        if (component.ordinal != index ||
            component.target != axes[index].item) {
          status = TALOS_RT_INVALID_DESIGN;
          return 0;
        }
        value = relation->intersect(
            value, associated(axes[index],
                              queries.compile({component.valueSet}, false)));
      }
      result = relation->unite(result, value);
      if (!check())
        return 0;
    }
    return result;
  }

  Root select(const talos::coverage::CrossSelectorNode &root,
              uint64_t resolvedCross, uint64_t outerWith) {
    using namespace talos::coverage;
    const auto &schema = prepared.database();
    auto &queries = prepared.query();
    if (auto cached = selectors.find(root.id); cached != selectors.end())
      return cached->second;
    std::vector<const CrossSelectorNode *> pending{&root}, reachable;
    IndexSet<uint64_t> visited;
    while (!pending.empty()) {
      const auto *node = pending.back();
      pending.pop_back();
      if (selectors.count(node->id) || !visited.insert(node->id).second)
        continue;
      if (node->withExpression && node->id != outerWith &&
          !queries.binding(resolvedCross, node->id)) {
        status = TALOS_RT_INVALID_DESIGN;
        return 0;
      }
      reachable.push_back(node);
      for (uint32_t ordinal = 0; ordinal != node->operandCount; ++ordinal) {
        const auto &operand =
            schema.crossSelectorOperands[node->firstOperand + ordinal];
        const auto *child = queries.lookup(
            queries.selectors, schema.crossSelectorNodes, operand.operand);
        if (!child || child->cross != root.cross ||
            child->ordinal >= node->ordinal || operand.node != node->id ||
            operand.ordinal != ordinal) {
          status = TALOS_RT_INVALID_DESIGN;
          return 0;
        }
        pending.push_back(child);
      }
    }
    sortByKey(reachable.begin(), reachable.end(),
              [](const auto *node) { return node->ordinal; });
    Root outerSelection = 0;
    for (const auto *node : reachable) {
      Root selected = 0;
      auto operand = [&](uint32_t ordinal) {
        auto found = selectors.find(
            schema.crossSelectorOperands[node->firstOperand + ordinal].operand);
        return found == selectors.end() ? Root{0} : found->second;
      };
      if (node->kind == CrossSelectorKind::AllTuples) {
        selected = 1;
      } else if (node->kind == CrossSelectorKind::Binsof) {
        auto target = targetAxes.find(node->target);
        if (target == targetAxes.end()) {
          status = TALOS_RT_INVALID_DESIGN;
          return 0;
        }
        auto &axis = axes[target->second];
        selected = 1;
        if (node->bin) {
          auto bins = axis.templateBins.find(node->bin);
          selected = bins == axis.templateBins.end() ? 0 : bins->second;
        }
        if (node->valueSet) {
          const auto *binding = queries.binding(resolvedCross, node->id);
          if (!binding || !binding->valueSet) {
            status = TALOS_RT_INVALID_DESIGN;
            return 0;
          }
          Root selection =
              associated(axis, queries.compile({binding->valueSet}, false));
          selected = relation->intersect(
              selected,
              binImage->project(relation->intersect(axis.relation, selection)));
        }
      } else if (node->kind == CrossSelectorKind::Not) {
        selected = relation->subtract(1, operand(0));
      } else if (node->kind == CrossSelectorKind::And) {
        selected = relation->intersect(operand(0), operand(1));
      } else if (node->kind == CrossSelectorKind::Or) {
        selected = relation->unite(operand(0), operand(1));
      } else if (node->kind == CrossSelectorKind::With) {
        selected = operand(0);
      } else if (node->kind == CrossSelectorKind::Set) {
        const auto *binding = queries.binding(resolvedCross, node->id);
        const auto *set =
            binding ? queries.lookup(queries.tupleSets,
                                     schema.resolvedFunctionalTupleSets,
                                     binding->tupleSet)
                    : nullptr;
        if (!set) {
          status = TALOS_RT_INVALID_DESIGN;
          return 0;
        }
        Root accepted = tupleValues(*set);
        selected = matchingBins(universe, accepted, *binding);
      } else {
        status = TALOS_RT_INVALID_DESIGN;
        return 0;
      }
      if ((node->withExpression || node->predicateRoot) &&
          node->id != outerWith) {
        const auto *binding = queries.binding(resolvedCross, node->id);
        if (!binding) {
          status = TALOS_RT_INVALID_DESIGN;
          return 0;
        }
        Root accepted = 0;
        if (binding->flags & ResolvedCrossSelectorSymbolicWith)
          accepted = predicate(*node);
        else if (binding->flags & ResolvedCrossSelectorScalarWith)
          accepted = (binding->flags & ResolvedCrossSelectorScalarTrue) ? 1 : 0;
        else {
          const auto *set = queries.lookup(queries.tupleSets,
                                           schema.resolvedFunctionalTupleSets,
                                           binding->tupleSet);
          if (!set) {
            status = TALOS_RT_INVALID_DESIGN;
            return 0;
          }
          accepted = tupleValues(*set);
        }
        Root subject = relation->intersect(universe, selected);
        selected = matchingBins(subject, accepted, *binding);
      }
      if (!check())
        return 0;
      if (node->id == outerWith)
        outerSelection = selected;
      else
        selectors.emplace(node->id, selected);
    }
    return root.id == outerWith ? outerSelection
                                : selectors.find(root.id)->second;
  }

  // Import label roots once through a shared projection memo. Only this
  // compact graph survives initialization; associated values and count planes
  // belong to the temporary constructor index.
  Root sampleRoot(Root selected) {
    if (!sampleSelection) {
      uint32_t width = 0;
      for (const auto &axis : axes)
        width += axis.binWidth;
      sampleGraph = std::make_shared<Graph>(width);
      sampleSelection = std::make_shared<FunctionalCoverageCrossSelection>();
      sampleSelection->graph = sampleGraph;
      sampleSelection->bins.resize(axes.size());
      std::vector<uint32_t> mapping(relation->getWidth(), UINT32_MAX);
      uint32_t variable = 0;
      for (uint32_t ordinal = 0; ordinal != axes.size(); ++ordinal) {
        const auto &axis = axes[ordinal];
        for (const auto &[bin, label] : axis.binOrdinals)
          sampleSelection->bins[ordinal].emplace(bin, label);
        for (uint32_t bit = 0; bit != axis.binWidth; ++bit) {
          mapping[axis.binFirst + bit] = variable++;
          sampleSelection->variables.emplace_back(ordinal,
                                                  axis.binWidth - bit - 1);
        }
      }
      sampleImage =
          std::make_unique<Image>(*relation, *sampleGraph, std::move(mapping));
    }
    return sampleImage->project(selected);
  }

  talos_rt_status bind(const talos::coverage::CrossPlan &plan,
                       const talos::coverage::CrossSelectorNode &node,
                       uint64_t resolvedCross,
                       const CoverageTupleQueueSnapshot &snapshot) {
    using namespace talos::coverage;
    auto matches = prepared.withMatches.find(node.id);
    if (!node.withExpression || matches == prepared.withMatches.end() ||
        selectors.count(node.id) || plan.targetCount != axes.size())
      return TALOS_RT_INVALID_DESIGN;
    Root subordinate = select(node, resolvedCross, node.id);
    if (!check())
      return status;
    std::vector<uint8_t> used(snapshot.valueSize);
    for (uint32_t ordinal = 0; ordinal != plan.targetCount; ++ordinal) {
      const auto &target =
          prepared.database().crossTargets[plan.firstTarget + ordinal];
      for (uint32_t bit = 0; bit != target.tupleBitWidth; ++bit)
        used[(target.tupleBitOffset + bit) / 8] |=
            uint8_t{1} << ((target.tupleBitOffset + bit) % 8);
    }
    Root accepted = 0;
    for (uint64_t ordinal = 0; ordinal != snapshot.count; ++ordinal) {
      const auto *aval = snapshot.value.data() + ordinal * snapshot.valueSize;
      const auto *bval = snapshot.fourState ? snapshot.unknown.data() +
                                                  ordinal * snapshot.valueSize
                                            : nullptr;
      for (uint64_t byte = 0; byte != snapshot.valueSize; ++byte)
        if ((aval[byte] & ~used[byte]) || (bval && (bval[byte] & ~used[byte])))
          return TALOS_RT_INVALID_DESIGN;
      Root tuple = 1;
      std::vector<std::pair<uint32_t, bool>> assignments;
      for (size_t index = axes.size(); index != 0; --index) {
        const auto &axis = axes[index - 1];
        const auto &target =
            prepared.database().crossTargets[plan.firstTarget + index - 1];
        for (uint32_t plane = 0; plane != 2; ++plane)
          for (uint32_t bit = 0; bit != axis.width; ++bit) {
            uint64_t encodedBit = target.tupleBitOffset + bit;
            bool one =
                plane ? bval && ((bval[encodedBit / 8] >> (encodedBit % 8)) & 1)
                      : ((aval[encodedBit / 8] >> (encodedBit % 8)) & 1);
            if (plane && one &&
                !(target.tupleFlags & CrossTargetDomainFourState))
              return TALOS_RT_INVALID_DESIGN;
            if (!plane && axis.signedness == CoverageSignedness::Signed &&
                bit == axis.width - 1)
              one = !one;
            uint32_t variable =
                (plane ? axis.bvalVariables : axis.avalVariables)[bit];
            assignments.emplace_back(variable, one);
          }
      }
      sortByKey(assignments.begin(), assignments.end(),
                [](const auto &entry) { return ~entry.first; });
      for (const auto &[variable, one] : assignments)
        tuple = one ? relation->makeNode(variable, 0, tuple)
                    : relation->makeNode(variable, tuple, 0);
      accepted = relation->unite(accepted, tuple);
      if (!check())
        return status;
    }
    Root subject = relation->intersect(universe, subordinate);
    Root selected =
        node.matchesPolicy == CrossMatchesPolicy::All
            ? relation->subtract(
                  binImage->project(subject),
                  binImage->project(relation->subtract(subject, accepted)))
        : matches->second == 1
            ? binImage->project(relation->intersect(subject, accepted))
            : countImage->atLeast(relation->intersect(subject, accepted),
                                  matches->second);
    if (!check())
      return status;
    selectors.emplace(node.id, selected);
    return TALOS_RT_OK;
  }

  talos_rt_status candidates(const talos::coverage::CrossPlan &plan,
                             const talos::coverage::CrossSelectorNode &root,
                             uint64_t resolvedCross, uint32_t maximum,
                             CoverageTupleQueueSnapshot &output) {
    using namespace talos::coverage;
    Root selected =
        select(root, resolvedCross, root.withExpression ? root.id : 0);
    Root image = valueImage->project(relation->intersect(universe, selected));
    std::vector<std::vector<uint64_t>> tuples;
    if (!check())
      return status;
    if (!values->enumerate(image, maximum, tuples))
      return TALOS_RT_OUT_OF_RESOURCES;
    CoverageTupleQueueSnapshot result;
    result.count = tuples.size();
    if (!plan.tupleProvenanceSpan || plan.tupleProvenanceSpan > UINT64_MAX - 7)
      return TALOS_RT_INVALID_DESIGN;
    result.valueSize = (plan.tupleProvenanceSpan + 7) / 8;
    result.fourState = (plan.tupleFlags & CrossTupleFourState) != 0;
    uint64_t byteLimit = std::min<uint64_t>(ParseLimits{}.maxSectionBytes,
                                            std::numeric_limits<size_t>::max());
    if (result.valueSize > byteLimit ||
        (result.count && result.valueSize > byteLimit / result.count))
      return TALOS_RT_OUT_OF_RESOURCES;
    result.value.resize(result.count * result.valueSize);
    if (result.fourState)
      result.unknown.resize(result.value.size());
    for (size_t index = 0; index != tuples.size(); ++index) {
      auto read = [&](uint32_t bit) {
        return (tuples[index][bit / 64] >> (bit % 64)) & 1;
      };
      auto write = [&](std::vector<uint8_t> &plane, uint64_t bit, bool one) {
        if (one)
          plane[index * result.valueSize + bit / 8] |= uint8_t{1} << (bit % 8);
      };
      for (size_t ordinal = 0; ordinal != axes.size(); ++ordinal) {
        const auto &axis = axes[ordinal];
        const auto &target =
            prepared.database().crossTargets[plan.firstTarget + ordinal];

        for (uint32_t bit = 0; bit != axis.width; ++bit) {
          bool aval =
              read(values->getWidth() - 1 - axis.valueAvalVariables[bit]);
          if (axis.signedness == CoverageSignedness::Signed &&
              bit == axis.width - 1)
            aval = !aval;
          write(result.value, target.tupleBitOffset + bit, aval);
          bool bval =
              read(values->getWidth() - 1 - axis.valueBvalVariables[bit]);
          if (bval && !result.fourState)
            return TALOS_RT_INVALID_DESIGN;
          if (result.fourState)
            write(result.unknown, target.tupleBitOffset + bit, bval);
        }
      }
    }
    output = std::move(result);
    return TALOS_RT_OK;
  }
};

void initializeSelectionIndex(PreparedFunctionalConstruction &index,
                              const talos::coverage::Database &schema,
                              FunctionalCoverageSetQueryIndex &queries,
                              uint64_t type,
                              const talos::coverage::Digest &configuration,
                              const std::unordered_set<uint64_t> &suppressed);

std::shared_ptr<PreparedCrossValueIndex>
selectionKernel(PreparedFunctionalConstruction &index,
                const talos::coverage::CrossPlan &plan);

talos_rt_status resolvedFunctionalBinIntersectsValueSet(
    const talos::coverage::Database &schema, uint64_t type,
    const talos::coverage::Digest &configuration, uint64_t bin,
    const talos::coverage::ResolvedFunctionalValueSet &selection,
    const std::unordered_set<uint64_t> &suppressedTransitionAlternatives,
    FunctionalCoverageSetQueryIndex &setQueries, bool &result);
bool crossSelectorUsesWith(const talos::coverage::Database &schema,
                           const talos::coverage::CrossSelectorNode &root,
                           FunctionalCoverageSetQueryIndex &setQueries);
bool crossSelectorUsesSet(const talos::coverage::Database &schema,
                          const talos::coverage::CrossSelectorNode &root,
                          FunctionalCoverageSetQueryIndex &setQueries);

talos_rt_status resolvedCrossSelectorSetCandidates(
    const talos::coverage::Database &schema, uint64_t type,
    const talos::coverage::Digest &configuration, uint64_t resolvedCross,
    const talos::coverage::CrossSelectorNode &root,
    const std::vector<std::vector<uint64_t>> &targetBins,
    const std::unordered_set<uint64_t> &suppressedTransitionAlternatives,
    FunctionalCoverageSetQueryIndex &setQueries,
    std::vector<std::vector<uint64_t>> &result);
talos_rt_status
emitFunctionalOverlapWarnings(const talos::coverage::Database &schema,
                              uint64_t type,
                              const talos::coverage::Digest &configuration);

IndexMap<uint64_t, FunctionalCoverageConstructionSchemas::TypeProfile>
staticFunctionalTypeProfiles(const talos::coverage::Database &schema);

talos_rt_status ensureFunctionalConstructionSchemas(CoverageState &coverage);

talos_rt_status indexFunctionalConfigurations(CoverageState &coverage);

talos_rt_status resolveStaticFunctionalType(
    talos_rt_context *context, talos::coverage::Database &destination,
    uint64_t typeID, const talos_rt_functional_value_v1 *expressions,
    uint64_t expressionCount, talos::coverage::Digest &resolvedConfiguration,
    const FunctionalCoverageConstructionSchemas &templates,
    PreparedFunctionalConstruction *prepared = nullptr,
    const talos::coverage::Database *sourceSchema = nullptr);

talos_rt_status validateFunctionalTypeOptionOwner(CoverageState &coverage,
                                                  uint64_t typeID,
                                                  uint64_t itemID);

talos_rt_status
bindResolvedFunctionalType(CoverageState &coverage, uint64_t typeID,
                           const talos::coverage::Digest &configuration,
                           FunctionalCoverageTypeState *&result);

talos_rt_status
bindFunctionalType(talos_rt_context *context, CoverageState &coverage,
                   uint64_t typeID, FunctionalCoverageTypeState *&result,
                   const talos_rt_functional_value_v1 *expressions = nullptr,
                   uint64_t expressionCount = 0);

template <typename Entry>
std::vector<const Entry *> schemaOrdered(const std::vector<Entry> &entries,
                                         uint64_t typeID, bool constructor) {
  std::vector<const Entry *> result;
  // Rows are already owner-filtered in these construction/configuration
  // projections. Borrowed nominal identities have no expression rows.
  // Resolving each expression's owner again would make batching quadratic.
  for (const auto &entry : entries) {
    if constexpr (std::is_same_v<Entry, talos::coverage::FunctionalFormal>) {
      if (entry.type == typeID &&
          (entry.kind == talos::coverage::FunctionalFormalKind::Constructor) ==
              constructor)
        result.push_back(&entry);
    } else {
      using Phase = talos::coverage::FunctionalExpressionEvaluationPhase;
      const bool selected =
          constructor ? (entry.evaluationPhase == Phase::Constructor ||
                         entry.evaluationPhase == Phase::Option)
                      : entry.evaluationPhase == Phase::Sample;
      if (selected)
        result.push_back(&entry);
    }
  }
  sortByKey(result.begin(), result.end(), [](const auto *row) {
    if constexpr (std::is_same_v<Entry, talos::coverage::FunctionalFormal>)
      return row->ordinal;
    else
      return std::tie(row->evaluationPhase, row->resultOrdinal);
  });
  return result;
}

talos_rt_status resolvedFunctionalBinIntersectsValueSet(
    const talos::coverage::Database &schema, uint64_t type,
    const talos::coverage::Digest &configuration, uint64_t binID,
    const talos::coverage::ResolvedFunctionalValueSet &selection,
    const std::unordered_set<uint64_t> &suppressedTransitionAlternatives,
    FunctionalCoverageSetQueryIndex &setQueries, bool &result);

inline int compareIntegralBitVectors(const std::vector<uint64_t> &left,
                                     const std::vector<uint64_t> &right) {
  for (size_t reverse = left.size(); reverse != 0; --reverse) {
    size_t ordinal = reverse - 1;
    if (left[ordinal] != right[ordinal])
      return left[ordinal] < right[ordinal] ? -1 : 1;
  }
  return 0;
}

inline std::vector<uint64_t>
coveragePrefixHigh(const std::vector<uint64_t> &prefix, int64_t remainingBit,
                   uint32_t bitWidth) {
  std::vector<uint64_t> high = prefix;
  if (remainingBit >= 0) {
    uint32_t limb = static_cast<uint32_t>(remainingBit) / 64;
    for (uint32_t ordinal = 0; ordinal < limb; ++ordinal)
      high[ordinal] = UINT64_MAX;
    high[limb] |= lowBitsMask(static_cast<uint32_t>(remainingBit) % 64 + 1);
  }
  if (bitWidth % 64)
    high.back() &= lowBitsMask(bitWidth % 64);
  return high;
}

inline bool coverageShapeContainsPrefix(const IntegralCoverageShape &shape,
                                        const std::vector<uint64_t> &prefix,
                                        int64_t remainingBit,
                                        uint32_t bitWidth) {
  if (!coverageShapeIntersectsPrefix(shape, prefix, remainingBit, bitWidth))
    return false;
  if (shape.interval) {
    std::vector<uint64_t> high =
        coveragePrefixHigh(prefix, remainingBit, bitWidth);
    return compareIntegralBitVectors(shape.low, prefix) <= 0 &&
           compareIntegralBitVectors(shape.high, high) >= 0;
  }
  if (remainingBit < 0)
    return true;
  uint32_t lastFreeLimb = static_cast<uint32_t>(remainingBit) / 64;
  for (uint32_t ordinal = 0; ordinal <= lastFreeLimb; ++ordinal) {
    uint64_t free =
        ordinal < lastFreeLimb
            ? UINT64_MAX
            : lowBitsMask(static_cast<uint32_t>(remainingBit) % 64 + 1);
    if (~shape.wildcard[ordinal] & free)
      return false;
  }
  return true;
}

const talos::coverage::ResolvedFunctionalItem *
findResolvedFunctionalItem(const CoverageState &coverage, uint64_t typeID,
                           const talos::coverage::Digest &configuration,
                           uint64_t templateItem);

} // namespace talos::runtime::coverage

namespace coverage = talos::runtime::coverage;

#endif // TALOS_RUNTIME_LIB_COVERAGESHARED_H
