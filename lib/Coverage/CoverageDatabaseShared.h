//===- CoverageDatabaseShared.h - Codec and validator helpers ---*- C++ -*-===//
//
// CoverageDatabase.cpp (the .obcov codec) and CoverageDatabaseValidator.cpp
// (validate()) share these declarations, in namespace talos::coverage::detail;
// each file names them through using-declarations.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_COVERAGE_COVERAGEDATABASESHARED_H
#define TALOS_LIB_COVERAGE_COVERAGEDATABASESHARED_H

#include "talos/Coverage/CoverageDatabase.h"

#include "CoverageIndex.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace talos::coverage::detail {

inline constexpr uint32_t KnownHeaderFlags = 0;
inline constexpr uint64_t NoRecord = UINT64_MAX;

inline void setDiagnostic(Diagnostic *diagnostic, Status status,
                          uint64_t offset, SectionKind section, uint64_t record,
                          const char *field, std::string detail = {}) {
  if (!diagnostic)
    return;
  diagnostic->status = status;
  diagnostic->offset = offset;
  diagnostic->section = section;
  diagnostic->record = record;
  diagnostic->field = field;
  diagnostic->detail = std::move(detail);
}

inline bool validUtf8(const std::string &text) {
  const auto *data = reinterpret_cast<const uint8_t *>(text.data());
  size_t index = 0;
  while (index < text.size()) {
    uint8_t first = data[index++];
    if (first < 0x80)
      continue;
    unsigned count = first >= 0xf0   ? 3
                     : first >= 0xe0 ? 2
                     : first >= 0xc2 ? 1
                                     : 0;
    if (!count || index + count > text.size())
      return false;
    uint32_t code = first & ((1u << (6 - count)) - 1);
    for (unsigned i = 0; i != count; ++i) {
      if ((data[index] & 0xc0) != 0x80)
        return false;
      code = (code << 6) | (data[index++] & 0x3f);
    }
    if ((count == 1 && code < 0x80) || (count == 2 && code < 0x800) ||
        (count == 3 && code < 0x10000) || code > 0x10ffff ||
        (code >= 0xd800 && code <= 0xdfff))
      return false;
  }
  return true;
}

template <typename T, typename GetKey>
auto indexRecords(const std::vector<T> &records, GetKey getKey) {
  using Key =
      typename detail::OwnedIndexKey<decltype(getKey(records.front()))>::type;
  IndexMap<Key, const T *> index;
  for (const T &row : records)
    index.emplace(getKey(row), &row);
  return index;
}

template <typename T> auto indexRecords(const std::vector<T> &records) {
  return indexRecords(records, [](const T &row) { return row.id; });
}

template <typename Key, typename T>
const T *lookupRecord(const IndexMap<Key, const T *> &index, const Key &key) {
  auto found = index.find(key);
  return found == index.end() ? nullptr : found->second;
}

inline bool isNil(const UUID &uuid) {
  return std::all_of(uuid.begin(), uuid.end(),
                     [](uint8_t byte) { return byte == 0; });
}

using ConfigurationKey = std::pair<uint64_t, Digest>;

// Views borrow rows from one immutable database. Payload spans still address
// that database, so no rebasing or copying is needed to hash a configuration.
struct ConfigurationView {
  const FunctionalConfiguration *configuration = nullptr;
  RecordRange<FunctionalConfigurationOption> functionalConfigurationOptions;
  RecordRange<ResolvedFunctionalItem> resolvedFunctionalItems;
  RecordRange<ResolvedFunctionalBin> resolvedFunctionalBins;
  RecordRange<ResolvedFunctionalValueSet> resolvedFunctionalValueSets;
  RecordRange<ResolvedFunctionalBinPlan> resolvedFunctionalBinPlans;
  RecordRange<ResolvedFunctionalBinGroup> resolvedFunctionalBinGroups;
  RecordRange<ResolvedTransitionAlternative> resolvedTransitionAlternatives;
  RecordRange<ResolvedTransitionExpansionGroup>
      resolvedTransitionExpansionGroups;
  RecordRange<ResolvedCrossPlan> resolvedCrossPlans;
  RecordRange<ResolvedCrossAutomaticNode> resolvedCrossAutomaticNodes;
  RecordRange<ResolvedCrossSelectorBinding> resolvedCrossSelectorBindings;
  RecordRange<ResolvedFunctionalTupleSet> resolvedFunctionalTupleSets;
};

struct ConfigurationIndex {
  IndexMap<ConfigurationKey, ConfigurationView> views;
  IndexMap<uint64_t, const FunctionalBin *> templateBins;
  explicit ConfigurationIndex(const Database &db)
      : templateBins(indexRecords(db.functionalBins)) {
    for (const auto &configuration : db.functionalConfigurations)
      views[{configuration.type, configuration.configuration}].configuration =
          &configuration;
    auto add = [&](const auto &rows, auto member) {
      for (const auto &row : rows)
        (views[{row.type, row.configuration}].*member).rows.push_back(&row);
    };
    add(db.functionalConfigurationOptions,
        &ConfigurationView::functionalConfigurationOptions);
    add(db.resolvedFunctionalItems,
        &ConfigurationView::resolvedFunctionalItems);
    add(db.resolvedFunctionalBins, &ConfigurationView::resolvedFunctionalBins);
    add(db.resolvedFunctionalValueSets,
        &ConfigurationView::resolvedFunctionalValueSets);
    add(db.resolvedFunctionalBinPlans,
        &ConfigurationView::resolvedFunctionalBinPlans);
    add(db.resolvedFunctionalBinGroups,
        &ConfigurationView::resolvedFunctionalBinGroups);
    add(db.resolvedTransitionAlternatives,
        &ConfigurationView::resolvedTransitionAlternatives);
    add(db.resolvedTransitionExpansionGroups,
        &ConfigurationView::resolvedTransitionExpansionGroups);
    add(db.resolvedCrossPlans, &ConfigurationView::resolvedCrossPlans);
    add(db.resolvedCrossAutomaticNodes,
        &ConfigurationView::resolvedCrossAutomaticNodes);
    add(db.resolvedCrossSelectorBindings,
        &ConfigurationView::resolvedCrossSelectorBindings);
    add(db.resolvedFunctionalTupleSets,
        &ConfigurationView::resolvedFunctionalTupleSets);
  }
  const ConfigurationView &get(uint64_t type,
                               const Digest &configuration) const {
    auto found = views.find({type, configuration});
    static const ConfigurationView empty;
    return found == views.end() ? empty : found->second;
  }
};

// The digest of one configuration of a functional type: the rows the index's
// view of it holds (ConfigurationIndex::get), with their resolved ids when
// includeResolvedIDs. Without the ids it is the configuration's key, which
// validate() checks and a merge compares.
Digest computeConfigurationBundleDigest(const Database &db,
                                        const ConfigurationIndex &index,
                                        uint64_t type,
                                        const Digest &configuration,
                                        bool includeResolvedIDs);

} // namespace talos::coverage::detail

#endif
