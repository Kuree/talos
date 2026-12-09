//===- CoverageDatabase.cpp - portable .obcov codec ---------------------===//

#include "talos/Coverage/CoverageDatabase.h"

#include "CoverageDatabaseShared.h"
#include "CoverageFileSupport.h"
#include "CoverageIndex.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <new>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <type_traits>

#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
#define TALOS_COVERAGE_HAS_EXCEPTIONS 1
#else
#define TALOS_COVERAGE_HAS_EXCEPTIONS 0
#endif

namespace talos::coverage {
namespace {

using detail::computeConfigurationBundleDigest;
using detail::ConfigurationIndex;
using detail::ConfigurationKey;
using detail::ConfigurationView;
using detail::IndexMap;
using detail::indexRecords;
using detail::IndexSet;
using detail::isNil;
using detail::KnownHeaderFlags;
using detail::lookupRecord;
using detail::NoRecord;
using detail::setDiagnostic;
using detail::sortByKey;
using detail::validUtf8;

struct SectionDescriptor {
  SectionKind kind;
  uint32_t recordSize;
  bool required;
  bool staticSchema;
};
struct FieldDescriptor {
  const char *name;
  uint32_t offset;
  uint32_t width;
  CoverageFieldEncoding encoding;
  CoverageFieldSemantic semantic;
  CoverageFieldDomain domain;
  bool nullable;
  int64_t validMask;
  const char *pairedField;
};
struct DomainDescriptor {
  CoverageFieldDomain domain;
  CoverageFieldDomainKind kind;
  uint32_t targetSection;
  const uint32_t *values;
  uint32_t valueCount;
};
struct RecordDescriptor {
  SectionKind section;
  const char *name;
  uint32_t size;
  const FieldDescriptor *fields;
  uint32_t fieldCount;
};
#include "talos/Coverage/CoverageFormatParser.h.inc"
#include "talos/Coverage/CoverageFormatSerializer.h.inc"

constexpr uint32_t RequiredSection = 1;

bool addOverflow(uint64_t left, uint64_t right, uint64_t &result) {
  if (right > UINT64_MAX - left)
    return true;
  result = left + right;
  return false;
}

bool mulOverflow(uint64_t left, uint64_t right, uint64_t &result) {
  if (left && right > UINT64_MAX / left)
    return true;
  result = left * right;
  return false;
}

uint64_t align8(uint64_t value) {
  return value > UINT64_MAX - 7 ? UINT64_MAX : (value + 7) & ~uint64_t{7};
}

uint32_t read32(const uint8_t *data) {
  return uint32_t(data[0]) | uint32_t(data[1]) << 8 | uint32_t(data[2]) << 16 |
         uint32_t(data[3]) << 24;
}

uint64_t read64(const uint8_t *data) {
  return uint64_t(read32(data)) | uint64_t(read32(data + 4)) << 32;
}

struct HeaderBytes {
  std::vector<uint8_t> value;

  bool reserve(uint64_t amount) {
    if (amount > value.max_size())
      return false;
    value.reserve(static_cast<size_t>(amount));
    return true;
  }
  void u32(uint32_t v) {
    value.push_back(uint8_t(v));
    value.push_back(uint8_t(v >> 8));
    value.push_back(uint8_t(v >> 16));
    value.push_back(uint8_t(v >> 24));
  }
  void u64(uint64_t v) {
    u32(uint32_t(v));
    u32(uint32_t(v >> 32));
  }
  void raw(const uint8_t *data, size_t size) {
    value.insert(value.end(), data, data + size);
  }
  template <size_t N> void raw(const std::array<uint8_t, N> &data) {
    raw(data.data(), data.size());
  }
  void zero(size_t size) { value.insert(value.end(), size, uint8_t{0}); }
  void pad8() {
    zero(static_cast<size_t>(align8(value.size()) - value.size()));
  }
};

struct Bytes {
  WriteCallback callback = nullptr;
  void *user = nullptr;
  uint64_t size = 0;
  bool good = true;
  Status status = Status::Ok;
  uint64_t recordIndex = 0;
  const char *field = nullptr;

  void reset(WriteCallback nextCallback, void *nextUser) {
    callback = nextCallback;
    user = nextUser;
    size = 0;
    good = true;
    status = Status::Ok;
    recordIndex = 0;
    field = nullptr;
  }
  void raw(const uint8_t *data, size_t count) {
    if (count > UINT64_MAX - size) {
      good = false;
      status = Status::IntegerOverflow;
      return;
    }
    size += count;
    if (good && callback && count && !callback(data, count, user)) {
      good = false;
      status = Status::IoError;
    }
  }
  template <size_t N> void raw(const std::array<uint8_t, N> &data) {
    raw(data.data(), data.size());
  }
  void u32(uint32_t value) {
    uint8_t data[4];
    for (uint32_t i = 0; i != 4; ++i)
      data[i] = static_cast<uint8_t>(value >> (i * 8));
    raw(data, sizeof(data));
  }
  void zero(size_t count) {
    static constexpr uint8_t zeros[8] = {};
    while (count) {
      size_t chunk = std::min(count, sizeof(zeros));
      raw(zeros, chunk);
      count -= chunk;
    }
  }
  template <typename Record, typename Populate> void record(Populate populate) {
    std::array<uint8_t, Record::Size> data{};
    populate(data.data());
    const RecordDescriptor *descriptor =
        recordDescriptor(SerializerRecordDescriptors, Record::Section);
    const FieldDescriptor *invalidField = nullptr;
    if (!descriptor || !SerializerValidatePhysicalRecord(
                           *descriptor, data.data(),
                           [](const FieldDescriptor &, uint64_t,
                              const uint8_t *) { return true; },
                           invalidField)) {
      good = false;
      status = invalidField &&
                       (invalidField->semantic == CoverageFieldSemantic::Enum ||
                        invalidField->semantic == CoverageFieldSemantic::Flags)
                   ? Status::InvalidEnum
                   : Status::InvalidDatabase;
      field = invalidField ? invalidField->name : "record";
      return;
    }
    raw(data);
    if (good)
      ++recordIndex;
  }
};

class SHA256 {
public:
  SHA256() { reset(); }
  void update(const uint8_t *data, size_t size) {
    total += size;
    while (size) {
      size_t take = std::min(size, sizeof(buffer) - used);
      std::memcpy(buffer + used, data, take);
      used += take;
      data += take;
      size -= take;
      if (used == sizeof(buffer)) {
        transform(buffer);
        used = 0;
      }
    }
  }
  Digest finish() {
    uint64_t bits = total * 8;
    buffer[used++] = 0x80;
    if (used > 56) {
      std::memset(buffer + used, 0, 64 - used);
      transform(buffer);
      used = 0;
    }
    std::memset(buffer + used, 0, 56 - used);
    for (unsigned i = 0; i != 8; ++i)
      buffer[63 - i] = uint8_t(bits >> (i * 8));
    transform(buffer);
    Digest digest{};
    for (unsigned i = 0; i != 8; ++i)
      for (unsigned j = 0; j != 4; ++j)
        digest[i * 4 + j] = uint8_t(state[i] >> (24 - j * 8));
    return digest;
  }

private:
  uint32_t state[8]{};
  uint8_t buffer[64]{};
  size_t used = 0;
  uint64_t total = 0;

  static uint32_t rotate(uint32_t value, unsigned amount) {
    return (value >> amount) | (value << (32 - amount));
  }
  void reset() {
    static constexpr uint32_t initial[] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372,
                                           0xa54ff53a, 0x510e527f, 0x9b05688c,
                                           0x1f83d9ab, 0x5be0cd19};
    std::copy(std::begin(initial), std::end(initial), state);
    used = 0;
    total = 0;
  }
  void transform(const uint8_t *block) {
    static constexpr uint32_t constants[] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1,
        0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3,
        0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786,
        0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
        0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13,
        0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b,
        0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a,
        0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
        0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t words[64];
    for (unsigned i = 0; i != 16; ++i)
      words[i] = uint32_t(block[i * 4]) << 24 |
                 uint32_t(block[i * 4 + 1]) << 16 |
                 uint32_t(block[i * 4 + 2]) << 8 | uint32_t(block[i * 4 + 3]);
    for (unsigned i = 16; i != 64; ++i) {
      uint32_t s0 = rotate(words[i - 15], 7) ^ rotate(words[i - 15], 18) ^
                    (words[i - 15] >> 3);
      uint32_t s1 = rotate(words[i - 2], 17) ^ rotate(words[i - 2], 19) ^
                    (words[i - 2] >> 10);
      words[i] = words[i - 16] + s0 + words[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (unsigned i = 0; i != 64; ++i) {
      uint32_t s1 = rotate(e, 6) ^ rotate(e, 11) ^ rotate(e, 25);
      uint32_t ch = (e & f) ^ ((~e) & g);
      uint32_t t1 = h + s1 + ch + constants[i] + words[i];
      uint32_t s0 = rotate(a, 2) ^ rotate(a, 13) ^ rotate(a, 22);
      uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint32_t t2 = s0 + maj;
      h = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
  }
};

struct StringTable {
  std::vector<std::string> strings;
  IndexMap<std::string, uint32_t> indexes;
  uint32_t get(const std::string &text) const { return indexes.at(text); }
};

Status collectStrings(const Database &database, StringTable &result) {
  IndexSet<std::string> unique;
  unique.insert("");
  unique.insert(database.producer);
  for (const auto &v : database.sourceFiles)
    unique.insert(v.path);
  for (const auto &v : database.linePoints)
    unique.insert(v.macroName);
  for (const auto &v : database.assertionPoints)
    unique.insert(v.name);
  for (const auto &v : database.fsmStates) {
    unique.insert(v.machineName);
    unique.insert(v.name);
  }
  for (const auto &v : database.scopes) {
    unique.insert(v.name);
    unique.insert(v.definition);
  }
  for (const auto &v : database.toggleObjects)
    unique.insert(v.name);
  for (const auto &v : database.toggleDimensions)
    unique.insert(v.name);
  for (const auto &v : database.functionalTypes)
    unique.insert(v.name);
  for (const auto &v : database.functionalTypes)
    unique.insert(v.hierarchy);
  for (const auto &v : database.functionalItems) {
    unique.insert(v.name);
    unique.insert(v.hierarchy);
  }
  for (const auto &v : database.functionalBins) {
    unique.insert(v.name);
    unique.insert(v.hierarchy);
  }
  for (const auto &v : database.functionalFormals)
    unique.insert(v.name);
  for (const auto &v : database.resolvedFunctionalItems) {
    unique.insert(v.name);
    unique.insert(v.hierarchy);
  }
  for (const auto &v : database.resolvedFunctionalBins) {
    unique.insert(v.name);
    unique.insert(v.hierarchy);
  }
  for (const auto &v : database.functionalConfigurationOptions)
    unique.insert(v.stringValue);
  for (const auto &v : database.functionalSourceRanges)
    unique.insert(v.macroName);
  for (const auto &v : database.exclusions)
    unique.insert(v.reason);
  for (const auto &v : database.runs) {
    unique.insert(v.name);
    for (const auto &tag : v.tags) {
      unique.insert(tag.first);
      unique.insert(tag.second);
    }
  }
  for (const auto &v : database.resolvedInstances)
    unique.insert(v.name);
  for (const auto &v : database.resolvedInstanceOptions)
    unique.insert(v.stringValue);
  for (const auto &v : database.illegalBinDiagnostics)
    unique.insert(v.message);
  result.strings.assign(unique.begin(), unique.end());
  if (result.strings.size() > UINT32_MAX)
    return Status::IntegerOverflow;
  for (size_t i = 0; i != result.strings.size(); ++i)
    result.indexes.emplace(result.strings[i], static_cast<uint32_t>(i));
  return Status::Ok;
}

struct EncodedSection {
  SectionKind kind;
  uint32_t flags = 0;
  uint64_t count = 0;
  uint64_t size = 0;
};

template <typename T, typename GetKey>
std::vector<T> sorted(const std::vector<T> &input, GetKey getKey) {
  std::vector<T> result = input;
  sortByKey(result.begin(), result.end(), getKey);
  return result;
}

Status planSections(const Database &db, const StringTable &strings,
                    std::vector<EncodedSection> &sections) {
  sections.clear();
  if (strings.strings.size() > UINT32_MAX ||
      db.functionalTypes.size() > UINT32_MAX)
    return Status::IntegerOverflow;
  uint64_t stringBytes = 0;
  for (const std::string &text : strings.strings) {
    if (text.size() > UINT32_MAX)
      return Status::IntegerOverflow;
    uint64_t entryBytes = 0;
    if (addOverflow(uint64_t{4}, text.size(), entryBytes) ||
        entryBytes > UINT64_MAX - 3 ||
        addOverflow(stringBytes, (entryBytes + 3) & ~uint64_t{3}, stringBytes))
      return Status::IntegerOverflow;
  }
  uint64_t tagCount = 0;
  for (const Run &run : db.runs) {
    if (run.tags.size() > UINT32_MAX ||
        addOverflow(tagCount, run.tags.size(), tagCount))
      return Status::IntegerOverflow;
  }
  if (tagCount == UINT64_MAX)
    return Status::IntegerOverflow;
  auto add = [&](SectionKind kind, uint64_t count, bool required = false) {
    const RecordDescriptor *record = nullptr;
    for (const RecordDescriptor &candidate : ParserRecordDescriptors)
      if (candidate.section == kind) {
        record = &candidate;
        break;
      }
    uint64_t bytes = 0;
    if ((kind != SectionKind::Strings && !record) ||
        (record && mulOverflow(count, record->size, bytes)))
      return false;
    if (kind == SectionKind::Strings)
      bytes = stringBytes;
    sections.push_back({kind, required ? RequiredSection : 0, count, bytes});
    return true;
  };
#define TALOS_COVERAGE_PLAN(KIND, COUNT)                                       \
  if (!add(SectionKind::KIND, (COUNT)))                                        \
  return Status::IntegerOverflow
  if (!add(SectionKind::Strings, strings.strings.size(), true))
    return Status::IntegerOverflow;
  TALOS_COVERAGE_PLAN(SourceFiles, db.sourceFiles.size());
  TALOS_COVERAGE_PLAN(Scopes, db.scopes.size());
  TALOS_COVERAGE_PLAN(LinePoints, db.linePoints.size());
  TALOS_COVERAGE_PLAN(ToggleObjects, db.toggleObjects.size());
  TALOS_COVERAGE_PLAN(ToggleTypeDimensions, db.toggleDimensions.size());
  TALOS_COVERAGE_PLAN(FunctionalTypes, db.functionalTypes.size());
  TALOS_COVERAGE_PLAN(FunctionalItems, db.functionalItems.size());
  TALOS_COVERAGE_PLAN(FunctionalBins, db.functionalBins.size());
  TALOS_COVERAGE_PLAN(TransitionPrograms, db.transitionPrograms.size());
  TALOS_COVERAGE_PLAN(CrossPlans, db.crossPlans.size());
  TALOS_COVERAGE_PLAN(Exclusions, db.exclusions.size());
  TALOS_COVERAGE_PLAN(Runs, db.runs.size());
  TALOS_COVERAGE_PLAN(ResolvedCovergroupInstances, db.resolvedInstances.size());
  TALOS_COVERAGE_PLAN(Counters, db.counters.size());
  TALOS_COVERAGE_PLAN(SparseCrossTuples, db.sparseCrossTuples.size());
  TALOS_COVERAGE_PLAN(IllegalBinDiagnostics, db.illegalBinDiagnostics.size());
  TALOS_COVERAGE_PLAN(UserMetadata, tagCount + 1);
  TALOS_COVERAGE_PLAN(FunctionalSourceRanges, db.functionalSourceRanges.size());
  TALOS_COVERAGE_PLAN(TransitionAlternatives, db.transitionAlternatives.size());
  TALOS_COVERAGE_PLAN(TransitionSteps, db.transitionSteps.size());
  TALOS_COVERAGE_PLAN(CrossTargets, db.crossTargets.size());
  TALOS_COVERAGE_PLAN(CrossBins, db.crossBins.size());
  TALOS_COVERAGE_PLAN(CrossSelectorNodes, db.crossSelectorNodes.size());
  TALOS_COVERAGE_PLAN(CrossSelectorOperands, db.crossSelectorOperands.size());
  TALOS_COVERAGE_PLAN(SparseCrossTupleComponents,
                      db.sparseCrossTupleComponents.size());
  TALOS_COVERAGE_PLAN(FunctionalValueSets, db.functionalValueSets.size());
  TALOS_COVERAGE_PLAN(FunctionalValueAtoms, db.functionalValueAtoms.size());
  TALOS_COVERAGE_PLAN(FunctionalValueLimbs, db.functionalValueLimbs.size());
  TALOS_COVERAGE_PLAN(FunctionalExpressions, db.functionalExpressions.size());
  TALOS_COVERAGE_PLAN(FunctionalConfigurations,
                      db.functionalConfigurations.size());
  TALOS_COVERAGE_PLAN(ResolvedFunctionalItems,
                      db.resolvedFunctionalItems.size());
  TALOS_COVERAGE_PLAN(ResolvedFunctionalBins, db.resolvedFunctionalBins.size());
  TALOS_COVERAGE_PLAN(ResolvedTransitionSteps,
                      db.resolvedTransitionSteps.size());
  TALOS_COVERAGE_PLAN(ResolvedCrossPlans, db.resolvedCrossPlans.size());
  TALOS_COVERAGE_PLAN(ResolvedCrossSelectorBindings,
                      db.resolvedCrossSelectorBindings.size());
  TALOS_COVERAGE_PLAN(ResolvedFunctionalValueSets,
                      db.resolvedFunctionalValueSets.size());
  TALOS_COVERAGE_PLAN(ResolvedFunctionalValueAtoms,
                      db.resolvedFunctionalValueAtoms.size());
  TALOS_COVERAGE_PLAN(ResolvedFunctionalValueLimbs,
                      db.resolvedFunctionalValueLimbs.size());
  TALOS_COVERAGE_PLAN(FunctionalBinPlans, db.functionalBinPlans.size());
  TALOS_COVERAGE_PLAN(FunctionalTupleSets, db.functionalTupleSets.size());
  TALOS_COVERAGE_PLAN(FunctionalTupleSetTuples,
                      db.functionalTupleSetTuples.size());
  TALOS_COVERAGE_PLAN(FunctionalTupleSetComponents,
                      db.functionalTupleSetComponents.size());
  TALOS_COVERAGE_PLAN(FunctionalOptionPlans, db.functionalOptionPlans.size());
  TALOS_COVERAGE_PLAN(FunctionalConfigurationOptions,
                      db.functionalConfigurationOptions.size());
  TALOS_COVERAGE_PLAN(ResolvedFunctionalBinPlans,
                      db.resolvedFunctionalBinPlans.size());
  TALOS_COVERAGE_PLAN(ResolvedFunctionalTupleSets,
                      db.resolvedFunctionalTupleSets.size());
  TALOS_COVERAGE_PLAN(ResolvedFunctionalTupleSetTuples,
                      db.resolvedFunctionalTupleSetTuples.size());
  TALOS_COVERAGE_PLAN(ResolvedFunctionalTupleSetComponents,
                      db.resolvedFunctionalTupleSetComponents.size());
  TALOS_COVERAGE_PLAN(ResolvedTransitionAlternatives,
                      db.resolvedTransitionAlternatives.size());
  TALOS_COVERAGE_PLAN(ResolvedFunctionalBinGroups,
                      db.resolvedFunctionalBinGroups.size());
  TALOS_COVERAGE_PLAN(ResolvedTransitionExpansionGroups,
                      db.resolvedTransitionExpansionGroups.size());
  TALOS_COVERAGE_PLAN(ResolvedCrossAutomaticBinCountLimbs,
                      db.resolvedCrossAutomaticBinCountLimbs.size());
  TALOS_COVERAGE_PLAN(ResolvedCrossAutomaticNodes,
                      db.resolvedCrossAutomaticNodes.size());
  TALOS_COVERAGE_PLAN(ResolvedCrossAutomaticEdges,
                      db.resolvedCrossAutomaticEdges.size());
  TALOS_COVERAGE_PLAN(FunctionalFormals, db.functionalFormals.size());
  TALOS_COVERAGE_PLAN(ResolvedInstanceOptions,
                      db.resolvedInstanceOptions.size());
  TALOS_COVERAGE_PLAN(FunctionalContainerTypes,
                      db.functionalContainerTypes.size());
  TALOS_COVERAGE_PLAN(FunctionalAggregateTypes,
                      db.functionalAggregateTypes.size());
  TALOS_COVERAGE_PLAN(FunctionalClassTypes, db.functionalClassTypes.size());
  TALOS_COVERAGE_PLAN(FunctionalVirtualInterfaceTypes,
                      db.functionalVirtualInterfaceTypes.size());
  TALOS_COVERAGE_PLAN(FunctionalVirtualInterfaceScopes,
                      db.functionalVirtualInterfaceScopes.size());
  TALOS_COVERAGE_PLAN(CrossPredicateNodes, db.crossPredicateNodes.size());
  TALOS_COVERAGE_PLAN(CrossPredicateOperands, db.crossPredicateOperands.size());
  TALOS_COVERAGE_PLAN(AssertionPoints, db.assertionPoints.size());
  TALOS_COVERAGE_PLAN(FSMStates, db.fsmStates.size());
#undef TALOS_COVERAGE_PLAN
  return Status::Ok;
}

Status encodeSections(const Database &db, const StringTable &strings,
                      WriteCallback callback, void *user,
                      const std::vector<EncodedSection> &sections,
                      SectionKind *failedSection = nullptr,
                      uint64_t *failedRecord = nullptr,
                      const char **failedField = nullptr) {
  size_t sectionIndex = 0;
  Bytes current;
  bool haveCurrent = false;
  bool allGood = true;
  Status failure = Status::Ok;
  SectionKind currentKind = SectionKind::Strings;
  auto finish = [&]() {
    if (!haveCurrent)
      return true;
    if (!current.good) {
      allGood = false;
      if (failure == Status::Ok) {
        failure = current.status;
        if (failedRecord)
          *failedRecord = current.recordIndex;
        if (failedField)
          *failedField = current.field;
      }
      if (failedSection)
        *failedSection = currentKind;
      return false;
    }
    if (sectionIndex == 0 || sections[sectionIndex - 1].size != current.size) {
      allGood = false;
      if (failure == Status::Ok)
        failure = Status::InvalidDatabase;
      if (failedSection)
        *failedSection = currentKind;
      return false;
    }
    if (align8(current.size) == UINT64_MAX) {
      allGood = false;
      if (failure == Status::Ok)
        failure = Status::IntegerOverflow;
      return false;
    }
    size_t padding = static_cast<size_t>(align8(current.size) - current.size);
    current.zero(padding);
    if (!current.good) {
      allGood = false;
      if (failure == Status::Ok)
        failure = current.status;
      if (failedSection)
        *failedSection = currentKind;
      return false;
    }
    return true;
  };
  auto add = [&](SectionKind kind, uint64_t count,
                 bool required = false) -> Bytes & {
    finish();
    uint32_t flags = required ? RequiredSection : 0;
    if (sectionIndex >= sections.size() ||
        sections[sectionIndex].kind != kind ||
        sections[sectionIndex].flags != flags ||
        sections[sectionIndex].count != count) {
      allGood = false;
      if (failedSection)
        *failedSection = kind;
      if (failure == Status::Ok)
        failure = Status::InvalidDatabase;
    }
    currentKind = kind;
    ++sectionIndex;
    haveCurrent = true;
    current.reset(allGood ? callback : nullptr, user);
    return current;
  };
  Bytes &stringBytes = add(SectionKind::Strings, strings.strings.size(), true);
  for (const std::string &text : strings.strings) {
    stringBytes.u32(static_cast<uint32_t>(text.size()));
    stringBytes.raw(reinterpret_cast<const uint8_t *>(text.data()),
                    text.size());
    stringBytes.zero(static_cast<size_t>((4 - stringBytes.size % 4) % 4));
  }
  const auto &files = db.sourceFiles;
  Bytes &fb = add(SectionKind::SourceFiles, files.size());
  for (const auto &v : files)
    fb.record<SourceFileRecord>([&](uint8_t *p) {
      SourceFileRecord::setId(p, v.id);
      SourceFileRecord::setPath(p, strings.get(v.path));
      SourceFileRecord::setDigest(p, v.digest.data());
    });
  const auto &scopes = db.scopes;
  Bytes &sb = add(SectionKind::Scopes, scopes.size());
  for (const auto &v : scopes)
    sb.record<ScopeRecord>([&](uint8_t *p) {
      ScopeRecord::setId(p, v.id);
      ScopeRecord::setParent(p, v.parent);
      ScopeRecord::setName(p, strings.get(v.name));
      ScopeRecord::setKind(p, v.kind);
      ScopeRecord::setDefinition(p, strings.get(v.definition));
    });
  const auto &points = db.linePoints;
  Bytes &lp = add(SectionKind::LinePoints, points.size());
  for (const auto &v : points)
    lp.record<LinePointRecord>([&](uint8_t *p) {
      LinePointRecord::setId(p, v.id);
      LinePointRecord::setFile(p, v.file);
      LinePointRecord::setEndFile(p, v.endFile);
      LinePointRecord::setScope(p, v.scope);
      LinePointRecord::setMacroName(p, strings.get(v.macroName));
      LinePointRecord::setLine(p, v.line);
      LinePointRecord::setColumn(p, v.column);
      LinePointRecord::setEndLine(p, v.endLine);
      LinePointRecord::setEndColumn(p, v.endColumn);
      LinePointRecord::setSemanticPhase(p, v.semanticPhase);
      LinePointRecord::setFlags(p, v.flags);
    });
  const auto &objects = db.toggleObjects;
  Bytes &to = add(SectionKind::ToggleObjects, objects.size());
  for (const auto &v : objects)
    to.record<ToggleObjectRecord>([&](uint8_t *p) {
      ToggleObjectRecord::setId(p, v.id);
      ToggleObjectRecord::setScope(p, v.scope);
      ToggleObjectRecord::setFile(p, v.file);
      ToggleObjectRecord::setName(p, strings.get(v.name));
      ToggleObjectRecord::setTypeRoot(p, v.typeRoot);
      ToggleObjectRecord::setBitWidth(p, v.bitWidth);
      ToggleObjectRecord::setLine(p, v.line);
      ToggleObjectRecord::setColumn(p, v.column);
      ToggleObjectRecord::setEndLine(p, v.endLine);
      ToggleObjectRecord::setEndColumn(p, v.endColumn);
      ToggleObjectRecord::setFlags(p, v.flags);
    });
  // Dimension indices are physical parent/child references. Preparation
  // emits a canonical object-ID/preorder sequence, so preserve it verbatim.
  Bytes &td =
      add(SectionKind::ToggleTypeDimensions, db.toggleDimensions.size());
  for (const auto &v : db.toggleDimensions)
    td.record<ToggleDimensionRecord>([&](uint8_t *p) {
      ToggleDimensionRecord::setObject(p, v.object);
      ToggleDimensionRecord::setParent(p, v.parent);
      ToggleDimensionRecord::setKind(p, static_cast<uint32_t>(v.kind));
      ToggleDimensionRecord::setFirstChild(p, v.firstChild);
      ToggleDimensionRecord::setChildCount(p, v.childCount);
      ToggleDimensionRecord::setLeft(p, v.left);
      ToggleDimensionRecord::setRight(p, v.right);
      ToggleDimensionRecord::setBitOffset(p, v.bitOffset);
      ToggleDimensionRecord::setBitWidth(p, v.bitWidth);
      ToggleDimensionRecord::setName(p, strings.get(v.name));
      ToggleDimensionRecord::setFlags(p, v.flags);
    });
  const auto &types = db.functionalTypes;
  IndexMap<uint64_t, uint32_t> typeOrdinals;
  for (size_t i = 0; i != types.size(); ++i)
    typeOrdinals.emplace(types[i].id, static_cast<uint32_t>(i + 1));
  Bytes &ft = add(SectionKind::FunctionalTypes, types.size());
  for (const auto &v : types)
    ft.record<FunctionalTypeRecord>([&](uint8_t *p) {
      FunctionalTypeRecord::setId(p, v.id);
      FunctionalTypeRecord::setScope(p, v.scope);
      FunctionalTypeRecord::setName(p, strings.get(v.name));
      FunctionalTypeRecord::setBase(p, v.base ? typeOrdinals.at(v.base) : 0);
      FunctionalTypeRecord::setLanguageVersion(p, v.languageVersion);
      FunctionalTypeRecord::setHierarchy(p, strings.get(v.hierarchy));
    });
  const auto &items = db.functionalItems;
  Bytes &fi = add(SectionKind::FunctionalItems, items.size());
  for (const auto &v : items)
    fi.record<FunctionalItemRecord>([&](uint8_t *p) {
      FunctionalItemRecord::setId(p, v.id);
      FunctionalItemRecord::setType(p, v.type);
      FunctionalItemRecord::setName(p, strings.get(v.name));
      FunctionalItemRecord::setKind(p, static_cast<uint32_t>(v.kind));
      FunctionalItemRecord::setFlags(p, v.flags);
      FunctionalItemRecord::setGoal(p, v.goal);
      FunctionalItemRecord::setWeight(p, v.weight);
      FunctionalItemRecord::setOrdinal(p, v.ordinal);
      FunctionalItemRecord::setHierarchy(p, strings.get(v.hierarchy));
    });
  const auto &bins = db.functionalBins;
  Bytes &bn = add(SectionKind::FunctionalBins, bins.size());
  for (const auto &v : bins)
    bn.record<FunctionalBinRecord>([&](uint8_t *p) {
      FunctionalBinRecord::setId(p, v.id);
      FunctionalBinRecord::setItem(p, v.item);
      FunctionalBinRecord::setName(p, strings.get(v.name));
      FunctionalBinRecord::setKind(p, static_cast<uint32_t>(v.kind));
      FunctionalBinRecord::setFlags(p, v.flags);
      FunctionalBinRecord::setOrdinal(p, v.ordinal);
      FunctionalBinRecord::setAtLeast(p, v.atLeast);
      FunctionalBinRecord::setHierarchy(p, strings.get(v.hierarchy));
    });
  Bytes &tp =
      add(SectionKind::TransitionPrograms, db.transitionPrograms.size());
  for (const auto &v : db.transitionPrograms) {
    tp.record<TransitionProgramRecord>([&](uint8_t *p) {
      TransitionProgramRecord::setBin(p, v.bin);
      TransitionProgramRecord::setItem(p, v.item);
      TransitionProgramRecord::setFirstAlternative(p, v.firstAlternative);
      TransitionProgramRecord::setAlternativeCount(p, v.alternativeCount);
      TransitionProgramRecord::setFlags(p, v.flags);
    });
  }
  Bytes &cp = add(SectionKind::CrossPlans, db.crossPlans.size());
  for (const auto &v : db.crossPlans) {
    cp.record<CrossPlanRecord>([&](uint8_t *p) {
      CrossPlanRecord::setItem(p, v.item);
      CrossPlanRecord::setFirstTarget(p, v.firstTarget);
      CrossPlanRecord::setTargetCount(p, v.targetCount);
      CrossPlanRecord::setFirstBin(p, v.firstBin);
      CrossPlanRecord::setBinCount(p, v.binCount);
      CrossPlanRecord::setRetainAutoPolicy(
          p, static_cast<uint32_t>(v.retainAutoPolicy));
      CrossPlanRecord::setFlags(p, v.flags);
      CrossPlanRecord::setIffExpression(p, v.iffExpression);
      CrossPlanRecord::setTupleElementType(p, v.tupleElementType);
      CrossPlanRecord::setTupleProvenanceSpan(p, v.tupleProvenanceSpan);
      CrossPlanRecord::setTupleFlags(p, v.tupleFlags);
    });
  }
  const auto &exclusions = db.exclusions;
  Bytes &ex = add(SectionKind::Exclusions, exclusions.size());
  for (const auto &v : exclusions)
    ex.record<ExclusionRecord>([&](uint8_t *p) {
      ExclusionRecord::setEntity(p, v.entity);
      ExclusionRecord::setMetric(p, static_cast<uint32_t>(v.metric));
      ExclusionRecord::setReason(p, strings.get(v.reason));
      ExclusionRecord::setFlags(p, v.flags);
    });
  const auto &runs = db.runs;
  Bytes &rn = add(SectionKind::Runs, runs.size());
  for (const auto &v : runs)
    rn.record<RunRecord>([&](uint8_t *p) {
      RunRecord::setUUID(p, v.uuid.data());
      RunRecord::setName(p, strings.get(v.name));
      RunRecord::setStatus(p, v.status);
      RunRecord::setSimulationTime(p, v.simulationTime);
      RunRecord::setTimestamp(p, v.timestamp);
      RunRecord::setSeed(p, v.seed);
      RunRecord::setTagCount(p, static_cast<uint32_t>(v.tags.size()));
      RunRecord::setFlags(p, v.flags);
    });
  const auto &instances = db.resolvedInstances;
  Bytes &ri = add(SectionKind::ResolvedCovergroupInstances, instances.size());
  for (const auto &v : instances)
    ri.record<ResolvedInstanceRecord>([&](uint8_t *p) {
      ResolvedInstanceRecord::setRun(p, v.run.data());
      ResolvedInstanceRecord::setType(p, v.type);
      ResolvedInstanceRecord::setId(p, v.id);
      ResolvedInstanceRecord::setName(p, strings.get(v.name));
      ResolvedInstanceRecord::setFlags(p, v.flags);
      ResolvedInstanceRecord::setConfiguration(p, v.configuration.data());
    });
  const auto &counters = db.counters;
  Bytes &cn = add(SectionKind::Counters, counters.size());
  for (const auto &v : counters)
    cn.record<CounterRecord>([&](uint8_t *p) {
      CounterRecord::setRun(p, v.run.data());
      CounterRecord::setEntity(p, v.entity);
      CounterRecord::setInstance(p, v.instance);
      CounterRecord::setValue(p, v.value);
      CounterRecord::setMetric(p, static_cast<uint32_t>(v.metric));
      CounterRecord::setSubindex(p, v.subindex);
      CounterRecord::setFlags(p, v.flags);
    });
  Bytes &sx = add(SectionKind::SparseCrossTuples, db.sparseCrossTuples.size());
  for (const auto &v : db.sparseCrossTuples) {
    sx.record<SparseCrossTupleRecord>([&](uint8_t *p) {
      SparseCrossTupleRecord::setRun(p, v.run.data());
      SparseCrossTupleRecord::setInstance(p, v.instance);
      SparseCrossTupleRecord::setCross(p, v.cross);
      SparseCrossTupleRecord::setFirstComponent(p, v.firstComponent);
      SparseCrossTupleRecord::setComponentCount(p, v.componentCount);
      SparseCrossTupleRecord::setHits(p, v.hits);
      SparseCrossTupleRecord::setFlags(p, v.flags);
    });
  }
  const auto &illegal = db.illegalBinDiagnostics;
  Bytes &ib = add(SectionKind::IllegalBinDiagnostics, illegal.size());
  for (const auto &v : illegal) {
    ib.record<IllegalBinDiagnosticRecord>([&](uint8_t *p) {
      IllegalBinDiagnosticRecord::setRun(p, v.run.data());
      IllegalBinDiagnosticRecord::setBin(p, v.bin);
      IllegalBinDiagnosticRecord::setInstance(p, v.instance);
      IllegalBinDiagnosticRecord::setSimulationTime(p, v.simulationTime);
      IllegalBinDiagnosticRecord::setCount(p, v.count);
      IllegalBinDiagnosticRecord::setMessage(p, strings.get(v.message));
      IllegalBinDiagnosticRecord::setFlags(p, v.flags);
    });
  }
  uint64_t tagCount = 0;
  for (const auto &r : runs)
    tagCount += r.tags.size();
  Bytes &md = add(SectionKind::UserMetadata, tagCount + 1);
  UUID zero{};
  md.record<UserMetadataRecord>([&](uint8_t *p) {
    UserMetadataRecord::setRun(p, zero.data());
    UserMetadataRecord::setKey(p, strings.get(""));
    UserMetadataRecord::setValue(p, strings.get(db.producer));
  });
  for (const auto &r : runs) {
    for (const auto &t : r.tags) {
      md.record<UserMetadataRecord>([&](uint8_t *p) {
        UserMetadataRecord::setRun(p, r.uuid.data());
        UserMetadataRecord::setKey(p, strings.get(t.first));
        UserMetadataRecord::setValue(p, strings.get(t.second));
      });
    }
  }
  const auto &functionalSources = db.functionalSourceRanges;
  Bytes &fs =
      add(SectionKind::FunctionalSourceRanges, functionalSources.size());
  for (const auto &v : functionalSources)
    fs.record<FunctionalSourceRangeRecord>([&](uint8_t *p) {
      FunctionalSourceRangeRecord::setBin(p, v.bin);
      FunctionalSourceRangeRecord::setRole(p, static_cast<uint32_t>(v.role));
      FunctionalSourceRangeRecord::setOrdinal(p, v.ordinal);
      FunctionalSourceRangeRecord::setFile(p, v.file);
      FunctionalSourceRangeRecord::setEndFile(p, v.endFile);
      FunctionalSourceRangeRecord::setMacroName(p, strings.get(v.macroName));
      FunctionalSourceRangeRecord::setLine(p, v.line);
      FunctionalSourceRangeRecord::setColumn(p, v.column);
      FunctionalSourceRangeRecord::setEndLine(p, v.endLine);
      FunctionalSourceRangeRecord::setEndColumn(p, v.endColumn);
      FunctionalSourceRangeRecord::setFlags(p, v.flags);
    });
  Bytes &alternatives = add(SectionKind::TransitionAlternatives,
                            db.transitionAlternatives.size());
  for (const auto &v : db.transitionAlternatives) {
    alternatives.record<TransitionAlternativeRecord>([&](uint8_t *p) {
      TransitionAlternativeRecord::setBin(p, v.bin);
      TransitionAlternativeRecord::setTerminalValueSet(p, v.terminalValueSet);
      TransitionAlternativeRecord::setFirstStep(p, v.firstStep);
      TransitionAlternativeRecord::setStepCount(p, v.stepCount);
      TransitionAlternativeRecord::setOrdinal(p, v.ordinal);
      TransitionAlternativeRecord::setFlags(p, v.flags);
    });
  }
  Bytes &steps = add(SectionKind::TransitionSteps, db.transitionSteps.size());
  for (const auto &v : db.transitionSteps) {
    steps.record<TransitionStepRecord>([&](uint8_t *p) {
      TransitionStepRecord::setBin(p, v.bin);
      TransitionStepRecord::setValueSet(p, v.valueSet);
      TransitionStepRecord::setLowerExpression(p, v.lowerExpression);
      TransitionStepRecord::setUpperExpression(p, v.upperExpression);
      TransitionStepRecord::setLowerBound(p, v.lowerBound);
      TransitionStepRecord::setUpperBound(p, v.upperBound);
      TransitionStepRecord::setAlternativeOrdinal(p, v.alternativeOrdinal);
      TransitionStepRecord::setOrdinal(p, v.ordinal);
      TransitionStepRecord::setRepetition(p,
                                          static_cast<uint32_t>(v.repetition));
      TransitionStepRecord::setFlags(p, v.flags);
    });
  }
  Bytes &targets = add(SectionKind::CrossTargets, db.crossTargets.size());
  for (const auto &v : db.crossTargets) {
    targets.record<CrossTargetRecord>([&](uint8_t *p) {
      CrossTargetRecord::setCross(p, v.cross);
      CrossTargetRecord::setTarget(p, v.target);
      CrossTargetRecord::setOrdinal(p, v.ordinal);
      CrossTargetRecord::setTupleBitOffset(p, v.tupleBitOffset);
      CrossTargetRecord::setTupleBitWidth(p, v.tupleBitWidth);
      CrossTargetRecord::setTupleResultKind(
          p, static_cast<uint32_t>(v.tupleResultKind));
      CrossTargetRecord::setTupleSignedness(
          p, static_cast<uint32_t>(v.tupleSignedness));
      CrossTargetRecord::setTupleFlags(p, v.tupleFlags);
    });
  }
  Bytes &crossBins = add(SectionKind::CrossBins, db.crossBins.size());
  for (const auto &v : db.crossBins) {
    crossBins.record<CrossBinRecord>([&](uint8_t *p) {
      CrossBinRecord::setBin(p, v.bin);
      CrossBinRecord::setCross(p, v.cross);
      CrossBinRecord::setRootSelector(p, v.rootSelector);
      CrossBinRecord::setFlags(p, v.flags);
    });
  }
  Bytes &nodes =
      add(SectionKind::CrossSelectorNodes, db.crossSelectorNodes.size());
  for (const auto &v : db.crossSelectorNodes) {
    nodes.record<CrossSelectorNodeRecord>([&](uint8_t *p) {
      CrossSelectorNodeRecord::setId(p, v.id);
      CrossSelectorNodeRecord::setCross(p, v.cross);
      CrossSelectorNodeRecord::setTarget(p, v.target);
      CrossSelectorNodeRecord::setBin(p, v.bin);
      CrossSelectorNodeRecord::setValueSet(p, v.valueSet);
      CrossSelectorNodeRecord::setWithExpression(p, v.withExpression);
      CrossSelectorNodeRecord::setConstructionExpression(
          p, v.constructionExpression);
      CrossSelectorNodeRecord::setTupleSet(p, v.tupleSet);
      CrossSelectorNodeRecord::setMatchesExpression(p, v.matchesExpression);
      CrossSelectorNodeRecord::setFirstOperand(p, v.firstOperand);
      CrossSelectorNodeRecord::setOperandCount(p, v.operandCount);
      CrossSelectorNodeRecord::setKind(p, static_cast<uint32_t>(v.kind));
      CrossSelectorNodeRecord::setOrdinal(p, v.ordinal);
      CrossSelectorNodeRecord::setFlags(p, v.flags);
      CrossSelectorNodeRecord::setMatchesPolicy(
          p, static_cast<uint32_t>(v.matchesPolicy));
      CrossSelectorNodeRecord::setMatchesCount(p, v.matchesCount);
      CrossSelectorNodeRecord::setPredicateRoot(p, v.predicateRoot);
    });
  }
  Bytes &operands =
      add(SectionKind::CrossSelectorOperands, db.crossSelectorOperands.size());
  for (const auto &v : db.crossSelectorOperands) {
    operands.record<CrossSelectorOperandRecord>([&](uint8_t *p) {
      CrossSelectorOperandRecord::setNode(p, v.node);
      CrossSelectorOperandRecord::setOperand(p, v.operand);
      CrossSelectorOperandRecord::setOrdinal(p, v.ordinal);
    });
  }
  Bytes &tupleComponents = add(SectionKind::SparseCrossTupleComponents,
                               db.sparseCrossTupleComponents.size());
  for (uint64_t bin : db.sparseCrossTupleComponents)
    tupleComponents.record<SparseCrossTupleComponentRecord>(
        [&](uint8_t *p) { SparseCrossTupleComponentRecord::setBin(p, bin); });
  Bytes &valueSets =
      add(SectionKind::FunctionalValueSets, db.functionalValueSets.size());
  for (const auto &v : db.functionalValueSets) {
    valueSets.record<FunctionalValueSetRecord>([&](uint8_t *p) {
      FunctionalValueSetRecord::setId(p, v.id);
      FunctionalValueSetRecord::setItem(p, v.item);
      FunctionalValueSetRecord::setFirstAtom(p, v.firstAtom);
      FunctionalValueSetRecord::setAtomCount(p, v.atomCount);
      FunctionalValueSetRecord::setBitWidth(p, v.bitWidth);
      FunctionalValueSetRecord::setKind(p, static_cast<uint32_t>(v.kind));
      FunctionalValueSetRecord::setFlags(p, v.flags);
      FunctionalValueSetRecord::setSignedness(
          p, static_cast<uint32_t>(v.signedness));
      FunctionalValueSetRecord::setSetExpression(p, v.setExpression);
    });
  }
  Bytes &atoms =
      add(SectionKind::FunctionalValueAtoms, db.functionalValueAtoms.size());
  for (const auto &v : db.functionalValueAtoms) {
    atoms.record<FunctionalValueAtomRecord>([&](uint8_t *p) {
      FunctionalValueAtomRecord::setValueSet(p, v.valueSet);
      FunctionalValueAtomRecord::setRealLowBits(p, v.realLowBits);
      FunctionalValueAtomRecord::setRealHighBits(p, v.realHighBits);
      FunctionalValueAtomRecord::setFirstLimb(p, v.firstLimb);
      FunctionalValueAtomRecord::setLimbCount(p, v.limbCount);
      FunctionalValueAtomRecord::setOrdinal(p, v.ordinal);
      FunctionalValueAtomRecord::setKind(p, static_cast<uint32_t>(v.kind));
      FunctionalValueAtomRecord::setFlags(p, v.flags);
      FunctionalValueAtomRecord::setLowerExpression(p, v.lowerExpression);
      FunctionalValueAtomRecord::setUpperExpression(p, v.upperExpression);
    });
  }
  Bytes &limbs =
      add(SectionKind::FunctionalValueLimbs, db.functionalValueLimbs.size());
  for (const auto &v : db.functionalValueLimbs) {
    limbs.record<FunctionalValueLimbRecord>([&](uint8_t *p) {
      FunctionalValueLimbRecord::setValueSet(p, v.valueSet);
      FunctionalValueLimbRecord::setAtomOrdinal(p, v.atomOrdinal);
      FunctionalValueLimbRecord::setOrdinal(p, v.ordinal);
      FunctionalValueLimbRecord::setLowAval(p, v.lowAval);
      FunctionalValueLimbRecord::setLowBval(p, v.lowBval);
      FunctionalValueLimbRecord::setHighAval(p, v.highAval);
      FunctionalValueLimbRecord::setHighBval(p, v.highBval);
      FunctionalValueLimbRecord::setWildcardMask(p, v.wildcardMask);
    });
  }
  Bytes &expressions =
      add(SectionKind::FunctionalExpressions, db.functionalExpressions.size());
  for (const auto &v : db.functionalExpressions) {
    expressions.record<FunctionalExpressionRecord>([&](uint8_t *p) {
      FunctionalExpressionRecord::setId(p, v.id);
      FunctionalExpressionRecord::setOwner(p, v.owner);
      FunctionalExpressionRecord::setOwnerKind(
          p, static_cast<uint32_t>(v.ownerKind));
      FunctionalExpressionRecord::setRole(p, static_cast<uint32_t>(v.role));
      FunctionalExpressionRecord::setResultKind(
          p, static_cast<uint32_t>(v.resultKind));
      FunctionalExpressionRecord::setFlags(p, v.flags);
      FunctionalExpressionRecord::setSemanticDigest(p, v.semanticDigest.data());
      FunctionalExpressionRecord::setBitWidth(p, v.bitWidth);
      FunctionalExpressionRecord::setSignedness(
          p, static_cast<uint32_t>(v.signedness));
      FunctionalExpressionRecord::setOwnerOrdinal(p, v.ownerOrdinal);
      FunctionalExpressionRecord::setOwnerSubordinal(p, v.ownerSubordinal);
      FunctionalExpressionRecord::setEvaluationPhase(
          p, static_cast<uint32_t>(v.evaluationPhase));
      FunctionalExpressionRecord::setResultOrdinal(p, v.resultOrdinal);
    });
  }
  Bytes &configurations = add(SectionKind::FunctionalConfigurations,
                              db.functionalConfigurations.size());
  for (const auto &v : db.functionalConfigurations) {
    configurations.record<FunctionalConfigurationRecord>([&](uint8_t *p) {
      FunctionalConfigurationRecord::setType(p, v.type);
      FunctionalConfigurationRecord::setConfiguration(p,
                                                      v.configuration.data());
      FunctionalConfigurationRecord::setFlags(p, v.flags);
    });
  }
  Bytes &resolvedItems = add(SectionKind::ResolvedFunctionalItems,
                             db.resolvedFunctionalItems.size());
  for (const auto &v : db.resolvedFunctionalItems) {
    resolvedItems.record<ResolvedFunctionalItemRecord>([&](uint8_t *p) {
      ResolvedFunctionalItemRecord::setType(p, v.type);
      ResolvedFunctionalItemRecord::setConfiguration(p, v.configuration.data());
      ResolvedFunctionalItemRecord::setId(p, v.id);
      ResolvedFunctionalItemRecord::setTemplateItem(p, v.templateItem);
      ResolvedFunctionalItemRecord::setName(p, strings.get(v.name));
      ResolvedFunctionalItemRecord::setKind(p, static_cast<uint32_t>(v.kind));
      ResolvedFunctionalItemRecord::setFlags(p, v.flags);
      ResolvedFunctionalItemRecord::setGoal(p, v.goal);
      ResolvedFunctionalItemRecord::setWeight(p, v.weight);
      ResolvedFunctionalItemRecord::setOrdinal(p, v.ordinal);
      ResolvedFunctionalItemRecord::setHierarchy(p, strings.get(v.hierarchy));
    });
  }
  Bytes &resolvedBins = add(SectionKind::ResolvedFunctionalBins,
                            db.resolvedFunctionalBins.size());
  for (const auto &v : db.resolvedFunctionalBins) {
    resolvedBins.record<ResolvedFunctionalBinRecord>([&](uint8_t *p) {
      ResolvedFunctionalBinRecord::setType(p, v.type);
      ResolvedFunctionalBinRecord::setConfiguration(p, v.configuration.data());
      ResolvedFunctionalBinRecord::setId(p, v.id);
      ResolvedFunctionalBinRecord::setTemplateBin(p, v.templateBin);
      ResolvedFunctionalBinRecord::setItem(p, v.item);
      ResolvedFunctionalBinRecord::setName(p, strings.get(v.name));
      ResolvedFunctionalBinRecord::setKind(p, static_cast<uint32_t>(v.kind));
      ResolvedFunctionalBinRecord::setFlags(p, v.flags);
      ResolvedFunctionalBinRecord::setOrdinal(p, v.ordinal);
      ResolvedFunctionalBinRecord::setExpansionOrdinal(p, v.expansionOrdinal);
      ResolvedFunctionalBinRecord::setAtLeast(p, v.atLeast);
      ResolvedFunctionalBinRecord::setHierarchy(p, strings.get(v.hierarchy));
    });
  }
  Bytes &resolvedSteps = add(SectionKind::ResolvedTransitionSteps,
                             db.resolvedTransitionSteps.size());
  for (const auto &v : db.resolvedTransitionSteps) {
    resolvedSteps.record<ResolvedTransitionStepRecord>([&](uint8_t *p) {
      ResolvedTransitionStepRecord::setType(p, v.type);
      ResolvedTransitionStepRecord::setConfiguration(p, v.configuration.data());
      ResolvedTransitionStepRecord::setBin(p, v.bin);
      ResolvedTransitionStepRecord::setAlternative(p, v.alternative);
      ResolvedTransitionStepRecord::setValueSet(p, v.valueSet);
      ResolvedTransitionStepRecord::setLowerBound(p, v.lowerBound);
      ResolvedTransitionStepRecord::setUpperBound(p, v.upperBound);
      ResolvedTransitionStepRecord::setOrdinal(p, v.ordinal);
      ResolvedTransitionStepRecord::setFlags(p, v.flags);
    });
  }
  Bytes &resolvedCrosses =
      add(SectionKind::ResolvedCrossPlans, db.resolvedCrossPlans.size());
  for (const auto &v : db.resolvedCrossPlans) {
    resolvedCrosses.record<ResolvedCrossPlanRecord>([&](uint8_t *p) {
      ResolvedCrossPlanRecord::setType(p, v.type);
      ResolvedCrossPlanRecord::setConfiguration(p, v.configuration.data());
      ResolvedCrossPlanRecord::setCross(p, v.cross);
      ResolvedCrossPlanRecord::setRetainAutoPolicy(
          p, static_cast<uint32_t>(v.retainAutoPolicy));
      ResolvedCrossPlanRecord::setFlags(p, v.flags);
      ResolvedCrossPlanRecord::setFirstAutomaticBinCountLimb(
          p, v.firstAutomaticBinCountLimb);
      ResolvedCrossPlanRecord::setAutomaticBinCountLimbCount(
          p, v.automaticBinCountLimbCount);
      ResolvedCrossPlanRecord::setRootNode(p, v.rootNode);
    });
  }
  Bytes &bindings = add(SectionKind::ResolvedCrossSelectorBindings,
                        db.resolvedCrossSelectorBindings.size());
  for (const auto &v : db.resolvedCrossSelectorBindings) {
    bindings.record<ResolvedCrossSelectorBindingRecord>([&](uint8_t *p) {
      ResolvedCrossSelectorBindingRecord::setType(p, v.type);
      ResolvedCrossSelectorBindingRecord::setConfiguration(
          p, v.configuration.data());
      ResolvedCrossSelectorBindingRecord::setCross(p, v.cross);
      ResolvedCrossSelectorBindingRecord::setNode(p, v.node);
      ResolvedCrossSelectorBindingRecord::setValueSet(p, v.valueSet);
      ResolvedCrossSelectorBindingRecord::setWithExpression(p,
                                                            v.withExpression);
      ResolvedCrossSelectorBindingRecord::setTupleSet(p, v.tupleSet);
      ResolvedCrossSelectorBindingRecord::setMatchesPolicy(
          p, static_cast<uint32_t>(v.matchesPolicy));
      ResolvedCrossSelectorBindingRecord::setFlags(p, v.flags);
      ResolvedCrossSelectorBindingRecord::setMatchesCount(p, v.matchesCount);
    });
  }
  Bytes &resolvedValueSets = add(SectionKind::ResolvedFunctionalValueSets,
                                 db.resolvedFunctionalValueSets.size());
  for (const auto &v : db.resolvedFunctionalValueSets) {
    resolvedValueSets.record<ResolvedFunctionalValueSetRecord>([&](uint8_t *p) {
      ResolvedFunctionalValueSetRecord::setType(p, v.type);
      ResolvedFunctionalValueSetRecord::setConfiguration(
          p, v.configuration.data());
      ResolvedFunctionalValueSetRecord::setId(p, v.id);
      ResolvedFunctionalValueSetRecord::setTemplateValueSet(p,
                                                            v.templateValueSet);
      ResolvedFunctionalValueSetRecord::setItem(p, v.item);
      ResolvedFunctionalValueSetRecord::setFirstAtom(p, v.firstAtom);
      ResolvedFunctionalValueSetRecord::setAtomCount(p, v.atomCount);
      ResolvedFunctionalValueSetRecord::setBitWidth(p, v.bitWidth);
      ResolvedFunctionalValueSetRecord::setKind(p,
                                                static_cast<uint32_t>(v.kind));
      ResolvedFunctionalValueSetRecord::setFlags(p, v.flags);
      ResolvedFunctionalValueSetRecord::setSignedness(
          p, static_cast<uint32_t>(v.signedness));
      ResolvedFunctionalValueSetRecord::setOwnerBin(p, v.ownerBin);
      ResolvedFunctionalValueSetRecord::setOwnerSelector(p, v.ownerSelector);
      ResolvedFunctionalValueSetRecord::setOwnerOrdinal(p, v.ownerOrdinal);
      ResolvedFunctionalValueSetRecord::setOwnerSubordinal(p,
                                                           v.ownerSubordinal);
      ResolvedFunctionalValueSetRecord::setRole(p,
                                                static_cast<uint32_t>(v.role));
    });
  }
  Bytes &resolvedAtoms = add(SectionKind::ResolvedFunctionalValueAtoms,
                             db.resolvedFunctionalValueAtoms.size());
  for (const auto &v : db.resolvedFunctionalValueAtoms) {
    resolvedAtoms.record<ResolvedFunctionalValueAtomRecord>([&](uint8_t *p) {
      ResolvedFunctionalValueAtomRecord::setValueSet(p, v.valueSet);
      ResolvedFunctionalValueAtomRecord::setRealLowBits(p, v.realLowBits);
      ResolvedFunctionalValueAtomRecord::setRealHighBits(p, v.realHighBits);
      ResolvedFunctionalValueAtomRecord::setFirstLimb(p, v.firstLimb);
      ResolvedFunctionalValueAtomRecord::setLimbCount(p, v.limbCount);
      ResolvedFunctionalValueAtomRecord::setOrdinal(p, v.ordinal);
      ResolvedFunctionalValueAtomRecord::setKind(p,
                                                 static_cast<uint32_t>(v.kind));
      ResolvedFunctionalValueAtomRecord::setFlags(p, v.flags);
    });
  }
  Bytes &resolvedLimbs = add(SectionKind::ResolvedFunctionalValueLimbs,
                             db.resolvedFunctionalValueLimbs.size());
  for (const auto &v : db.resolvedFunctionalValueLimbs) {
    resolvedLimbs.record<ResolvedFunctionalValueLimbRecord>([&](uint8_t *p) {
      ResolvedFunctionalValueLimbRecord::setValueSet(p, v.valueSet);
      ResolvedFunctionalValueLimbRecord::setAtomOrdinal(p, v.atomOrdinal);
      ResolvedFunctionalValueLimbRecord::setOrdinal(p, v.ordinal);
      ResolvedFunctionalValueLimbRecord::setLowAval(p, v.lowAval);
      ResolvedFunctionalValueLimbRecord::setLowBval(p, v.lowBval);
      ResolvedFunctionalValueLimbRecord::setHighAval(p, v.highAval);
      ResolvedFunctionalValueLimbRecord::setHighBval(p, v.highBval);
      ResolvedFunctionalValueLimbRecord::setWildcardMask(p, v.wildcardMask);
    });
  }
  Bytes &binPlans =
      add(SectionKind::FunctionalBinPlans, db.functionalBinPlans.size());
  for (const auto &v : db.functionalBinPlans) {
    binPlans.record<FunctionalBinPlanRecord>([&](uint8_t *p) {
      FunctionalBinPlanRecord::setBin(p, v.bin);
      FunctionalBinPlanRecord::setValueSet(p, v.valueSet);
      FunctionalBinPlanRecord::setIffExpression(p, v.iffExpression);
      FunctionalBinPlanRecord::setCardinalityExpression(
          p, v.cardinalityExpression);
      FunctionalBinPlanRecord::setArrayCardinality(p, v.arrayCardinality);
      FunctionalBinPlanRecord::setArrayMode(p,
                                            static_cast<uint32_t>(v.arrayMode));
      FunctionalBinPlanRecord::setDistribution(
          p, static_cast<uint32_t>(v.distribution));
      FunctionalBinPlanRecord::setFlags(p, v.flags);
    });
  }
  Bytes &tupleSets =
      add(SectionKind::FunctionalTupleSets, db.functionalTupleSets.size());
  for (const auto &v : db.functionalTupleSets) {
    tupleSets.record<FunctionalTupleSetRecord>([&](uint8_t *p) {
      FunctionalTupleSetRecord::setId(p, v.id);
      FunctionalTupleSetRecord::setCross(p, v.cross);
      FunctionalTupleSetRecord::setSelector(p, v.selector);
      FunctionalTupleSetRecord::setFirstTuple(p, v.firstTuple);
      FunctionalTupleSetRecord::setTupleCount(p, v.tupleCount);
      FunctionalTupleSetRecord::setElementMode(
          p, static_cast<uint32_t>(v.elementMode));
      FunctionalTupleSetRecord::setFlags(p, v.flags);
    });
  }
  Bytes &tuples = add(SectionKind::FunctionalTupleSetTuples,
                      db.functionalTupleSetTuples.size());
  for (const auto &v : db.functionalTupleSetTuples) {
    tuples.record<FunctionalTupleRecord>([&](uint8_t *p) {
      FunctionalTupleRecord::setTupleSet(p, v.tupleSet);
      FunctionalTupleRecord::setId(p, v.id);
      FunctionalTupleRecord::setFirstComponent(p, v.firstComponent);
      FunctionalTupleRecord::setComponentCount(p, v.componentCount);
      FunctionalTupleRecord::setOrdinal(p, v.ordinal);
      FunctionalTupleRecord::setFlags(p, v.flags);
    });
  }
  Bytes &components = add(SectionKind::FunctionalTupleSetComponents,
                          db.functionalTupleSetComponents.size());
  for (const auto &v : db.functionalTupleSetComponents) {
    components.record<FunctionalTupleComponentRecord>([&](uint8_t *p) {
      FunctionalTupleComponentRecord::setTuple(p, v.tuple);
      FunctionalTupleComponentRecord::setTarget(p, v.target);
      FunctionalTupleComponentRecord::setBin(p, v.bin);
      FunctionalTupleComponentRecord::setValueSet(p, v.valueSet);
      FunctionalTupleComponentRecord::setOrdinal(p, v.ordinal);
      FunctionalTupleComponentRecord::setFlags(p, v.flags);
    });
  }
  Bytes &optionPlans =
      add(SectionKind::FunctionalOptionPlans, db.functionalOptionPlans.size());
  for (const auto &v : db.functionalOptionPlans) {
    optionPlans.record<FunctionalOptionPlanRecord>([&](uint8_t *p) {
      FunctionalOptionPlanRecord::setOwner(p, v.owner);
      FunctionalOptionPlanRecord::setExpression(p, v.expression);
      FunctionalOptionPlanRecord::setOwnerKind(
          p, static_cast<uint32_t>(v.ownerKind));
      FunctionalOptionPlanRecord::setScope(p, static_cast<uint32_t>(v.scope));
      FunctionalOptionPlanRecord::setOption(p, static_cast<uint32_t>(v.option));
      FunctionalOptionPlanRecord::setOrdinal(p, v.ordinal);
      FunctionalOptionPlanRecord::setFlags(p, v.flags);
    });
  }
  Bytes &configurationOptions = add(SectionKind::FunctionalConfigurationOptions,
                                    db.functionalConfigurationOptions.size());
  for (const auto &v : db.functionalConfigurationOptions) {
    configurationOptions.record<FunctionalConfigurationOptionRecord>(
        [&](uint8_t *p) {
          FunctionalConfigurationOptionRecord::setType(p, v.type);
          FunctionalConfigurationOptionRecord::setConfiguration(
              p, v.configuration.data());
          FunctionalConfigurationOptionRecord::setOwner(p, v.owner);
          FunctionalConfigurationOptionRecord::setOwnerKind(
              p, static_cast<uint32_t>(v.ownerKind));
          FunctionalConfigurationOptionRecord::setScope(
              p, static_cast<uint32_t>(v.scope));
          FunctionalConfigurationOptionRecord::setOption(
              p, static_cast<uint32_t>(v.option));
          FunctionalConfigurationOptionRecord::setValueKind(
              p, static_cast<uint32_t>(v.valueKind));
          FunctionalConfigurationOptionRecord::setFlags(p, v.flags);
          FunctionalConfigurationOptionRecord::setValue(p, v.value);
          FunctionalConfigurationOptionRecord::setString(
              p, strings.get(v.stringValue));
        });
  }
  Bytes &resolvedBinPlans = add(SectionKind::ResolvedFunctionalBinPlans,
                                db.resolvedFunctionalBinPlans.size());
  for (const auto &v : db.resolvedFunctionalBinPlans) {
    resolvedBinPlans.record<ResolvedFunctionalBinPlanRecord>([&](uint8_t *p) {
      ResolvedFunctionalBinPlanRecord::setType(p, v.type);
      ResolvedFunctionalBinPlanRecord::setConfiguration(p,
                                                        v.configuration.data());
      ResolvedFunctionalBinPlanRecord::setBin(p, v.bin);
      ResolvedFunctionalBinPlanRecord::setValueSet(p, v.valueSet);
      ResolvedFunctionalBinPlanRecord::setIffExpression(p, v.iffExpression);
      ResolvedFunctionalBinPlanRecord::setCardinalityExpression(
          p, v.cardinalityExpression);
      ResolvedFunctionalBinPlanRecord::setArrayCardinality(p,
                                                           v.arrayCardinality);
      ResolvedFunctionalBinPlanRecord::setArrayMode(
          p, static_cast<uint32_t>(v.arrayMode));
      ResolvedFunctionalBinPlanRecord::setDistribution(
          p, static_cast<uint32_t>(v.distribution));
      ResolvedFunctionalBinPlanRecord::setFlags(p, v.flags);
    });
  }
  Bytes &resolvedTupleSets = add(SectionKind::ResolvedFunctionalTupleSets,
                                 db.resolvedFunctionalTupleSets.size());
  for (const auto &v : db.resolvedFunctionalTupleSets) {
    resolvedTupleSets.record<ResolvedFunctionalTupleSetRecord>([&](uint8_t *p) {
      ResolvedFunctionalTupleSetRecord::setType(p, v.type);
      ResolvedFunctionalTupleSetRecord::setConfiguration(
          p, v.configuration.data());
      ResolvedFunctionalTupleSetRecord::setId(p, v.id);
      ResolvedFunctionalTupleSetRecord::setTemplateTupleSet(p,
                                                            v.templateTupleSet);
      ResolvedFunctionalTupleSetRecord::setCross(p, v.cross);
      ResolvedFunctionalTupleSetRecord::setSelector(p, v.selector);
      ResolvedFunctionalTupleSetRecord::setFirstTuple(p, v.firstTuple);
      ResolvedFunctionalTupleSetRecord::setTupleCount(p, v.tupleCount);
      ResolvedFunctionalTupleSetRecord::setElementMode(
          p, static_cast<uint32_t>(v.elementMode));
      ResolvedFunctionalTupleSetRecord::setFlags(p, v.flags);
    });
  }
  Bytes &resolvedTuples = add(SectionKind::ResolvedFunctionalTupleSetTuples,
                              db.resolvedFunctionalTupleSetTuples.size());
  for (const auto &v : db.resolvedFunctionalTupleSetTuples) {
    resolvedTuples.record<ResolvedFunctionalTupleRecord>([&](uint8_t *p) {
      ResolvedFunctionalTupleRecord::setTupleSet(p, v.tupleSet);
      ResolvedFunctionalTupleRecord::setId(p, v.id);
      ResolvedFunctionalTupleRecord::setFirstComponent(p, v.firstComponent);
      ResolvedFunctionalTupleRecord::setComponentCount(p, v.componentCount);
      ResolvedFunctionalTupleRecord::setOrdinal(p, v.ordinal);
      ResolvedFunctionalTupleRecord::setFlags(p, v.flags);
    });
  }
  Bytes &resolvedComponents =
      add(SectionKind::ResolvedFunctionalTupleSetComponents,
          db.resolvedFunctionalTupleSetComponents.size());
  for (const auto &v : db.resolvedFunctionalTupleSetComponents) {
    resolvedComponents.record<ResolvedFunctionalTupleComponentRecord>(
        [&](uint8_t *p) {
          ResolvedFunctionalTupleComponentRecord::setTuple(p, v.tuple);
          ResolvedFunctionalTupleComponentRecord::setTarget(p, v.target);
          ResolvedFunctionalTupleComponentRecord::setBin(p, v.bin);
          ResolvedFunctionalTupleComponentRecord::setValueSet(p, v.valueSet);
          ResolvedFunctionalTupleComponentRecord::setOrdinal(p, v.ordinal);
          ResolvedFunctionalTupleComponentRecord::setFlags(p, v.flags);
        });
  }
  Bytes &resolvedAlternatives = add(SectionKind::ResolvedTransitionAlternatives,
                                    db.resolvedTransitionAlternatives.size());
  for (const auto &v : db.resolvedTransitionAlternatives) {
    resolvedAlternatives.record<ResolvedTransitionAlternativeRecord>(
        [&](uint8_t *p) {
          ResolvedTransitionAlternativeRecord::setType(p, v.type);
          ResolvedTransitionAlternativeRecord::setConfiguration(
              p, v.configuration.data());
          ResolvedTransitionAlternativeRecord::setId(p, v.id);
          ResolvedTransitionAlternativeRecord::setBin(p, v.bin);
          ResolvedTransitionAlternativeRecord::setTemplateAlternativeOrdinal(
              p, v.templateAlternativeOrdinal);
          ResolvedTransitionAlternativeRecord::setExpansionOrdinal(
              p, v.expansionOrdinal);
          ResolvedTransitionAlternativeRecord::setFirstStep(p, v.firstStep);
          ResolvedTransitionAlternativeRecord::setStepCount(p, v.stepCount);
          ResolvedTransitionAlternativeRecord::setOrdinal(p, v.ordinal);
          ResolvedTransitionAlternativeRecord::setFlags(p, v.flags);
        });
  }
  Bytes &resolvedBinGroups = add(SectionKind::ResolvedFunctionalBinGroups,
                                 db.resolvedFunctionalBinGroups.size());
  for (const auto &v : db.resolvedFunctionalBinGroups) {
    resolvedBinGroups.record<ResolvedFunctionalBinGroupRecord>([&](uint8_t *p) {
      ResolvedFunctionalBinGroupRecord::setType(p, v.type);
      ResolvedFunctionalBinGroupRecord::setConfiguration(
          p, v.configuration.data());
      ResolvedFunctionalBinGroupRecord::setItem(p, v.item);
      ResolvedFunctionalBinGroupRecord::setTemplateBin(p, v.templateBin);
      ResolvedFunctionalBinGroupRecord::setFirstBin(p, v.firstBin);
      ResolvedFunctionalBinGroupRecord::setBinCount(p, v.binCount);
      ResolvedFunctionalBinGroupRecord::setArrayCardinality(p,
                                                            v.arrayCardinality);
      ResolvedFunctionalBinGroupRecord::setArrayMode(
          p, static_cast<uint32_t>(v.arrayMode));
      ResolvedFunctionalBinGroupRecord::setDistribution(
          p, static_cast<uint32_t>(v.distribution));
      ResolvedFunctionalBinGroupRecord::setFlags(p, v.flags);
      ResolvedFunctionalBinGroupRecord::setKind(p,
                                                static_cast<uint32_t>(v.kind));
    });
  }
  Bytes &resolvedExpansionGroups =
      add(SectionKind::ResolvedTransitionExpansionGroups,
          db.resolvedTransitionExpansionGroups.size());
  for (const auto &v : db.resolvedTransitionExpansionGroups) {
    resolvedExpansionGroups.record<ResolvedTransitionExpansionGroupRecord>(
        [&](uint8_t *p) {
          ResolvedTransitionExpansionGroupRecord::setType(p, v.type);
          ResolvedTransitionExpansionGroupRecord::setConfiguration(
              p, v.configuration.data());
          ResolvedTransitionExpansionGroupRecord::setItem(p, v.item);
          ResolvedTransitionExpansionGroupRecord::setTemplateBin(p,
                                                                 v.templateBin);
          ResolvedTransitionExpansionGroupRecord::setTemplateAlternativeOrdinal(
              p, v.templateAlternativeOrdinal);
          ResolvedTransitionExpansionGroupRecord::setFirstAlternative(
              p, v.firstAlternative);
          ResolvedTransitionExpansionGroupRecord::setAlternativeCount(
              p, v.alternativeCount);
          ResolvedTransitionExpansionGroupRecord::setFlags(p, v.flags);
          ResolvedTransitionExpansionGroupRecord::setExpansionCount(
              p, v.expansionCount);
        });
  }
  Bytes &resolvedCrossAutomaticBinCountLimbs =
      add(SectionKind::ResolvedCrossAutomaticBinCountLimbs,
          db.resolvedCrossAutomaticBinCountLimbs.size());
  for (uint64_t limb : db.resolvedCrossAutomaticBinCountLimbs)
    resolvedCrossAutomaticBinCountLimbs
        .record<ResolvedCrossAutomaticBinCountLimbRecord>([&](uint8_t *p) {
          ResolvedCrossAutomaticBinCountLimbRecord::setValue(p, limb);
        });
  Bytes &resolvedCrossAutomaticNodes =
      add(SectionKind::ResolvedCrossAutomaticNodes,
          db.resolvedCrossAutomaticNodes.size());
  for (const auto &v : db.resolvedCrossAutomaticNodes)
    resolvedCrossAutomaticNodes.record<ResolvedCrossAutomaticNodeRecord>(
        [&](uint8_t *p) {
          ResolvedCrossAutomaticNodeRecord::setType(p, v.type);
          ResolvedCrossAutomaticNodeRecord::setConfiguration(
              p, v.configuration.data());
          ResolvedCrossAutomaticNodeRecord::setCross(p, v.cross);
          ResolvedCrossAutomaticNodeRecord::setId(p, v.id);
          ResolvedCrossAutomaticNodeRecord::setTargetOrdinal(p,
                                                             v.targetOrdinal);
          ResolvedCrossAutomaticNodeRecord::setFirstEdge(p, v.firstEdge);
          ResolvedCrossAutomaticNodeRecord::setEdgeCount(p, v.edgeCount);
          ResolvedCrossAutomaticNodeRecord::setFlags(p, v.flags);
        });
  Bytes &resolvedCrossAutomaticEdges =
      add(SectionKind::ResolvedCrossAutomaticEdges,
          db.resolvedCrossAutomaticEdges.size());
  for (const auto &v : db.resolvedCrossAutomaticEdges)
    resolvedCrossAutomaticEdges.record<ResolvedCrossAutomaticEdgeRecord>(
        [&](uint8_t *p) {
          ResolvedCrossAutomaticEdgeRecord::setNode(p, v.node);
          ResolvedCrossAutomaticEdgeRecord::setBin(p, v.bin);
          ResolvedCrossAutomaticEdgeRecord::setChild(p, v.child);
          ResolvedCrossAutomaticEdgeRecord::setOrdinal(p, v.ordinal);
          ResolvedCrossAutomaticEdgeRecord::setFlags(p, v.flags);
        });
  Bytes &formals =
      add(SectionKind::FunctionalFormals, db.functionalFormals.size());
  for (const auto &v : db.functionalFormals) {
    formals.record<FunctionalFormalRecord>([&](uint8_t *p) {
      FunctionalFormalRecord::setId(p, v.id);
      FunctionalFormalRecord::setType(p, v.type);
      FunctionalFormalRecord::setName(p, strings.get(v.name));
      FunctionalFormalRecord::setKind(p, static_cast<uint32_t>(v.kind));
      FunctionalFormalRecord::setDirection(p,
                                           static_cast<uint32_t>(v.direction));
      FunctionalFormalRecord::setResultKind(
          p, static_cast<uint32_t>(v.resultKind));
      FunctionalFormalRecord::setFlags(p, v.flags);
      FunctionalFormalRecord::setBitWidth(p, v.bitWidth);
      FunctionalFormalRecord::setSignedness(
          p, static_cast<uint32_t>(v.signedness));
      FunctionalFormalRecord::setOrdinal(p, v.ordinal);
      FunctionalFormalRecord::setDefaultExpression(p, v.defaultExpression);
      FunctionalFormalRecord::setValueType(p, v.valueType);
    });
  }
  Bytes &rio = add(SectionKind::ResolvedInstanceOptions,
                   db.resolvedInstanceOptions.size());
  for (const auto &v : db.resolvedInstanceOptions)
    rio.record<ResolvedInstanceOptionRecord>([&](uint8_t *p) {
      ResolvedInstanceOptionRecord::setRun(p, v.run.data());
      ResolvedInstanceOptionRecord::setInstance(p, v.instance);
      ResolvedInstanceOptionRecord::setOwner(p, v.owner);
      ResolvedInstanceOptionRecord::setOwnerKind(
          p, static_cast<uint32_t>(v.ownerKind));
      ResolvedInstanceOptionRecord::setOption(p,
                                              static_cast<uint32_t>(v.option));
      ResolvedInstanceOptionRecord::setValueKind(
          p, static_cast<uint32_t>(v.valueKind));
      ResolvedInstanceOptionRecord::setStringValue(p,
                                                   strings.get(v.stringValue));
      ResolvedInstanceOptionRecord::setValue(p, v.value);
      ResolvedInstanceOptionRecord::setFlags(p, v.flags);
    });
  Bytes &containerTypes = add(SectionKind::FunctionalContainerTypes,
                              db.functionalContainerTypes.size());
  for (const auto &v : db.functionalContainerTypes)
    containerTypes.record<FunctionalContainerTypeRecord>([&](uint8_t *p) {
      FunctionalContainerTypeRecord::setId(p, v.id);
      FunctionalContainerTypeRecord::setKind(p, static_cast<uint32_t>(v.kind));
      FunctionalContainerTypeRecord::setKeyKind(
          p, static_cast<uint32_t>(v.keyKind));
      FunctionalContainerTypeRecord::setElementType(p, v.elementType);
      FunctionalContainerTypeRecord::setKeyWidth(p, v.keyWidth);
      FunctionalContainerTypeRecord::setBound(p, v.bound);
    });
  Bytes &aggregateTypes = add(SectionKind::FunctionalAggregateTypes,
                              db.functionalAggregateTypes.size());
  for (const auto &v : db.functionalAggregateTypes)
    aggregateTypes.record<FunctionalAggregateTypeRecord>([&](uint8_t *p) {
      FunctionalAggregateTypeRecord::setId(p, v.id);
      FunctionalAggregateTypeRecord::setElementType(p, v.elementType);
      FunctionalAggregateTypeRecord::setValueSize(p, v.valueSize);
      FunctionalAggregateTypeRecord::setAlignment(p, v.alignment);
      FunctionalAggregateTypeRecord::setBitWidth(p, v.bitWidth);
      FunctionalAggregateTypeRecord::setFlags(p, v.flags);
    });
  Bytes &classTypes =
      add(SectionKind::FunctionalClassTypes, db.functionalClassTypes.size());
  for (const auto &v : db.functionalClassTypes)
    classTypes.record<FunctionalClassTypeRecord>([&](uint8_t *p) {
      FunctionalClassTypeRecord::setId(p, v.id);
      FunctionalClassTypeRecord::setClassType(p, v.classType);
    });
  Bytes &virtualInterfaceTypes =
      add(SectionKind::FunctionalVirtualInterfaceTypes,
          db.functionalVirtualInterfaceTypes.size());
  for (const auto &v : db.functionalVirtualInterfaceTypes)
    virtualInterfaceTypes.record<FunctionalVirtualInterfaceTypeRecord>(
        [&](uint8_t *p) {
          FunctionalVirtualInterfaceTypeRecord::setId(p, v.id);
          FunctionalVirtualInterfaceTypeRecord::setInterfaceType(
              p, v.interfaceType);
        });
  Bytes &virtualInterfaceScopes =
      add(SectionKind::FunctionalVirtualInterfaceScopes,
          db.functionalVirtualInterfaceScopes.size());
  for (const auto &v : db.functionalVirtualInterfaceScopes)
    virtualInterfaceScopes.record<FunctionalVirtualInterfaceScopeRecord>(
        [&](uint8_t *p) {
          FunctionalVirtualInterfaceScopeRecord::setId(p, v.id);
          FunctionalVirtualInterfaceScopeRecord::setInterfaceType(
              p, v.interfaceType);
        });
  Bytes &predicateNodes =
      add(SectionKind::CrossPredicateNodes, db.crossPredicateNodes.size());
  for (const auto &v : db.crossPredicateNodes) {
    predicateNodes.record<CrossPredicateNodeRecord>([&](uint8_t *p) {
      CrossPredicateNodeRecord::setId(p, v.id);
      CrossPredicateNodeRecord::setSelector(p, v.selector);
      CrossPredicateNodeRecord::setFirstOperand(p, v.firstOperand);
      CrossPredicateNodeRecord::setOperandCount(p, v.operandCount);
      CrossPredicateNodeRecord::setExpression(p, v.expression);
      CrossPredicateNodeRecord::setTarget(p, v.target);
      CrossPredicateNodeRecord::setKind(p, static_cast<uint32_t>(v.kind));
      CrossPredicateNodeRecord::setBitWidth(p, v.bitWidth);
      CrossPredicateNodeRecord::setSignedness(
          p, static_cast<uint32_t>(v.signedness));
      CrossPredicateNodeRecord::setOrdinal(p, v.ordinal);
      CrossPredicateNodeRecord::setFlags(p, v.flags);
      CrossPredicateNodeRecord::setElementWidth(p, v.elementWidth);
      CrossPredicateNodeRecord::setIndexBase(p, v.indexBase);
    });
  }
  Bytes &predicateOperands = add(SectionKind::CrossPredicateOperands,
                                 db.crossPredicateOperands.size());
  for (uint64_t operand : db.crossPredicateOperands)
    predicateOperands.record<CrossPredicateOperandRecord>([&](uint8_t *p) {
      CrossPredicateOperandRecord::setOperand(p, operand);
    });
  Bytes &assertions =
      add(SectionKind::AssertionPoints, db.assertionPoints.size());
  for (const auto &v : db.assertionPoints)
    assertions.record<AssertionPointRecord>([&](uint8_t *p) {
      AssertionPointRecord::setId(p, v.id);
      AssertionPointRecord::setScope(p, v.scope);
      AssertionPointRecord::setFile(p, v.file);
      AssertionPointRecord::setName(p, strings.get(v.name));
      AssertionPointRecord::setKind(p, static_cast<uint32_t>(v.kind));
      AssertionPointRecord::setLine(p, v.line);
      AssertionPointRecord::setColumn(p, v.column);
      AssertionPointRecord::setEndLine(p, v.endLine);
      AssertionPointRecord::setEndColumn(p, v.endColumn);
      AssertionPointRecord::setFlags(p, v.flags);
    });
  Bytes &fsm = add(SectionKind::FSMStates, db.fsmStates.size());
  for (const auto &v : db.fsmStates)
    fsm.record<FSMStateRecord>([&](uint8_t *p) {
      FSMStateRecord::setId(p, v.id);
      FSMStateRecord::setScope(p, v.scope);
      FSMStateRecord::setFile(p, v.file);
      FSMStateRecord::setMachine(p, v.machine);
      FSMStateRecord::setValue(p, v.value);
      FSMStateRecord::setMachineName(p, strings.get(v.machineName));
      FSMStateRecord::setName(p, strings.get(v.name));
      FSMStateRecord::setWidth(p, v.width);
      FSMStateRecord::setLine(p, v.line);
      FSMStateRecord::setColumn(p, v.column);
      FSMStateRecord::setFlags(p, v.flags);
    });
  finish();
  if (!allGood || sectionIndex != sections.size())
    return failure == Status::Ok ? Status::InvalidDatabase : failure;
  return Status::Ok;
}

void hashString(SHA256 &hash, const std::string &text) {
  uint8_t size[8];
  uint64_t n = text.size();
  for (unsigned i = 0; i != 8; ++i)
    size[i] = uint8_t(n >> (i * 8));
  hash.update(size, 8);
  hash.update(reinterpret_cast<const uint8_t *>(text.data()), text.size());
}
template <typename T> void hashScalar(SHA256 &hash, T value) {
  uint8_t bytes[sizeof(T)];
  using U = typename std::make_unsigned<T>::type;
  U v = static_cast<U>(value);
  for (size_t i = 0; i != sizeof(T); ++i)
    bytes[i] = uint8_t(v >> (i * 8));
  hash.update(bytes, sizeof(bytes));
}

struct DirectoryEntry {
  SectionKind kind;
  uint32_t flags;
  uint64_t offset;
  uint64_t size;
  uint64_t count;
};

const SectionDescriptor *descriptor(SectionKind kind) {
  for (const auto &d : ParserSectionDescriptors)
    if (d.kind == kind)
      return &d;
  return nullptr;
}

template <size_t N>
const RecordDescriptor *
recordDescriptor(const RecordDescriptor (&descriptors)[N],
                 SectionKind section) {
  for (const auto &record : descriptors)
    if (record.section == section)
      return &record;
  return nullptr;
}

} // namespace

bool isValidUtf8(const std::string &text) { return validUtf8(text); }

Digest sha256(const uint8_t *data, size_t size) {
  SHA256 hash;
  if (data && size)
    hash.update(data, size);
  return hash.finish();
}

Digest computeSchemaFingerprint(const Database &db) {
  SHA256 h;
  auto files = sorted(db.sourceFiles, [](const auto &a) { return a.id; });
  for (const auto &v : files) {
    hashScalar(h, uint32_t(2));
    hashScalar(h, v.id);
    hashString(h, v.path);
    h.update(v.digest.data(), v.digest.size());
  }
  auto scopes = sorted(db.scopes, [](const auto &a) { return a.id; });
  for (const auto &v : scopes) {
    hashScalar(h, uint32_t(3));
    hashScalar(h, v.id);
    hashScalar(h, v.parent);
    hashString(h, v.name);
    hashScalar(h, v.kind);
    hashString(h, v.definition);
  }
  for (const auto &v :
       sorted(db.assertionPoints, [](const auto &a) { return a.id; })) {
    hashScalar(h, uint32_t(65));
    hashScalar(h, v.id);
    hashScalar(h, v.scope);
    hashScalar(h, v.file);
    hashString(h, v.name);
    hashScalar(h, static_cast<uint32_t>(v.kind));
    hashScalar(h, v.line);
    hashScalar(h, v.column);
    hashScalar(h, v.endLine);
    hashScalar(h, v.endColumn);
    hashScalar(h, v.flags);
  }
  for (const auto &v :
       sorted(db.fsmStates, [](const auto &a) { return a.id; })) {
    hashScalar(h, uint32_t(66));
    hashScalar(h, v.id);
    hashScalar(h, v.scope);
    hashScalar(h, v.file);
    hashScalar(h, v.machine);
    hashScalar(h, v.value);
    hashString(h, v.machineName);
    hashString(h, v.name);
    hashScalar(h, v.width);
    hashScalar(h, v.line);
    hashScalar(h, v.column);
    hashScalar(h, v.flags);
  }
  auto points = sorted(db.linePoints, [](const auto &a) { return a.id; });
  for (const auto &v : points) {
    hashScalar(h, uint32_t(4));
    hashScalar(h, v.id);
    hashScalar(h, v.file);
    hashScalar(h, v.endFile);
    hashScalar(h, v.scope);
    hashString(h, v.macroName);
    hashScalar(h, v.line);
    hashScalar(h, v.column);
    hashScalar(h, v.endLine);
    hashScalar(h, v.endColumn);
    hashScalar(h, v.semanticPhase);
    hashScalar(h, v.flags);
  }
  auto objects = sorted(db.toggleObjects, [](const auto &a) { return a.id; });
  for (const auto &v : objects) {
    hashScalar(h, uint32_t(5));
    hashScalar(h, v.id);
    hashScalar(h, v.scope);
    hashScalar(h, v.file);
    hashString(h, v.name);
    hashScalar(h, v.typeRoot);
    hashScalar(h, v.bitWidth);
    hashScalar(h, v.line);
    hashScalar(h, v.column);
    hashScalar(h, v.endLine);
    hashScalar(h, v.endColumn);
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.toggleDimensions) {
    hashScalar(h, uint32_t(6));
    hashScalar(h, v.object);
    hashScalar(h, v.parent);
    hashScalar(h, static_cast<uint32_t>(v.kind));
    hashScalar(h, v.firstChild);
    hashScalar(h, v.childCount);
    hashScalar(h, v.left);
    hashScalar(h, v.right);
    hashScalar(h, v.bitOffset);
    hashScalar(h, v.bitWidth);
    hashString(h, v.name);
    hashScalar(h, v.flags);
  }
  auto types = sorted(db.functionalTypes, [](const auto &a) { return a.id; });
  for (const auto &v : types) {
    hashScalar(h, uint32_t(7));
    hashScalar(h, v.id);
    hashScalar(h, v.scope);
    hashString(h, v.name);
    hashScalar(h, v.base);
    hashScalar(h, v.languageVersion);
    hashString(h, v.hierarchy);
  }
  auto items = sorted(db.functionalItems, [](const auto &a) { return a.id; });
  for (const auto &v : items) {
    hashScalar(h, uint32_t(8));
    hashScalar(h, v.id);
    hashScalar(h, v.type);
    hashString(h, v.name);
    hashScalar(h, v.kind);
    hashScalar(h, v.flags);
    hashScalar(h, v.goal);
    hashScalar(h, v.weight);
    hashScalar(h, v.ordinal);
    hashString(h, v.hierarchy);
  }
  auto bins = sorted(db.functionalBins, [](const auto &a) { return a.id; });
  for (const auto &v : bins) {
    hashScalar(h, uint32_t(9));
    hashScalar(h, v.id);
    hashScalar(h, v.item);
    hashString(h, v.name);
    hashScalar(h, v.kind);
    hashScalar(h, v.flags);
    hashScalar(h, v.atLeast);
    hashScalar(h, v.ordinal);
    hashString(h, v.hierarchy);
  }
  for (const auto &v : db.transitionPrograms) {
    hashScalar(h, uint32_t(10));
    hashScalar(h, v.bin);
    hashScalar(h, v.item);
    hashScalar(h, v.alternativeCount);
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.crossPlans) {
    hashScalar(h, uint32_t(11));
    hashScalar(h, v.item);
    hashScalar(h, v.targetCount);
    hashScalar(h, v.binCount);
    hashScalar(h, static_cast<uint32_t>(v.retainAutoPolicy));
    hashScalar(h, v.flags);
    hashScalar(h, v.iffExpression);
    hashScalar(h, v.tupleElementType);
    hashScalar(h, v.tupleProvenanceSpan);
    hashScalar(h, v.tupleFlags);
  }
  auto exclusions = sorted(db.exclusions, [](const auto &a) {
    return std::tie(a.metric, a.entity);
  });
  for (const auto &v : exclusions) {
    hashScalar(h, uint32_t(12));
    hashScalar(h, v.entity);
    hashScalar(h, static_cast<uint32_t>(v.metric));
    hashString(h, v.reason);
    hashScalar(h, v.flags);
  }
  auto functionalSources = sorted(db.functionalSourceRanges, [](const auto &a) {
    return std::tie(a.bin, a.role, a.ordinal);
  });
  for (const auto &v : functionalSources) {
    hashScalar(h, uint32_t(19));
    hashScalar(h, v.bin);
    hashScalar(h, static_cast<uint32_t>(v.role));
    hashScalar(h, v.ordinal);
    hashScalar(h, v.file);
    hashScalar(h, v.endFile);
    hashString(h, v.macroName);
    hashScalar(h, v.line);
    hashScalar(h, v.column);
    hashScalar(h, v.endLine);
    hashScalar(h, v.endColumn);
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.transitionAlternatives) {
    hashScalar(h, uint32_t(20));
    hashScalar(h, v.bin);
    hashScalar(h, v.terminalValueSet);
    hashScalar(h, v.stepCount);
    hashScalar(h, v.ordinal);
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.transitionSteps) {
    hashScalar(h, uint32_t(21));
    hashScalar(h, v.bin);
    hashScalar(h, v.valueSet);
    hashScalar(h, v.lowerExpression);
    hashScalar(h, v.upperExpression);
    hashScalar(h, v.lowerBound);
    hashScalar(h, v.upperBound);
    hashScalar(h, v.alternativeOrdinal);
    hashScalar(h, v.ordinal);
    hashScalar(h, static_cast<uint32_t>(v.repetition));
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.crossTargets) {
    hashScalar(h, uint32_t(22));
    hashScalar(h, v.cross);
    hashScalar(h, v.target);
    hashScalar(h, v.ordinal);
    hashScalar(h, v.tupleBitOffset);
    hashScalar(h, v.tupleBitWidth);
    hashScalar(h, static_cast<uint32_t>(v.tupleResultKind));
    hashScalar(h, static_cast<uint32_t>(v.tupleSignedness));
    hashScalar(h, v.tupleFlags);
  }
  for (const auto &v : db.crossBins) {
    hashScalar(h, uint32_t(23));
    hashScalar(h, v.bin);
    hashScalar(h, v.cross);
    hashScalar(h, v.rootSelector);
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.crossSelectorNodes) {
    hashScalar(h, uint32_t(24));
    hashScalar(h, v.id);
    hashScalar(h, v.cross);
    hashScalar(h, v.target);
    hashScalar(h, v.bin);
    hashScalar(h, v.valueSet);
    hashScalar(h, v.withExpression);
    hashScalar(h, v.constructionExpression);
    hashScalar(h, v.tupleSet);
    hashScalar(h, v.matchesExpression);
    hashScalar(h, v.operandCount);
    hashScalar(h, static_cast<uint32_t>(v.kind));
    hashScalar(h, v.ordinal);
    hashScalar(h, v.flags);
    hashScalar(h, static_cast<uint32_t>(v.matchesPolicy));
    hashScalar(h, v.matchesCount);
    if (v.predicateRoot)
      hashScalar(h, v.predicateRoot);
  }
  for (const auto &v : db.crossPredicateNodes) {
    hashScalar(h, uint32_t(63));
    hashScalar(h, v.id);
    hashScalar(h, v.selector);
    hashScalar(h, v.firstOperand);
    hashScalar(h, v.operandCount);
    hashScalar(h, v.expression);
    hashScalar(h, v.target);
    hashScalar(h, static_cast<uint32_t>(v.kind));
    hashScalar(h, v.bitWidth);
    hashScalar(h, static_cast<uint32_t>(v.signedness));
    hashScalar(h, v.ordinal);
    hashScalar(h, v.flags);
    hashScalar(h, v.elementWidth);
    hashScalar(h, v.indexBase);
  }
  for (uint64_t operand : db.crossPredicateOperands) {
    hashScalar(h, uint32_t(64));
    hashScalar(h, operand);
  }
  for (const auto &v : db.crossSelectorOperands) {
    hashScalar(h, uint32_t(25));
    hashScalar(h, v.node);
    hashScalar(h, v.operand);
    hashScalar(h, v.ordinal);
  }
  for (const auto &v : db.functionalValueSets) {
    hashScalar(h, uint32_t(27));
    hashScalar(h, v.id);
    hashScalar(h, v.item);
    hashScalar(h, v.atomCount);
    hashScalar(h, v.bitWidth);
    hashScalar(h, static_cast<uint32_t>(v.kind));
    hashScalar(h, v.flags);
    hashScalar(h, static_cast<uint32_t>(v.signedness));
    hashScalar(h, v.setExpression);
  }
  for (const auto &v : db.functionalValueAtoms) {
    hashScalar(h, uint32_t(28));
    hashScalar(h, v.valueSet);
    hashScalar(h, v.realLowBits);
    hashScalar(h, v.realHighBits);
    hashScalar(h, v.limbCount);
    hashScalar(h, v.ordinal);
    hashScalar(h, static_cast<uint32_t>(v.kind));
    hashScalar(h, v.flags);
    hashScalar(h, v.lowerExpression);
    hashScalar(h, v.upperExpression);
  }
  for (const auto &v : db.functionalValueLimbs) {
    hashScalar(h, uint32_t(29));
    hashScalar(h, v.valueSet);
    hashScalar(h, v.atomOrdinal);
    hashScalar(h, v.ordinal);
    hashScalar(h, v.lowAval);
    hashScalar(h, v.lowBval);
    hashScalar(h, v.highAval);
    hashScalar(h, v.highBval);
    hashScalar(h, v.wildcardMask);
  }
  for (const auto &v : db.functionalExpressions) {
    hashScalar(h, uint32_t(30));
    hashScalar(h, v.id);
    hashScalar(h, v.owner);
    hashScalar(h, static_cast<uint32_t>(v.ownerKind));
    hashScalar(h, static_cast<uint32_t>(v.role));
    hashScalar(h, static_cast<uint32_t>(v.resultKind));
    hashScalar(h, v.flags);
    h.update(v.semanticDigest.data(), v.semanticDigest.size());
    hashScalar(h, v.bitWidth);
    hashScalar(h, static_cast<uint32_t>(v.signedness));
    hashScalar(h, v.ownerOrdinal);
    hashScalar(h, v.ownerSubordinal);
    hashScalar(h, static_cast<uint32_t>(v.evaluationPhase));
    hashScalar(h, v.resultOrdinal);
  }
  for (const auto &v : db.functionalBinPlans) {
    hashScalar(h, uint32_t(40));
    hashScalar(h, v.bin);
    hashScalar(h, v.valueSet);
    hashScalar(h, v.iffExpression);
    hashScalar(h, v.cardinalityExpression);
    hashScalar(h, v.arrayCardinality);
    hashScalar(h, static_cast<uint32_t>(v.arrayMode));
    hashScalar(h, static_cast<uint32_t>(v.distribution));
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.functionalTupleSets) {
    hashScalar(h, uint32_t(41));
    hashScalar(h, v.id);
    hashScalar(h, v.cross);
    hashScalar(h, v.selector);
    hashScalar(h, v.tupleCount);
    hashScalar(h, static_cast<uint32_t>(v.elementMode));
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.functionalTupleSetTuples) {
    hashScalar(h, uint32_t(42));
    hashScalar(h, v.tupleSet);
    hashScalar(h, v.id);
    hashScalar(h, v.componentCount);
    hashScalar(h, v.ordinal);
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.functionalTupleSetComponents) {
    hashScalar(h, uint32_t(43));
    hashScalar(h, v.tuple);
    hashScalar(h, v.target);
    hashScalar(h, v.bin);
    hashScalar(h, v.valueSet);
    hashScalar(h, v.ordinal);
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.functionalOptionPlans) {
    hashScalar(h, uint32_t(44));
    hashScalar(h, v.owner);
    hashScalar(h, v.expression);
    hashScalar(h, static_cast<uint32_t>(v.ownerKind));
    hashScalar(h, static_cast<uint32_t>(v.scope));
    hashScalar(h, static_cast<uint32_t>(v.option));
    hashScalar(h, v.ordinal);
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.functionalFormals) {
    hashScalar(h, uint32_t(56));
    hashScalar(h, v.id);
    hashScalar(h, v.type);
    hashString(h, v.name);
    hashScalar(h, static_cast<uint32_t>(v.kind));
    hashScalar(h, static_cast<uint32_t>(v.direction));
    hashScalar(h, static_cast<uint32_t>(v.resultKind));
    hashScalar(h, v.flags);
    hashScalar(h, v.bitWidth);
    hashScalar(h, static_cast<uint32_t>(v.signedness));
    hashScalar(h, v.ordinal);
    hashScalar(h, v.defaultExpression);
    hashScalar(h, v.valueType);
  }
  for (const auto &v : db.functionalContainerTypes) {
    hashScalar(h, uint32_t(58));
    hashScalar(h, v.id);
    hashScalar(h, static_cast<uint32_t>(v.kind));
    hashScalar(h, static_cast<uint32_t>(v.keyKind));
    hashScalar(h, v.elementType);
    hashScalar(h, v.keyWidth);
    hashScalar(h, v.bound);
  }
  for (const auto &v : db.functionalAggregateTypes) {
    hashScalar(h, uint32_t(59));
    hashScalar(h, v.id);
    hashScalar(h, v.elementType);
    hashScalar(h, v.valueSize);
    hashScalar(h, v.alignment);
    hashScalar(h, v.bitWidth);
    hashScalar(h, v.flags);
  }
  for (const auto &v : db.functionalClassTypes) {
    hashScalar(h, uint32_t(60));
    hashScalar(h, v.id);
    hashScalar(h, v.classType);
  }
  for (const auto &v : db.functionalVirtualInterfaceTypes) {
    hashScalar(h, uint32_t(61));
    hashScalar(h, v.id);
    hashScalar(h, v.interfaceType);
  }
  for (const auto &v : db.functionalVirtualInterfaceScopes) {
    hashScalar(h, uint32_t(62));
    hashScalar(h, v.id);
    hashScalar(h, v.interfaceType);
  }
  return h.finish();
}

static Status appendConfigurationView(Database &destination,
                                      const Database &provider,
                                      const ConfigurationView &view) {
  if (!view.configuration)
    return Status::InvalidReference;
  auto fits = [](uint64_t first, uint64_t count, size_t size) {
    return first <= size && count <= size - first;
  };
  size_t providerBinBase =
      !view.resolvedFunctionalBins.empty()
          ? &view.resolvedFunctionalBins.front() -
                provider.resolvedFunctionalBins.data()
      : !view.resolvedFunctionalBinGroups.empty()
          ? view.resolvedFunctionalBinGroups.front().firstBin
          : 0;
  size_t providerAlternativeBase =
      !view.resolvedTransitionAlternatives.empty()
          ? &view.resolvedTransitionAlternatives.front() -
                provider.resolvedTransitionAlternatives.data()
      : !view.resolvedTransitionExpansionGroups.empty()
          ? view.resolvedTransitionExpansionGroups.front().firstAlternative
          : 0;
  for (const auto &group : view.resolvedFunctionalBinGroups)
    if (group.firstBin < providerBinBase ||
        !fits(group.firstBin - providerBinBase, group.binCount,
              view.resolvedFunctionalBins.size()))
      return Status::InvalidReference;
  for (const auto &alternative : view.resolvedTransitionAlternatives)
    if (!fits(alternative.firstStep, alternative.stepCount,
              provider.resolvedTransitionSteps.size()))
      return Status::InvalidReference;
  for (const auto &group : view.resolvedTransitionExpansionGroups)
    if (group.firstAlternative < providerAlternativeBase ||
        !fits(group.firstAlternative - providerAlternativeBase,
              group.alternativeCount,
              view.resolvedTransitionAlternatives.size()))
      return Status::InvalidReference;
  for (const auto &plan : view.resolvedCrossPlans)
    if (!fits(plan.firstAutomaticBinCountLimb, plan.automaticBinCountLimbCount,
              provider.resolvedCrossAutomaticBinCountLimbs.size()))
      return Status::InvalidReference;
  for (const auto &node : view.resolvedCrossAutomaticNodes)
    if (!fits(node.firstEdge, node.edgeCount,
              provider.resolvedCrossAutomaticEdges.size()))
      return Status::InvalidReference;
  for (const auto &set : view.resolvedFunctionalValueSets) {
    if (!fits(set.firstAtom, set.atomCount,
              provider.resolvedFunctionalValueAtoms.size()))
      return Status::InvalidReference;
    for (uint32_t i = 0; i != set.atomCount; ++i) {
      const auto &row =
          provider.resolvedFunctionalValueAtoms[set.firstAtom + i];
      if (!fits(row.firstLimb, row.limbCount,
                provider.resolvedFunctionalValueLimbs.size()))
        return Status::InvalidReference;
    }
  }
  for (const auto &set : view.resolvedFunctionalTupleSets) {
    if (!fits(set.firstTuple, set.tupleCount,
              provider.resolvedFunctionalTupleSetTuples.size()))
      return Status::InvalidReference;
    for (uint32_t i = 0; i != set.tupleCount; ++i) {
      const auto &row =
          provider.resolvedFunctionalTupleSetTuples[set.firstTuple + i];
      if (!fits(row.firstComponent, row.componentCount,
                provider.resolvedFunctionalTupleSetComponents.size()))
        return Status::InvalidReference;
    }
  }
  auto fitsAppend = [](size_t current, uint64_t count) {
    return current <= UINT32_MAX && count <= UINT32_MAX - current;
  };
  uint64_t atoms = 0, limbs = 0, steps = 0, countLimbs = 0, edges = 0,
           tuples = 0, components = 0;
  for (const auto &set : view.resolvedFunctionalValueSets) {
    atoms += set.atomCount;
    for (uint32_t i = 0; i != set.atomCount; ++i)
      limbs +=
          provider.resolvedFunctionalValueAtoms[set.firstAtom + i].limbCount;
  }
  for (const auto &row : view.resolvedTransitionAlternatives)
    steps += row.stepCount;
  for (const auto &row : view.resolvedCrossPlans)
    countLimbs += row.automaticBinCountLimbCount;
  for (const auto &row : view.resolvedCrossAutomaticNodes)
    edges += row.edgeCount;
  for (const auto &set : view.resolvedFunctionalTupleSets) {
    tuples += set.tupleCount;
    for (uint32_t i = 0; i != set.tupleCount; ++i)
      components +=
          provider.resolvedFunctionalTupleSetTuples[set.firstTuple + i]
              .componentCount;
  }
  if (!fitsAppend(destination.resolvedFunctionalBins.size(),
                  view.resolvedFunctionalBins.size()) ||
      !fitsAppend(destination.resolvedTransitionAlternatives.size(),
                  view.resolvedTransitionAlternatives.size()) ||
      !fitsAppend(destination.resolvedFunctionalValueAtoms.size(), atoms) ||
      !fitsAppend(destination.resolvedFunctionalValueLimbs.size(), limbs) ||
      !fitsAppend(destination.resolvedTransitionSteps.size(), steps) ||
      !fitsAppend(destination.resolvedCrossAutomaticBinCountLimbs.size(),
                  countLimbs) ||
      !fitsAppend(destination.resolvedCrossAutomaticEdges.size(), edges) ||
      !fitsAppend(destination.resolvedFunctionalTupleSetTuples.size(),
                  tuples) ||
      !fitsAppend(destination.resolvedFunctionalTupleSetComponents.size(),
                  components))
    return Status::IntegerOverflow;
  auto appendRows = [](auto &to, const auto &from) {
    for (const auto &row : from)
      to.push_back(row);
  };
  destination.functionalConfigurations.push_back(*view.configuration);
  appendRows(destination.functionalConfigurationOptions,
             view.functionalConfigurationOptions);
  appendRows(destination.resolvedFunctionalItems, view.resolvedFunctionalItems);
  size_t destinationBinBase = destination.resolvedFunctionalBins.size();
  appendRows(destination.resolvedFunctionalBins, view.resolvedFunctionalBins);
  for (const auto &group : view.resolvedFunctionalBinGroups) {
    auto copy = group;
    copy.firstBin = destinationBinBase + (group.firstBin - providerBinBase);
    destination.resolvedFunctionalBinGroups.push_back(copy);
  }
  for (const auto &set : view.resolvedFunctionalValueSets) {
    auto copy = set;
    copy.firstAtom = destination.resolvedFunctionalValueAtoms.size();
    for (uint32_t atomIndex = 0; atomIndex != set.atomCount; ++atomIndex) {
      const auto &sourceAtom =
          provider.resolvedFunctionalValueAtoms[set.firstAtom + atomIndex];
      auto atom = sourceAtom;
      atom.firstLimb = destination.resolvedFunctionalValueLimbs.size();
      for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex)
        destination.resolvedFunctionalValueLimbs.push_back(
            provider.resolvedFunctionalValueLimbs[sourceAtom.firstLimb +
                                                  limbIndex]);
      destination.resolvedFunctionalValueAtoms.push_back(atom);
    }
    destination.resolvedFunctionalValueSets.push_back(copy);
  }
  appendRows(destination.resolvedFunctionalBinPlans,
             view.resolvedFunctionalBinPlans);
  size_t destinationAlternativeBase =
      destination.resolvedTransitionAlternatives.size();
  for (const auto &alternative : view.resolvedTransitionAlternatives) {
    auto copy = alternative;
    copy.firstStep = destination.resolvedTransitionSteps.size();
    destination.resolvedTransitionSteps.insert(
        destination.resolvedTransitionSteps.end(),
        provider.resolvedTransitionSteps.begin() + alternative.firstStep,
        provider.resolvedTransitionSteps.begin() + alternative.firstStep +
            alternative.stepCount);
    destination.resolvedTransitionAlternatives.push_back(copy);
  }
  for (const auto &group : view.resolvedTransitionExpansionGroups) {
    auto copy = group;
    copy.firstAlternative = destinationAlternativeBase +
                            (group.firstAlternative - providerAlternativeBase);
    destination.resolvedTransitionExpansionGroups.push_back(copy);
  }
  for (const auto &plan : view.resolvedCrossPlans) {
    if (destination.resolvedCrossAutomaticBinCountLimbs.size() > UINT32_MAX)
      return Status::IntegerOverflow;
    auto copy = plan;
    copy.firstAutomaticBinCountLimb = static_cast<uint32_t>(
        destination.resolvedCrossAutomaticBinCountLimbs.size());
    destination.resolvedCrossAutomaticBinCountLimbs.insert(
        destination.resolvedCrossAutomaticBinCountLimbs.end(),
        provider.resolvedCrossAutomaticBinCountLimbs.begin() +
            plan.firstAutomaticBinCountLimb,
        provider.resolvedCrossAutomaticBinCountLimbs.begin() +
            plan.firstAutomaticBinCountLimb + plan.automaticBinCountLimbCount);
    destination.resolvedCrossPlans.push_back(copy);
  }
  for (const auto &node : view.resolvedCrossAutomaticNodes) {
    if (destination.resolvedCrossAutomaticEdges.size() > UINT32_MAX)
      return Status::IntegerOverflow;
    auto copy = node;
    copy.firstEdge =
        static_cast<uint32_t>(destination.resolvedCrossAutomaticEdges.size());
    destination.resolvedCrossAutomaticEdges.insert(
        destination.resolvedCrossAutomaticEdges.end(),
        provider.resolvedCrossAutomaticEdges.begin() + node.firstEdge,
        provider.resolvedCrossAutomaticEdges.begin() + node.firstEdge +
            node.edgeCount);
    destination.resolvedCrossAutomaticNodes.push_back(copy);
  }
  appendRows(destination.resolvedCrossSelectorBindings,
             view.resolvedCrossSelectorBindings);
  for (const auto &set : view.resolvedFunctionalTupleSets) {
    auto copy = set;
    copy.firstTuple = destination.resolvedFunctionalTupleSetTuples.size();
    for (uint32_t tupleIndex = 0; tupleIndex != set.tupleCount; ++tupleIndex) {
      const auto &sourceTuple =
          provider
              .resolvedFunctionalTupleSetTuples[set.firstTuple + tupleIndex];
      auto tuple = sourceTuple;
      tuple.firstComponent =
          destination.resolvedFunctionalTupleSetComponents.size();
      for (uint32_t componentIndex = 0; componentIndex != tuple.componentCount;
           ++componentIndex)
        destination.resolvedFunctionalTupleSetComponents.push_back(
            provider.resolvedFunctionalTupleSetComponents
                [sourceTuple.firstComponent + componentIndex]);
      destination.resolvedFunctionalTupleSetTuples.push_back(tuple);
    }
    destination.resolvedFunctionalTupleSets.push_back(copy);
  }
  return Status::Ok;
}

Digest detail::computeConfigurationBundleDigest(const Database &db,
                                                const ConfigurationIndex &index,
                                                uint64_t type,
                                                const Digest &configuration,
                                                bool includeResolvedIDs) {
  const auto &view = index.get(type, configuration);
  SHA256 h;
  static constexpr char domain[] = "talos.coverage.v1.configuration";
  h.update(reinterpret_cast<const uint8_t *>(domain), sizeof(domain) - 1);
  hashScalar(h, type);
  IndexMap<uint64_t, const ResolvedFunctionalItem *> items;
  IndexMap<uint64_t, const ResolvedFunctionalBin *> bins;
  IndexMap<uint64_t, const ResolvedFunctionalValueSet *> sets;
  for (const auto &v : view.resolvedFunctionalItems)
    if (v.type == type && v.configuration == configuration)
      items.emplace(v.id, &v);
  for (const auto &v : view.resolvedFunctionalBins)
    if (v.type == type && v.configuration == configuration)
      bins.emplace(v.id, &v);
  for (const auto &v : view.resolvedFunctionalValueSets)
    if (v.type == type && v.configuration == configuration)
      sets.emplace(v.id, &v);
  auto itemTemplate = [&](uint64_t id) {
    auto found = items.find(id);
    return found == items.end() ? uint64_t{0} : found->second->templateItem;
  };
  auto hashItemReference = [&](uint64_t id) {
    auto found = items.find(id);
    hashScalar(h, found == items.end() ? uint64_t{0}
                                       : found->second->templateItem);
    hashScalar(h, found == items.end() ? uint32_t{0} : found->second->ordinal);
  };
  auto hashBinReference = [&](uint64_t id) {
    auto found = bins.find(id);
    hashScalar(h,
               found == bins.end() ? uint64_t{0} : found->second->templateBin);
    hashScalar(h, found == bins.end() ? uint64_t{0}
                                      : itemTemplate(found->second->item));
    hashScalar(h, found == bins.end() ? uint32_t{0}
                                      : found->second->expansionOrdinal);
  };
  auto hashSetReference = [&](uint64_t id) {
    auto found = sets.find(id);
    hashScalar(h, found == sets.end() ? uint64_t{0}
                                      : found->second->templateValueSet);
    hashScalar(h, found == sets.end() ? uint64_t{0}
                                      : itemTemplate(found->second->item));
    hashScalar(h, found == sets.end()
                      ? uint32_t{0}
                      : static_cast<uint32_t>(found->second->role));
    if (found == sets.end()) {
      hashScalar(h, uint64_t{0});
      hashScalar(h, uint64_t{0});
      hashScalar(h, uint32_t{0});
      hashScalar(h, uint32_t{0});
    } else {
      hashBinReference(found->second->ownerBin);
      hashScalar(h, found->second->ownerSelector);
      hashScalar(h, found->second->ownerOrdinal);
      hashScalar(h, found->second->ownerSubordinal);
    }
  };
  std::vector<const ResolvedFunctionalItem *> itemOrder;
  std::vector<const ResolvedFunctionalBin *> binOrder;
  std::vector<const ResolvedFunctionalValueSet *> setOrder;
  for (const auto &[id, value] : items)
    itemOrder.push_back(value);
  for (const auto &[id, value] : bins)
    binOrder.push_back(value);
  for (const auto &[id, value] : sets)
    setOrder.push_back(value);
  if (!includeResolvedIDs) {
    sortByKey(itemOrder.begin(), itemOrder.end(), [](const auto *a) {
      return std::tie(a->templateItem, a->ordinal, a->name, a->hierarchy);
    });
    sortByKey(binOrder.begin(), binOrder.end(), [&](const auto *a) {
      return std::make_tuple(a->templateBin, itemTemplate(a->item),
                             a->expansionOrdinal, a->ordinal, a->name);
    });
    sortByKey(setOrder.begin(), setOrder.end(), [&](const auto *a) {
      auto key = [&](const auto *value) {
        auto owner = bins.find(value->ownerBin);
        return std::make_tuple(
            value->templateValueSet, value->role,
            owner == bins.end() ? uint64_t{0} : owner->second->templateBin,
            owner == bins.end() ? uint32_t{0} : owner->second->expansionOrdinal,
            value->ownerSelector, value->ownerOrdinal, value->ownerSubordinal,
            itemTemplate(value->item), value->kind, value->bitWidth);
      };
      return key(a);
    });
  }
  for (const auto *v : itemOrder) {
    hashScalar(h, uint32_t(1));
    if (includeResolvedIDs)
      hashScalar(h, v->id);
    hashScalar(h, v->templateItem);
    hashString(h, v->name);
    hashScalar(h, v->kind);
    hashScalar(h, v->flags);
    hashScalar(h, v->goal);
    hashScalar(h, v->weight);
    hashScalar(h, v->ordinal);
    hashString(h, v->hierarchy);
  }
  for (const auto *v : binOrder) {
    hashScalar(h, uint32_t(2));
    if (includeResolvedIDs)
      hashScalar(h, v->id);
    hashScalar(h, v->templateBin);
    hashItemReference(v->item);
    hashString(h, v->name);
    hashScalar(h, v->kind);
    hashScalar(h, v->flags);
    hashScalar(h, v->ordinal);
    hashScalar(h, v->expansionOrdinal);
    hashScalar(h, v->atLeast);
    hashString(h, v->hierarchy);
  }
  for (const auto *v : setOrder) {
    hashScalar(h, uint32_t(3));
    if (includeResolvedIDs)
      hashScalar(h, v->id);
    hashScalar(h, v->templateValueSet);
    hashItemReference(v->item);
    hashScalar(h, v->atomCount);
    hashScalar(h, v->bitWidth);
    hashScalar(h, v->kind);
    hashScalar(h, v->flags);
    hashScalar(h, v->signedness);
    hashScalar(h, v->role);
    hashBinReference(v->ownerBin);
    hashScalar(h, v->ownerSelector);
    hashScalar(h, v->ownerOrdinal);
    hashScalar(h, v->ownerSubordinal);
    for (uint32_t atomIndex = 0; atomIndex != v->atomCount; ++atomIndex) {
      const auto &atom =
          db.resolvedFunctionalValueAtoms[v->firstAtom + atomIndex];
      hashScalar(h, atom.realLowBits);
      hashScalar(h, atom.realHighBits);
      hashScalar(h, atom.limbCount);
      hashScalar(h, atom.ordinal);
      hashScalar(h, atom.kind);
      hashScalar(h, atom.flags);
      for (uint32_t limbIndex = 0; limbIndex != atom.limbCount; ++limbIndex) {
        const auto &limb =
            db.resolvedFunctionalValueLimbs[atom.firstLimb + limbIndex];
        hashScalar(h, limb.ordinal);
        hashScalar(h, limb.lowAval);
        hashScalar(h, limb.lowBval);
        hashScalar(h, limb.highAval);
        hashScalar(h, limb.highBval);
        hashScalar(h, limb.wildcardMask);
      }
    }
  }
  std::vector<const FunctionalConfigurationOption *> optionOrder;
  for (const auto &v : view.functionalConfigurationOptions)
    if (v.type == type && v.configuration == configuration)
      optionOrder.push_back(&v);
  sortByKey(optionOrder.begin(), optionOrder.end(), [&](const auto *a) {
    auto owner = [&](const auto *v) {
      return v->ownerKind == FunctionalConfigurationOptionOwnerKind::Group
                 ? type
                 : itemTemplate(v->owner);
    };
    return std::make_tuple(a->ownerKind, owner(a), a->scope, a->option);
  });
  for (const auto *row : optionOrder) {
    const auto &v = *row;
    hashScalar(h, uint32_t(4));
    hashScalar(h, v.ownerKind);
    if (v.ownerKind == FunctionalConfigurationOptionOwnerKind::Group)
      hashScalar(h, type);
    else
      hashItemReference(v.owner);
    hashScalar(h, v.scope);
    hashScalar(h, v.option);
    hashScalar(h, v.valueKind);
    hashScalar(h, v.flags);
    hashScalar(h, v.value);
    hashString(h, v.stringValue);
  }
  std::vector<const ResolvedFunctionalBinGroup *> binGroupOrder;
  for (const auto &v : view.resolvedFunctionalBinGroups)
    if (v.type == type && v.configuration == configuration)
      binGroupOrder.push_back(&v);
  auto templateBinOrdinal = [&](uint64_t id) {
    const auto *found = lookupRecord(index.templateBins, id);
    return found ? found->ordinal : UINT32_MAX;
  };
  sortByKey(binGroupOrder.begin(), binGroupOrder.end(), [&](const auto *a) {
    return std::make_tuple(itemTemplate(a->item),
                           templateBinOrdinal(a->templateBin), a->templateBin,
                           a->kind);
  });
  for (const auto *row : binGroupOrder) {
    hashScalar(h, uint32_t(10));
    hashItemReference(row->item);
    hashScalar(h, row->templateBin);
    hashScalar(h, row->binCount);
    hashScalar(h, row->arrayCardinality);
    hashScalar(h, row->arrayMode);
    hashScalar(h, row->distribution);
    hashScalar(h, row->flags);
    hashScalar(h, row->kind);
  }
  std::vector<const ResolvedFunctionalBinPlan *> binPlanOrder;
  for (const auto &v : view.resolvedFunctionalBinPlans)
    if (v.type == type && v.configuration == configuration)
      binPlanOrder.push_back(&v);
  sortByKey(binPlanOrder.begin(), binPlanOrder.end(), [&](const auto *a) {
    const auto *left = bins.at(a->bin);
    return std::make_tuple(itemTemplate(left->item), left->templateBin,
                           left->ordinal, left->expansionOrdinal);
  });
  for (const auto *row : binPlanOrder) {
    const auto &v = *row;
    hashScalar(h, uint32_t(5));
    hashBinReference(v.bin);
    hashSetReference(v.valueSet);
    hashScalar(h, v.iffExpression);
    hashScalar(h, v.cardinalityExpression);
    hashScalar(h, v.arrayCardinality);
    hashScalar(h, v.arrayMode);
    hashScalar(h, v.distribution);
    hashScalar(h, v.flags);
  }
  std::vector<const ResolvedTransitionAlternative *> alternativeOrder;
  for (const auto &v : view.resolvedTransitionAlternatives)
    if (v.type == type && v.configuration == configuration)
      alternativeOrder.push_back(&v);
  sortByKey(alternativeOrder.begin(), alternativeOrder.end(),
            [&](const auto *a) {
              const auto *left = bins.at(a->bin);
              return std::make_tuple(itemTemplate(left->item),
                                     left->templateBin, left->expansionOrdinal,
                                     a->templateAlternativeOrdinal,
                                     a->expansionOrdinal, a->ordinal);
            });
  for (const auto *row : alternativeOrder) {
    const auto &alternative = *row;
    hashScalar(h, uint32_t(6));
    if (includeResolvedIDs)
      hashScalar(h, alternative.id);
    hashBinReference(alternative.bin);
    hashScalar(h, alternative.templateAlternativeOrdinal);
    hashScalar(h, alternative.expansionOrdinal);
    hashScalar(h, alternative.stepCount);
    hashScalar(h, alternative.ordinal);
    hashScalar(h, alternative.flags);
    for (uint32_t stepIndex = 0; stepIndex != alternative.stepCount;
         ++stepIndex) {
      const auto &step =
          db.resolvedTransitionSteps[alternative.firstStep + stepIndex];
      hashSetReference(step.valueSet);
      hashScalar(h, step.lowerBound);
      hashScalar(h, step.upperBound);
      hashScalar(h, step.ordinal);
      hashScalar(h, step.flags);
    }
  }
  std::vector<const ResolvedTransitionExpansionGroup *> expansionGroupOrder;
  for (const auto &v : view.resolvedTransitionExpansionGroups)
    if (v.type == type && v.configuration == configuration)
      expansionGroupOrder.push_back(&v);
  sortByKey(expansionGroupOrder.begin(), expansionGroupOrder.end(),
            [&](const auto *a) {
              return std::make_tuple(itemTemplate(a->item), a->templateBin,
                                     a->templateAlternativeOrdinal);
            });
  for (const auto *row : expansionGroupOrder) {
    hashScalar(h, uint32_t(11));
    hashItemReference(row->item);
    hashScalar(h, row->templateBin);
    hashScalar(h, row->templateAlternativeOrdinal);
    hashScalar(h, row->alternativeCount);
    hashScalar(h, row->flags);
    hashScalar(h, row->expansionCount);
  }
  IndexMap<uint64_t, std::vector<const ResolvedCrossAutomaticNode *>>
      nodesByCross;
  for (const auto &node : view.resolvedCrossAutomaticNodes)
    nodesByCross[node.cross].push_back(&node);
  std::vector<const ResolvedCrossPlan *> crossPlanOrder;
  for (const auto &v : view.resolvedCrossPlans)
    if (v.type == type && v.configuration == configuration)
      crossPlanOrder.push_back(&v);
  sortByKey(crossPlanOrder.begin(), crossPlanOrder.end(),
            [&](const auto *a) { return itemTemplate(a->cross); });
  for (const auto *row : crossPlanOrder) {
    const auto &v = *row;
    hashScalar(h, uint32_t(7));
    hashItemReference(v.cross);
    hashScalar(h, v.retainAutoPolicy);
    hashScalar(h, v.flags);
    hashScalar(h, v.automaticBinCountLimbCount);
    for (uint32_t index = 0; index != v.automaticBinCountLimbCount; ++index)
      hashScalar(
          h,
          db.resolvedCrossAutomaticBinCountLimbs[v.firstAutomaticBinCountLimb +
                                                 index]);
    IndexMap<uint64_t, const ResolvedCrossAutomaticNode *> automaticNodes;
    auto nodeRows = nodesByCross.find(v.cross);
    if (nodeRows != nodesByCross.end())
      for (const auto *node : nodeRows->second)
        automaticNodes.emplace(node->id, node);
    IndexMap<uint64_t, Digest> nodeDigests;
    std::vector<const ResolvedCrossAutomaticNode *> reverseNodes;
    for (const auto &[id, node] : automaticNodes)
      reverseNodes.push_back(node);
    sortByKey(reverseNodes.begin(), reverseNodes.end(), [](const auto *a) {
      return std::make_tuple(~a->targetOrdinal, ~a->id);
    });
    for (const auto *nodePointer : reverseNodes) {
      SHA256 nodeHash;
      static constexpr char nodeDomain[] =
          "talos.coverage.v1.resolved-cross-automatic-node";
      nodeHash.update(reinterpret_cast<const uint8_t *>(nodeDomain),
                      sizeof(nodeDomain) - 1);
      const auto &node = *nodePointer;
      if (includeResolvedIDs)
        hashScalar(nodeHash, node.id);
      hashScalar(nodeHash, node.targetOrdinal);
      hashScalar(nodeHash, node.edgeCount);
      for (uint32_t index = 0; index != node.edgeCount; ++index) {
        const auto &edge =
            db.resolvedCrossAutomaticEdges[node.firstEdge + index];
        auto bin = bins.find(edge.bin);
        if (includeResolvedIDs) {
          hashScalar(nodeHash, edge.bin);
          hashScalar(nodeHash, edge.child);
        }
        hashScalar(nodeHash,
                   bin == bins.end() ? uint64_t{0} : bin->second->templateBin);
        hashScalar(nodeHash, bin == bins.end()
                                 ? uint64_t{0}
                                 : itemTemplate(bin->second->item));
        hashScalar(nodeHash, bin == bins.end() ? uint32_t{0}
                                               : bin->second->expansionOrdinal);
        hashString(nodeHash,
                   bin == bins.end() ? std::string{} : bin->second->name);
        auto child = nodeDigests.find(edge.child);
        Digest childDigest =
            edge.child && child != nodeDigests.end() ? child->second : Digest{};
        nodeHash.update(childDigest.data(), childDigest.size());
        hashScalar(nodeHash, edge.ordinal);
        hashScalar(nodeHash, edge.flags);
      }
      Digest digest = nodeHash.finish();
      nodeDigests.emplace(node.id, digest);
    }
    auto root = nodeDigests.find(v.rootNode);
    Digest rootDigest =
        v.rootNode && root != nodeDigests.end() ? root->second : Digest{};
    h.update(rootDigest.data(), rootDigest.size());
  }
  IndexMap<uint64_t, const ResolvedFunctionalTupleSet *> tupleSetsByID;
  for (const auto &set : view.resolvedFunctionalTupleSets)
    tupleSetsByID.emplace(set.id, &set);
  std::vector<const ResolvedCrossSelectorBinding *> bindingOrder;
  for (const auto &v : view.resolvedCrossSelectorBindings)
    if (v.type == type && v.configuration == configuration)
      bindingOrder.push_back(&v);
  sortByKey(bindingOrder.begin(), bindingOrder.end(), [&](const auto *a) {
    return std::make_pair(itemTemplate(a->cross), a->node);
  });
  for (const auto *row : bindingOrder) {
    const auto &v = *row;
    hashScalar(h, uint32_t(8));
    hashItemReference(v.cross);
    hashScalar(h, v.node);
    hashSetReference(v.valueSet);
    hashScalar(h, v.withExpression);
    const auto *tupleSet = lookupRecord(tupleSetsByID, v.tupleSet);
    hashScalar(h, !tupleSet ? uint64_t{0} : tupleSet->templateTupleSet);
    hashScalar(h, !tupleSet ? uint64_t{0} : tupleSet->selector);
    hashScalar(h, !tupleSet ? uint32_t{0}
                            : static_cast<uint32_t>(tupleSet->elementMode));
    hashScalar(h, v.matchesPolicy);
    hashScalar(h, v.flags);
    hashScalar(h, v.matchesCount);
  }
  std::vector<const ResolvedFunctionalTupleSet *> tupleSetOrder;
  for (const auto &v : view.resolvedFunctionalTupleSets)
    if (v.type == type && v.configuration == configuration)
      tupleSetOrder.push_back(&v);
  sortByKey(tupleSetOrder.begin(), tupleSetOrder.end(), [&](const auto *a) {
    return std::make_tuple(a->templateTupleSet, itemTemplate(a->cross),
                           a->selector, a->elementMode);
  });
  for (const auto *row : tupleSetOrder) {
    const auto &v = *row;
    hashScalar(h, uint32_t(9));
    if (includeResolvedIDs)
      hashScalar(h, v.id);
    hashScalar(h, v.templateTupleSet);
    hashItemReference(v.cross);
    hashScalar(h, v.selector);
    hashScalar(h, v.tupleCount);
    hashScalar(h, v.elementMode);
    hashScalar(h, v.flags);
    for (uint32_t tupleIndex = 0; tupleIndex != v.tupleCount; ++tupleIndex) {
      const auto &tuple =
          db.resolvedFunctionalTupleSetTuples[v.firstTuple + tupleIndex];
      if (includeResolvedIDs)
        hashScalar(h, tuple.id);
      hashScalar(h, tuple.componentCount);
      hashScalar(h, tuple.ordinal);
      hashScalar(h, tuple.flags);
      for (uint32_t componentIndex = 0; componentIndex != tuple.componentCount;
           ++componentIndex) {
        const auto &component =
            db.resolvedFunctionalTupleSetComponents[tuple.firstComponent +
                                                    componentIndex];
        hashItemReference(component.target);
        hashBinReference(component.bin);
        hashSetReference(component.valueSet);
        hashScalar(h, component.ordinal);
        hashScalar(h, component.flags);
      }
    }
  }
  return h.finish();
}

Digest
computeFunctionalConfigurationFingerprint(const Database &db, uint64_t type,
                                          const Digest &configurationKey) {
  const ConfigurationIndex index(db);
  return computeConfigurationBundleDigest(db, index, type, configurationKey,
                                          /*includeResolvedIDs=*/false);
}

bool isSchemaOnly(const Database &db) {
  return db.runs.empty() && db.resolvedInstances.empty() &&
         db.resolvedInstanceOptions.empty() && db.counters.empty() &&
         db.illegalBinDiagnostics.empty() &&
         db.functionalConfigurations.empty() &&
         db.functionalConfigurationOptions.empty() &&
         db.resolvedFunctionalItems.empty() &&
         db.resolvedFunctionalBins.empty() &&
         db.resolvedTransitionAlternatives.empty() &&
         db.resolvedTransitionExpansionGroups.empty() &&
         db.resolvedTransitionSteps.empty() && db.resolvedCrossPlans.empty() &&
         db.resolvedCrossAutomaticBinCountLimbs.empty() &&
         db.resolvedCrossAutomaticNodes.empty() &&
         db.resolvedCrossAutomaticEdges.empty() &&
         db.resolvedCrossSelectorBindings.empty() &&
         db.resolvedFunctionalValueSets.empty() &&
         db.resolvedFunctionalValueAtoms.empty() &&
         db.resolvedFunctionalValueLimbs.empty() &&
         db.resolvedFunctionalBinPlans.empty() &&
         db.resolvedFunctionalBinGroups.empty() &&
         db.resolvedFunctionalTupleSets.empty() &&
         db.resolvedFunctionalTupleSetTuples.empty() &&
         db.resolvedFunctionalTupleSetComponents.empty() &&
         db.sparseCrossTuples.empty() && db.sparseCrossTupleComponents.empty();
}

Status partitionFunctionalConfigurations(const Database &database,
                                         std::vector<Database> &result,
                                         Diagnostic *diagnostic) {
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  try {
#endif
    IndexSet<ConfigurationKey> seen;
    for (const auto &configuration : database.functionalConfigurations)
      if (!seen.insert({configuration.type, configuration.configuration})
               .second) {
        setDiagnostic(diagnostic, Status::UnsortedOrDuplicate, 0,
                      SectionKind::FunctionalConfigurations, NoRecord,
                      "configuration");
        return Status::UnsortedOrDuplicate;
      }
    const ConfigurationIndex index(database);
    std::vector<Database> prepared;
    prepared.reserve(index.views.size());
    for (const auto &[key, view] : index.views) {
      (void)key;
      prepared.emplace_back();
      Status status = appendConfigurationView(prepared.back(), database, view);
      if (status != Status::Ok) {
        setDiagnostic(diagnostic, status, 0,
                      SectionKind::FunctionalConfigurations, NoRecord,
                      "payload span");
        return status;
      }
    }
    result.swap(prepared);
    return Status::Ok;
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  } catch (const std::bad_alloc &) {
    return Status::OutOfMemory;
  } catch (const std::length_error &) {
    return Status::IntegerOverflow;
  }
#endif
}

Status canonicalizeFunctionalConfigurations(Database &database,
                                            Diagnostic *diagnostic) {
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  try {
#endif
    IndexSet<ConfigurationKey> seen;
    for (const auto &configuration : database.functionalConfigurations)
      if (!seen.insert({configuration.type, configuration.configuration})
               .second) {
        setDiagnostic(diagnostic, Status::UnsortedOrDuplicate, 0,
                      SectionKind::FunctionalConfigurations, NoRecord,
                      "configuration");
        return Status::UnsortedOrDuplicate;
      }
    const ConfigurationIndex index(database);
    Database canonical;
    for (const auto &[key, view] : index.views) {
      (void)key;
      Status status = appendConfigurationView(canonical, database, view);
      if (status != Status::Ok) {
        setDiagnostic(diagnostic, status, 0,
                      SectionKind::FunctionalConfigurations, NoRecord,
                      "payload span");
        return status;
      }
    }
    database.functionalConfigurations.swap(canonical.functionalConfigurations);
    database.functionalConfigurationOptions.swap(
        canonical.functionalConfigurationOptions);
    database.resolvedFunctionalItems.swap(canonical.resolvedFunctionalItems);
    database.resolvedFunctionalBins.swap(canonical.resolvedFunctionalBins);
    database.resolvedFunctionalValueSets.swap(
        canonical.resolvedFunctionalValueSets);
    database.resolvedFunctionalValueAtoms.swap(
        canonical.resolvedFunctionalValueAtoms);
    database.resolvedFunctionalValueLimbs.swap(
        canonical.resolvedFunctionalValueLimbs);
    database.resolvedFunctionalBinPlans.swap(
        canonical.resolvedFunctionalBinPlans);
    database.resolvedFunctionalBinGroups.swap(
        canonical.resolvedFunctionalBinGroups);
    database.resolvedTransitionAlternatives.swap(
        canonical.resolvedTransitionAlternatives);
    database.resolvedTransitionExpansionGroups.swap(
        canonical.resolvedTransitionExpansionGroups);
    database.resolvedTransitionSteps.swap(canonical.resolvedTransitionSteps);
    database.resolvedCrossPlans.swap(canonical.resolvedCrossPlans);
    database.resolvedCrossAutomaticBinCountLimbs.swap(
        canonical.resolvedCrossAutomaticBinCountLimbs);
    database.resolvedCrossAutomaticNodes.swap(
        canonical.resolvedCrossAutomaticNodes);
    database.resolvedCrossAutomaticEdges.swap(
        canonical.resolvedCrossAutomaticEdges);
    database.resolvedCrossSelectorBindings.swap(
        canonical.resolvedCrossSelectorBindings);
    database.resolvedFunctionalTupleSets.swap(
        canonical.resolvedFunctionalTupleSets);
    database.resolvedFunctionalTupleSetTuples.swap(
        canonical.resolvedFunctionalTupleSetTuples);
    database.resolvedFunctionalTupleSetComponents.swap(
        canonical.resolvedFunctionalTupleSetComponents);
    return Status::Ok;
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  } catch (const std::bad_alloc &) {
    setDiagnostic(diagnostic, Status::OutOfMemory, 0, SectionKind::Strings,
                  NoRecord, "allocation");
    return Status::OutOfMemory;
  } catch (const std::length_error &) {
    return Status::LimitExceeded;
  }
#endif
}

Status serialize(const Database &database, WriteCallback callback, void *user,
                 Diagnostic *diagnostic) {
  if (!callback) {
    setDiagnostic(diagnostic, Status::InvalidArgument, 0, SectionKind::Strings,
                  NoRecord, "callback");
    return Status::InvalidArgument;
  }
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  try {
#endif
    Status checked = validate(database, diagnostic);
    if (checked != Status::Ok)
      return checked;
    StringTable strings;
    Status stringStatus = collectStrings(database, strings);
    if (stringStatus != Status::Ok) {
      setDiagnostic(diagnostic, stringStatus, 0, SectionKind::Strings, NoRecord,
                    "string_count");
      return stringStatus;
    }
    std::vector<EncodedSection> sections;
    SectionKind failedSection = SectionKind::Strings;
    uint64_t failedRecord = NoRecord;
    const char *failedField = nullptr;
    Status encoded = planSections(database, strings, sections);
    if (encoded != Status::Ok) {
      setDiagnostic(diagnostic, encoded, 0, failedSection, failedRecord,
                    "layout");
      return encoded;
    }
    uint64_t dirBytes = 0, start = 0;
    if (mulOverflow(sections.size(), DirectoryRecordSize, dirBytes) ||
        addOverflow(HeaderSize, dirBytes, start) ||
        align8(start) == UINT64_MAX) {
      setDiagnostic(diagnostic, Status::IntegerOverflow, HeaderSize,
                    SectionKind::Strings, NoRecord, "directory_size");
      return Status::IntegerOverflow;
    }
    start = align8(start);
    uint64_t total = start;
    for (const auto &s : sections) {
      if (addOverflow(total, s.size, total) || align8(total) == UINT64_MAX) {
        setDiagnostic(diagnostic, Status::IntegerOverflow, total, s.kind,
                      NoRecord, "section_size");
        return Status::IntegerOverflow;
      }
      total = align8(total);
    }
    if (addOverflow(total, ChecksumSize, total)) {
      setDiagnostic(diagnostic, Status::IntegerOverflow, total,
                    SectionKind::Strings, NoRecord, "checksum_size");
      return Status::IntegerOverflow;
    }
    HeaderBytes prefix;
    if (!prefix.reserve(start)) {
      setDiagnostic(diagnostic, Status::OutOfMemory, 0, SectionKind::Strings,
                    NoRecord, "header");
      return Status::OutOfMemory;
    }
    prefix.raw(Magic, 8);
    prefix.u32(database.flags);
    prefix.u32(static_cast<uint32_t>(sections.size()));
    prefix.u64(total);
    prefix.u64(HeaderSize);
    Digest fingerprint = computeSchemaFingerprint(database);
    prefix.raw(fingerprint);
    uint64_t offset = start;
    for (const auto &s : sections) {
      prefix.u32(static_cast<uint32_t>(s.kind));
      prefix.u32(s.flags);
      prefix.u64(offset);
      prefix.u64(s.size);
      prefix.u64(s.count);
      uint64_t sectionEnd = 0;
      if (addOverflow(offset, s.size, sectionEnd) ||
          align8(sectionEnd) == UINT64_MAX) {
        setDiagnostic(diagnostic, Status::IntegerOverflow, 0, s.kind, NoRecord,
                      "section_size");
        return Status::IntegerOverflow;
      }
      offset = align8(sectionEnd);
    }
    prefix.pad8();

    SHA256 hash;
    struct Stream {
      WriteCallback callback;
      void *user;
      SHA256 &hash;
    } stream{callback, user, hash};
    auto writeAndHash = [](const uint8_t *data, size_t size, void *user) {
      auto &stream = *static_cast<Stream *>(user);
      if (!stream.callback(data, size, stream.user))
        return false;
      stream.hash.update(data, size);
      return true;
    };
    if (!writeAndHash(prefix.value.data(), prefix.value.size(), &stream)) {
      setDiagnostic(diagnostic, Status::IoError, 0, SectionKind::Strings,
                    NoRecord, "sink");
      return Status::IoError;
    }
    encoded = encodeSections(database, strings, writeAndHash, &stream, sections,
                             &failedSection, &failedRecord, &failedField);
    if (encoded != Status::Ok) {
      setDiagnostic(diagnostic, encoded, 0, failedSection, failedRecord,
                    failedField ? failedField : "sink");
      return encoded;
    }
    Digest checksum = hash.finish();
    static_assert(ChecksumSize == std::tuple_size<Digest>::value);
    if (!callback(checksum.data(), checksum.size(), user)) {
      setDiagnostic(diagnostic, Status::IoError, total - ChecksumSize,
                    SectionKind::Strings, NoRecord, "checksum_sink");
      return Status::IoError;
    }
    if (diagnostic)
      *diagnostic = {};
    return Status::Ok;
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  } catch (const std::bad_alloc &) {
    setDiagnostic(diagnostic, Status::OutOfMemory, 0, SectionKind::Strings,
                  NoRecord, "allocation");
    return Status::OutOfMemory;
  }
#endif
}

Status serialize(const Database &database, std::vector<uint8_t> &result,
                 Diagnostic *diagnostic) {
  std::vector<uint8_t> temporary;
  auto append = [](const uint8_t *data, size_t size, void *user) {
    auto &output = *static_cast<std::vector<uint8_t> *>(user);
    output.insert(output.end(), data, data + size);
    return true;
  };
  Status status = serialize(database, append, &temporary, diagnostic);
  if (status == Status::Ok)
    result.swap(temporary);
  return status;
}

Status parse(const uint8_t *data, size_t size, Database &output,
             const ParseLimits &limits, Diagnostic *diagnostic) {
  Database result;
  auto fail = [&](Status s, uint64_t off, SectionKind sec, uint64_t rec,
                  const char *field, std::string detail = {}) {
    setDiagnostic(diagnostic, s, off, sec, rec, field, std::move(detail));
    return s;
  };
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  try {
#endif
    if (!data && size)
      return fail(Status::InvalidArgument, 0, SectionKind::Strings, NoRecord,
                  "data");
    if (size < HeaderSize + ChecksumSize)
      return fail(Status::Truncated, size, SectionKind::Strings, NoRecord,
                  "header");
    if (std::memcmp(data, Magic, 8) != 0)
      return fail(Status::BadMagic, 0, SectionKind::Strings, NoRecord, "magic");
    if ((read32(data + 8) & ~KnownHeaderFlags) != 0)
      return fail(Status::InvalidEnum, 8, SectionKind::Strings, NoRecord,
                  "flags");
    if (read64(data + 16) != size || size > limits.maxImageBytes)
      return fail(size > limits.maxImageBytes ? Status::LimitExceeded
                                              : Status::BadCount,
                  16, SectionKind::Strings, NoRecord, "image_size");
    uint64_t dirOffset = read64(data + 24);
    uint32_t count = read32(data + 12);
    if (dirOffset != HeaderSize)
      return fail(Status::BadRecordSize, 24, SectionKind::Strings, NoRecord,
                  "header_size");
    uint64_t dirSize = 0, dirEnd = 0;
    if (count > limits.maxRecords)
      return fail(Status::LimitExceeded, 12, SectionKind::Strings, NoRecord,
                  "section_count");
    const size_t payloadSize = size - ChecksumSize;
    if (mulOverflow(count, DirectoryRecordSize, dirSize) ||
        addOverflow(dirOffset, dirSize, dirEnd) || dirEnd > payloadSize)
      return fail(Status::IntegerOverflow, 12, SectionKind::Strings, NoRecord,
                  "section_count");
    Digest expected{};
    std::copy(data + payloadSize, data + size, expected.begin());
    if (sha256(data, payloadSize) != expected)
      return fail(Status::ChecksumMismatch, payloadSize, SectionKind::Strings,
                  NoRecord, "sha256");
    Digest fingerprint{};
    std::copy(data + 32, data + 64, fingerprint.begin());
    result.flags = read32(data + 8);
    result.schemaFingerprint = fingerprint;
    std::vector<DirectoryEntry> entries;
    IndexSet<uint32_t> kinds;
    uint64_t previousEnd = dirEnd;
    uint64_t previous = align8(previousEnd);
    uint32_t previousKind = 0;
    for (uint32_t i = 0; i != count; ++i) {
      const uint8_t *p = data + dirOffset + i * DirectoryRecordSize;
      uint32_t rawKind = read32(p);
      uint32_t flags = read32(p + 4);
      uint64_t off = read64(p + 8), bytes = read64(p + 16);
      uint64_t records = read64(p + 24), end = 0;
      SectionKind kind = static_cast<SectionKind>(rawKind);
      if (rawKind <= previousKind)
        return fail(Status::UnsortedOrDuplicate, dirOffset + i * 32, kind, i,
                    "kind");
      previousKind = rawKind;
      if ((flags & ~RequiredSection) != 0)
        return fail(Status::InvalidEnum, dirOffset + i * 32 + 4, kind, i,
                    "flags");
      if (off % 8 || addOverflow(off, bytes, end) || end > payloadSize ||
          off != previous)
        return fail(off % 8 ? Status::Misaligned : Status::SectionOverlap,
                    dirOffset + i * 32, kind, i, "offset");
      for (uint64_t padding = previousEnd; padding != off; ++padding)
        if (data[padding] != 0)
          return fail(Status::InvalidDatabase, padding, kind, i, "padding");
      if (bytes > limits.maxSectionBytes || records > limits.maxRecords)
        return fail(Status::LimitExceeded, off, kind, i, "section_limits");
      previousEnd = end;
      previous = align8(end);
      const auto *desc = descriptor(kind);
      if (!desc)
        return fail(Status::InvalidEnum, dirOffset + i * 32, kind, i, "kind");
      uint32_t requiredFlags = desc->required ? RequiredSection : 0;
      if (flags != requiredFlags)
        return fail(Status::InvalidEnum, dirOffset + i * 32 + 4, kind, i,
                    "flags");
      if (!kinds.insert(rawKind).second)
        return fail(Status::DuplicateSection, dirOffset + i * 32, kind, i,
                    "kind");
      if (desc->recordSize) {
        uint64_t expectedSize = 0;
        if (mulOverflow(records, desc->recordSize, expectedSize) ||
            expectedSize != bytes)
          return fail(Status::BadRecordSize, off, kind, i, "record_size");
      } else if (kind != SectionKind::Strings &&
                 ((bytes == 0) != (records == 0) || records > 1)) {
        return fail(Status::BadCount, off, kind, i, "record_count");
      }
      entries.push_back({kind, flags, off, bytes, records});
    }
    if (previous != payloadSize)
      return fail(Status::BadCount, previous, SectionKind::Strings, NoRecord,
                  "trailing_bytes");
    for (uint64_t padding = previousEnd; padding != payloadSize; ++padding)
      if (data[padding] != 0)
        return fail(Status::InvalidDatabase, padding, SectionKind::Strings,
                    NoRecord, "padding");
    for (const auto &desc : ParserSectionDescriptors)
      if (desc.required && !kinds.count(static_cast<uint32_t>(desc.kind)))
        return fail(Status::MissingSection, 0, desc.kind, NoRecord, "section");
    auto entry = [&](SectionKind kind) -> const DirectoryEntry * {
      for (const auto &e : entries)
        if (e.kind == kind)
          return &e;
      return nullptr;
    };
    std::vector<std::string> strings;
    const auto *se = entry(SectionKind::Strings);
    uint64_t cursor = se->offset, end = se->offset + se->size;
    if (se->count > limits.maxStrings)
      return fail(Status::LimitExceeded, cursor, se->kind, NoRecord,
                  "string_count");
    for (uint64_t i = 0; i != se->count; ++i) {
      if (end - cursor < 4)
        return fail(Status::Truncated, cursor, se->kind, i, "length");
      uint32_t n = read32(data + cursor);
      cursor += 4;
      if (n > limits.maxStringBytes || n > end - cursor)
        return fail(Status::LimitExceeded, cursor, se->kind, i, "string");
      std::string s(reinterpret_cast<const char *>(data + cursor), n);
      if (!validUtf8(s))
        return fail(Status::InvalidUtf8, cursor, se->kind, i, "string");
      if (!strings.empty() && strings.back() >= s)
        return fail(Status::UnsortedOrDuplicate, cursor, se->kind, i, "string");
      strings.push_back(std::move(s));
      uint64_t stringEnd = 0;
      if (addOverflow(cursor, n, stringEnd) || stringEnd > UINT64_MAX - 3)
        return fail(Status::IntegerOverflow, cursor, se->kind, i, "string");
      cursor = (stringEnd + 3) & ~uint64_t(3);
      if (cursor > end)
        return fail(Status::Truncated, cursor, se->kind, i, "padding");
      for (uint64_t padding = stringEnd; padding != cursor; ++padding)
        if (data[padding] != 0)
          return fail(Status::InvalidDatabase, padding, se->kind, i, "padding");
    }
    if (cursor != end)
      return fail(Status::BadCount, cursor, se->kind, NoRecord,
                  "trailing_bytes");
    auto str = [&](uint32_t index, const DirectoryEntry &e, uint64_t rec,
                   const char *field) -> const std::string * {
      if (index >= strings.size()) {
        setDiagnostic(diagnostic, Status::InvalidReference,
                      e.offset + rec * (descriptor(e.kind)->recordSize), e.kind,
                      rec, field);
        return nullptr;
      }
      return &strings[index];
    };
    IndexMap<SectionKind, IndexSet<uint64_t>> stableIdentities;
    IndexMap<SectionKind, IndexSet<UUID>> uuidIdentities;
    for (const RecordDescriptor &record : ParserRecordDescriptors) {
      const DirectoryEntry *section = entry(record.section);
      if (!section)
        continue;
      const FieldDescriptor *identity = nullptr;
      for (uint32_t fieldIndex = 0; fieldIndex != record.fieldCount;
           ++fieldIndex)
        if (record.fields[fieldIndex].semantic ==
                CoverageFieldSemantic::StableID ||
            record.fields[fieldIndex].semantic ==
                CoverageFieldSemantic::UUIDID) {
          identity = &record.fields[fieldIndex];
          break;
        }
      if (!identity)
        continue;
      for (uint64_t recordIndex = 0; recordIndex != section->count;
           ++recordIndex) {
        const uint8_t *recordData =
            data + section->offset + recordIndex * record.size;
        if (identity->semantic == CoverageFieldSemantic::StableID) {
          uint64_t id = 0;
          for (uint32_t byte = 0; byte != identity->width; ++byte)
            id |= uint64_t(recordData[identity->offset + byte]) << (byte * 8);
          stableIdentities[record.section].insert(id);
        } else {
          UUID uuid{};
          std::copy(recordData + identity->offset,
                    recordData + identity->offset + uuid.size(), uuid.begin());
          uuidIdentities[record.section].insert(uuid);
        }
      }
    }
    auto fixed = [&](SectionKind kind, auto decode) -> Status {
      const auto *e = entry(kind);
      if (!e)
        return Status::Ok;
      uint32_t rs = descriptor(kind)->recordSize;
      for (uint64_t i = 0; i != e->count; ++i) {
        const uint8_t *p = data + e->offset + i * rs;
        if (const RecordDescriptor *record =
                recordDescriptor(ParserRecordDescriptors, kind)) {
          const FieldDescriptor *invalidField = nullptr;
          bool physicalValid = ParserValidatePhysicalRecord(
              *record, p,
              [&](const FieldDescriptor &field, uint64_t value,
                  const uint8_t *fieldData) {
                const DomainDescriptor *domain = ParserFindDomain(field.domain);
                if (field.domain == CoverageFieldDomain::FunctionalValueTypes) {
                  const uint8_t *recordData = fieldData - field.offset;
                  auto resultKind = static_cast<FunctionalExpressionResultKind>(
                      FunctionalFormalRecord::getResultKind(recordData));
                  SectionKind targetKind;
                  if (resultKind == FunctionalExpressionResultKind::Container ||
                      resultKind == FunctionalExpressionResultKind::Mailbox)
                    targetKind = SectionKind::FunctionalContainerTypes;
                  else if (resultKind ==
                           FunctionalExpressionResultKind::Aggregate)
                    targetKind = SectionKind::FunctionalAggregateTypes;
                  else if (resultKind ==
                           FunctionalExpressionResultKind::ClassHandle)
                    targetKind = SectionKind::FunctionalClassTypes;
                  else if (resultKind ==
                           FunctionalExpressionResultKind::Covergroup)
                    targetKind = SectionKind::FunctionalTypes;
                  else if (resultKind ==
                           FunctionalExpressionResultKind::VirtualInterface)
                    targetKind = SectionKind::FunctionalVirtualInterfaceTypes;
                  else
                    return value == 0;
                  auto identities = stableIdentities.find(targetKind);
                  return value && identities != stableIdentities.end() &&
                         identities->second.count(value);
                }
                if (field.semantic == CoverageFieldSemantic::StringIndex)
                  return value < strings.size();
                if (field.semantic == CoverageFieldSemantic::RangeStart &&
                    domain) {
                  const DirectoryEntry *target =
                      entry(static_cast<SectionKind>(domain->targetSection));
                  uint64_t targetCount = target ? target->count : 0;
                  const FieldDescriptor *countField = nullptr;
                  for (uint32_t fieldIndex = 0;
                       fieldIndex != record->fieldCount; ++fieldIndex)
                    if (std::strcmp(record->fields[fieldIndex].name,
                                    field.pairedField) == 0) {
                      countField = &record->fields[fieldIndex];
                      break;
                    }
                  if (!countField)
                    return false;
                  const uint8_t *recordData = fieldData - field.offset;
                  uint64_t rangeCount = 0;
                  for (uint32_t byte = 0; byte != countField->width; ++byte)
                    rangeCount |=
                        uint64_t(recordData[countField->offset + byte])
                        << (byte * 8);
                  uint64_t rangeEnd = 0;
                  return !addOverflow(value, rangeCount, rangeEnd) &&
                         rangeEnd <= targetCount;
                }
                if (field.semantic == CoverageFieldSemantic::RangeCount)
                  return true;
                if (field.semantic == CoverageFieldSemantic::StableIDRef &&
                    domain &&
                    domain->kind == CoverageFieldDomainKind::StableRef) {
                  if (field.nullable && value == 0)
                    return true;
                  SectionKind targetKind =
                      static_cast<SectionKind>(domain->targetSection);
                  auto identities = stableIdentities.find(targetKind);
                  return identities != stableIdentities.end() &&
                         identities->second.count(value);
                }
                if (field.semantic == CoverageFieldSemantic::UUIDRef &&
                    domain) {
                  bool zero = true;
                  for (uint32_t byte = 0; byte != field.width; ++byte)
                    zero = zero && fieldData[byte] == 0;
                  if (field.nullable && zero)
                    return true;
                  SectionKind targetKind =
                      static_cast<SectionKind>(domain->targetSection);
                  UUID uuid{};
                  if (field.width != uuid.size())
                    return false;
                  std::copy(fieldData, fieldData + uuid.size(), uuid.begin());
                  auto identities = uuidIdentities.find(targetKind);
                  return identities != uuidIdentities.end() &&
                         identities->second.count(uuid);
                }
                return true;
              },
              invalidField);
          if (!physicalValid) {
            Status status = Status::InvalidReference;
            if (invalidField &&
                (invalidField->semantic == CoverageFieldSemantic::Enum ||
                 invalidField->semantic == CoverageFieldSemantic::Flags))
              status = Status::InvalidEnum;
            else if (invalidField && invalidField->semantic ==
                                         CoverageFieldSemantic::ReservedZero)
              status = Status::InvalidDatabase;
            return fail(status,
                        e->offset + i * rs +
                            (invalidField ? invalidField->offset : 0),
                        kind, i, invalidField ? invalidField->name : "record");
          }
        }
        Status s = decode(*e, i, p);
        if (s != Status::Ok)
          return s;
      }
      return Status::Ok;
    };
    Status st;
    st = fixed(SectionKind::SourceFiles,
               [&](const auto &e, uint64_t i, const uint8_t *p) {
                 const auto *s = str(SourceFileRecord::getPath(p), e, i,
                                     SourceFileRecord::PathName);
                 if (!s)
                   return Status::InvalidReference;
                 SourceFile v;
                 v.id = SourceFileRecord::getId(p);
                 v.path = *s;
                 std::copy(SourceFileRecord::getDigest(p),
                           SourceFileRecord::getDigest(p) + v.digest.size(),
                           v.digest.begin());
                 result.sourceFiles.push_back(std::move(v));
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(
        SectionKind::ResolvedFunctionalTupleSets,
        [&](const auto &, uint64_t, const uint8_t *p) {
          ResolvedFunctionalTupleSet v;
          v.type = ResolvedFunctionalTupleSetRecord::getType(p);
          std::copy(ResolvedFunctionalTupleSetRecord::getConfiguration(p),
                    ResolvedFunctionalTupleSetRecord::getConfiguration(p) +
                        v.configuration.size(),
                    v.configuration.begin());
          v.id = ResolvedFunctionalTupleSetRecord::getId(p);
          v.templateTupleSet =
              ResolvedFunctionalTupleSetRecord::getTemplateTupleSet(p);
          v.cross = ResolvedFunctionalTupleSetRecord::getCross(p);
          v.selector = ResolvedFunctionalTupleSetRecord::getSelector(p);
          v.firstTuple = ResolvedFunctionalTupleSetRecord::getFirstTuple(p);
          v.tupleCount = ResolvedFunctionalTupleSetRecord::getTupleCount(p);
          v.elementMode = static_cast<FunctionalTupleElementMode>(
              ResolvedFunctionalTupleSetRecord::getElementMode(p));
          v.flags = ResolvedFunctionalTupleSetRecord::getFlags(p);
          result.resolvedFunctionalTupleSets.push_back(v);
          return Status::Ok;
        });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedFunctionalTupleSetTuples,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.resolvedFunctionalTupleSetTuples.push_back(
                     {ResolvedFunctionalTupleRecord::getTupleSet(p),
                      ResolvedFunctionalTupleRecord::getId(p),
                      ResolvedFunctionalTupleRecord::getFirstComponent(p),
                      ResolvedFunctionalTupleRecord::getComponentCount(p),
                      ResolvedFunctionalTupleRecord::getOrdinal(p),
                      ResolvedFunctionalTupleRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedFunctionalTupleSetComponents,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.resolvedFunctionalTupleSetComponents.push_back(
                     {ResolvedFunctionalTupleComponentRecord::getTuple(p),
                      ResolvedFunctionalTupleComponentRecord::getTarget(p),
                      ResolvedFunctionalTupleComponentRecord::getBin(p),
                      ResolvedFunctionalTupleComponentRecord::getValueSet(p),
                      ResolvedFunctionalTupleComponentRecord::getOrdinal(p),
                      ResolvedFunctionalTupleComponentRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedFunctionalValueAtoms,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.resolvedFunctionalValueAtoms.push_back(
                     {ResolvedFunctionalValueAtomRecord::getValueSet(p),
                      ResolvedFunctionalValueAtomRecord::getRealLowBits(p),
                      ResolvedFunctionalValueAtomRecord::getRealHighBits(p),
                      ResolvedFunctionalValueAtomRecord::getFirstLimb(p),
                      ResolvedFunctionalValueAtomRecord::getLimbCount(p),
                      ResolvedFunctionalValueAtomRecord::getOrdinal(p),
                      static_cast<FunctionalValueAtomKind>(
                          ResolvedFunctionalValueAtomRecord::getKind(p)),
                      ResolvedFunctionalValueAtomRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedFunctionalValueLimbs,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.resolvedFunctionalValueLimbs.push_back(
                     {ResolvedFunctionalValueLimbRecord::getValueSet(p),
                      ResolvedFunctionalValueLimbRecord::getAtomOrdinal(p),
                      ResolvedFunctionalValueLimbRecord::getOrdinal(p),
                      ResolvedFunctionalValueLimbRecord::getLowAval(p),
                      ResolvedFunctionalValueLimbRecord::getLowBval(p),
                      ResolvedFunctionalValueLimbRecord::getHighAval(p),
                      ResolvedFunctionalValueLimbRecord::getHighBval(p),
                      ResolvedFunctionalValueLimbRecord::getWildcardMask(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalBinPlans,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.functionalBinPlans.push_back(
                     {FunctionalBinPlanRecord::getBin(p),
                      FunctionalBinPlanRecord::getValueSet(p),
                      FunctionalBinPlanRecord::getIffExpression(p),
                      FunctionalBinPlanRecord::getCardinalityExpression(p),
                      FunctionalBinPlanRecord::getArrayCardinality(p),
                      static_cast<FunctionalBinArrayMode>(
                          FunctionalBinPlanRecord::getArrayMode(p)),
                      static_cast<FunctionalBinDistributionKind>(
                          FunctionalBinPlanRecord::getDistribution(p)),
                      FunctionalBinPlanRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalTupleSets,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.functionalTupleSets.push_back(
                     {FunctionalTupleSetRecord::getId(p),
                      FunctionalTupleSetRecord::getCross(p),
                      FunctionalTupleSetRecord::getSelector(p),
                      FunctionalTupleSetRecord::getFirstTuple(p),
                      FunctionalTupleSetRecord::getTupleCount(p),
                      static_cast<FunctionalTupleElementMode>(
                          FunctionalTupleSetRecord::getElementMode(p)),
                      FunctionalTupleSetRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalTupleSetTuples,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.functionalTupleSetTuples.push_back(
                     {FunctionalTupleRecord::getTupleSet(p),
                      FunctionalTupleRecord::getId(p),
                      FunctionalTupleRecord::getFirstComponent(p),
                      FunctionalTupleRecord::getComponentCount(p),
                      FunctionalTupleRecord::getOrdinal(p),
                      FunctionalTupleRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalTupleSetComponents,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.functionalTupleSetComponents.push_back(
                     {FunctionalTupleComponentRecord::getTuple(p),
                      FunctionalTupleComponentRecord::getTarget(p),
                      FunctionalTupleComponentRecord::getBin(p),
                      FunctionalTupleComponentRecord::getValueSet(p),
                      FunctionalTupleComponentRecord::getOrdinal(p),
                      FunctionalTupleComponentRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalOptionPlans,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.functionalOptionPlans.push_back(
                     {FunctionalOptionPlanRecord::getOwner(p),
                      FunctionalOptionPlanRecord::getExpression(p),
                      static_cast<FunctionalConfigurationOptionOwnerKind>(
                          FunctionalOptionPlanRecord::getOwnerKind(p)),
                      static_cast<FunctionalOptionScopeKind>(
                          FunctionalOptionPlanRecord::getScope(p)),
                      static_cast<FunctionalConfigurationOptionKind>(
                          FunctionalOptionPlanRecord::getOption(p)),
                      FunctionalOptionPlanRecord::getOrdinal(p),
                      FunctionalOptionPlanRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(
        SectionKind::FunctionalConfigurationOptions,
        [&](const auto &e, uint64_t i, const uint8_t *p) {
          const auto *stringValue =
              str(FunctionalConfigurationOptionRecord::getString(p), e, i,
                  FunctionalConfigurationOptionRecord::StringName);
          if (!stringValue)
            return Status::InvalidReference;
          FunctionalConfigurationOption v;
          v.type = FunctionalConfigurationOptionRecord::getType(p);
          std::copy(FunctionalConfigurationOptionRecord::getConfiguration(p),
                    FunctionalConfigurationOptionRecord::getConfiguration(p) +
                        v.configuration.size(),
                    v.configuration.begin());
          v.owner = FunctionalConfigurationOptionRecord::getOwner(p);
          v.ownerKind = static_cast<FunctionalConfigurationOptionOwnerKind>(
              FunctionalConfigurationOptionRecord::getOwnerKind(p));
          v.scope = static_cast<FunctionalOptionScopeKind>(
              FunctionalConfigurationOptionRecord::getScope(p));
          v.option = static_cast<FunctionalConfigurationOptionKind>(
              FunctionalConfigurationOptionRecord::getOption(p));
          v.valueKind = static_cast<FunctionalConfigurationValueKind>(
              FunctionalConfigurationOptionRecord::getValueKind(p));
          v.flags = FunctionalConfigurationOptionRecord::getFlags(p);
          v.value = FunctionalConfigurationOptionRecord::getValue(p);
          v.stringValue = *stringValue;
          result.functionalConfigurationOptions.push_back(std::move(v));
          return Status::Ok;
        });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedFunctionalBinPlans, [&](const auto &,
                                                            uint64_t,
                                                            const uint8_t *p) {
      ResolvedFunctionalBinPlan v;
      v.type = ResolvedFunctionalBinPlanRecord::getType(p);
      std::copy(ResolvedFunctionalBinPlanRecord::getConfiguration(p),
                ResolvedFunctionalBinPlanRecord::getConfiguration(p) +
                    v.configuration.size(),
                v.configuration.begin());
      v.bin = ResolvedFunctionalBinPlanRecord::getBin(p);
      v.valueSet = ResolvedFunctionalBinPlanRecord::getValueSet(p);
      v.iffExpression = ResolvedFunctionalBinPlanRecord::getIffExpression(p);
      v.cardinalityExpression =
          ResolvedFunctionalBinPlanRecord::getCardinalityExpression(p);
      v.arrayCardinality =
          ResolvedFunctionalBinPlanRecord::getArrayCardinality(p);
      v.arrayMode = static_cast<FunctionalBinArrayMode>(
          ResolvedFunctionalBinPlanRecord::getArrayMode(p));
      v.distribution = static_cast<FunctionalBinDistributionKind>(
          ResolvedFunctionalBinPlanRecord::getDistribution(p));
      v.flags = ResolvedFunctionalBinPlanRecord::getFlags(p);
      result.resolvedFunctionalBinPlans.push_back(v);
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalConfigurations,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 FunctionalConfiguration v;
                 v.type = FunctionalConfigurationRecord::getType(p);
                 std::copy(FunctionalConfigurationRecord::getConfiguration(p),
                           FunctionalConfigurationRecord::getConfiguration(p) +
                               v.configuration.size(),
                           v.configuration.begin());
                 v.flags = FunctionalConfigurationRecord::getFlags(p);
                 result.functionalConfigurations.push_back(v);
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedFunctionalItems,
               [&](const auto &e, uint64_t i, const uint8_t *p) {
                 const auto *name =
                     str(ResolvedFunctionalItemRecord::getName(p), e, i,
                         ResolvedFunctionalItemRecord::NameName);
                 const auto *hierarchy =
                     str(ResolvedFunctionalItemRecord::getHierarchy(p), e, i,
                         ResolvedFunctionalItemRecord::HierarchyName);
                 if (!name || !hierarchy)
                   return Status::InvalidReference;
                 ResolvedFunctionalItem v;
                 v.type = ResolvedFunctionalItemRecord::getType(p);
                 std::copy(ResolvedFunctionalItemRecord::getConfiguration(p),
                           ResolvedFunctionalItemRecord::getConfiguration(p) +
                               v.configuration.size(),
                           v.configuration.begin());
                 v.id = ResolvedFunctionalItemRecord::getId(p);
                 v.templateItem =
                     ResolvedFunctionalItemRecord::getTemplateItem(p);
                 v.name = *name;
                 v.kind = static_cast<FunctionalItemKind>(
                     ResolvedFunctionalItemRecord::getKind(p));
                 v.flags = ResolvedFunctionalItemRecord::getFlags(p);
                 v.goal = ResolvedFunctionalItemRecord::getGoal(p);
                 v.weight = ResolvedFunctionalItemRecord::getWeight(p);
                 v.ordinal = ResolvedFunctionalItemRecord::getOrdinal(p);
                 v.hierarchy = *hierarchy;
                 result.resolvedFunctionalItems.push_back(std::move(v));
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedFunctionalBins,
               [&](const auto &e, uint64_t i, const uint8_t *p) {
                 const auto *name =
                     str(ResolvedFunctionalBinRecord::getName(p), e, i,
                         ResolvedFunctionalBinRecord::NameName);
                 const auto *hierarchy =
                     str(ResolvedFunctionalBinRecord::getHierarchy(p), e, i,
                         ResolvedFunctionalBinRecord::HierarchyName);
                 if (!name || !hierarchy)
                   return Status::InvalidReference;
                 ResolvedFunctionalBin v;
                 v.type = ResolvedFunctionalBinRecord::getType(p);
                 std::copy(ResolvedFunctionalBinRecord::getConfiguration(p),
                           ResolvedFunctionalBinRecord::getConfiguration(p) +
                               v.configuration.size(),
                           v.configuration.begin());
                 v.id = ResolvedFunctionalBinRecord::getId(p);
                 v.templateBin = ResolvedFunctionalBinRecord::getTemplateBin(p);
                 v.item = ResolvedFunctionalBinRecord::getItem(p);
                 v.name = *name;
                 v.kind = static_cast<FunctionalBinKind>(
                     ResolvedFunctionalBinRecord::getKind(p));
                 v.flags = ResolvedFunctionalBinRecord::getFlags(p);
                 v.ordinal = ResolvedFunctionalBinRecord::getOrdinal(p);
                 v.expansionOrdinal =
                     ResolvedFunctionalBinRecord::getExpansionOrdinal(p);
                 v.atLeast = ResolvedFunctionalBinRecord::getAtLeast(p);
                 v.hierarchy = *hierarchy;
                 result.resolvedFunctionalBins.push_back(std::move(v));
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedTransitionSteps, [&](const auto &, uint64_t,
                                                         const uint8_t *p) {
      ResolvedTransitionStep v;
      v.type = ResolvedTransitionStepRecord::getType(p);
      std::copy(ResolvedTransitionStepRecord::getConfiguration(p),
                ResolvedTransitionStepRecord::getConfiguration(p) +
                    v.configuration.size(),
                v.configuration.begin());
      v.bin = ResolvedTransitionStepRecord::getBin(p);
      v.alternative = ResolvedTransitionStepRecord::getAlternative(p);
      v.valueSet = ResolvedTransitionStepRecord::getValueSet(p);
      v.lowerBound = ResolvedTransitionStepRecord::getLowerBound(p);
      v.upperBound = ResolvedTransitionStepRecord::getUpperBound(p);
      v.ordinal = ResolvedTransitionStepRecord::getOrdinal(p);
      v.flags = ResolvedTransitionStepRecord::getFlags(p);
      result.resolvedTransitionSteps.push_back(v);
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedCrossPlans,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 ResolvedCrossPlan v;
                 v.type = ResolvedCrossPlanRecord::getType(p);
                 std::copy(ResolvedCrossPlanRecord::getConfiguration(p),
                           ResolvedCrossPlanRecord::getConfiguration(p) +
                               v.configuration.size(),
                           v.configuration.begin());
                 v.cross = ResolvedCrossPlanRecord::getCross(p);
                 v.retainAutoPolicy = static_cast<CrossRetainAutoPolicy>(
                     ResolvedCrossPlanRecord::getRetainAutoPolicy(p));
                 v.flags = ResolvedCrossPlanRecord::getFlags(p);
                 v.firstAutomaticBinCountLimb =
                     ResolvedCrossPlanRecord::getFirstAutomaticBinCountLimb(p);
                 v.automaticBinCountLimbCount =
                     ResolvedCrossPlanRecord::getAutomaticBinCountLimbCount(p);
                 v.rootNode = ResolvedCrossPlanRecord::getRootNode(p);
                 result.resolvedCrossPlans.push_back(v);
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedCrossAutomaticBinCountLimbs,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.resolvedCrossAutomaticBinCountLimbs.push_back(
                     ResolvedCrossAutomaticBinCountLimbRecord::getValue(p));
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedCrossAutomaticNodes, [&](const auto &,
                                                             uint64_t,
                                                             const uint8_t *p) {
      ResolvedCrossAutomaticNode v;
      v.type = ResolvedCrossAutomaticNodeRecord::getType(p);
      std::copy(ResolvedCrossAutomaticNodeRecord::getConfiguration(p),
                ResolvedCrossAutomaticNodeRecord::getConfiguration(p) +
                    v.configuration.size(),
                v.configuration.begin());
      v.cross = ResolvedCrossAutomaticNodeRecord::getCross(p);
      v.id = ResolvedCrossAutomaticNodeRecord::getId(p);
      v.targetOrdinal = ResolvedCrossAutomaticNodeRecord::getTargetOrdinal(p);
      v.firstEdge = ResolvedCrossAutomaticNodeRecord::getFirstEdge(p);
      v.edgeCount = ResolvedCrossAutomaticNodeRecord::getEdgeCount(p);
      v.flags = ResolvedCrossAutomaticNodeRecord::getFlags(p);
      result.resolvedCrossAutomaticNodes.push_back(v);
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedCrossAutomaticEdges,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 ResolvedCrossAutomaticEdge v;
                 v.node = ResolvedCrossAutomaticEdgeRecord::getNode(p);
                 v.bin = ResolvedCrossAutomaticEdgeRecord::getBin(p);
                 v.child = ResolvedCrossAutomaticEdgeRecord::getChild(p);
                 v.ordinal = ResolvedCrossAutomaticEdgeRecord::getOrdinal(p);
                 v.flags = ResolvedCrossAutomaticEdgeRecord::getFlags(p);
                 result.resolvedCrossAutomaticEdges.push_back(v);
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(
        SectionKind::ResolvedCrossSelectorBindings,
        [&](const auto &, uint64_t, const uint8_t *p) {
          ResolvedCrossSelectorBinding v;
          v.type = ResolvedCrossSelectorBindingRecord::getType(p);
          std::copy(ResolvedCrossSelectorBindingRecord::getConfiguration(p),
                    ResolvedCrossSelectorBindingRecord::getConfiguration(p) +
                        v.configuration.size(),
                    v.configuration.begin());
          v.cross = ResolvedCrossSelectorBindingRecord::getCross(p);
          v.node = ResolvedCrossSelectorBindingRecord::getNode(p);
          v.valueSet = ResolvedCrossSelectorBindingRecord::getValueSet(p);
          v.withExpression =
              ResolvedCrossSelectorBindingRecord::getWithExpression(p);
          v.tupleSet = ResolvedCrossSelectorBindingRecord::getTupleSet(p);
          v.matchesPolicy = static_cast<CrossMatchesPolicy>(
              ResolvedCrossSelectorBindingRecord::getMatchesPolicy(p));
          v.flags = ResolvedCrossSelectorBindingRecord::getFlags(p);
          v.matchesCount =
              ResolvedCrossSelectorBindingRecord::getMatchesCount(p);
          result.resolvedCrossSelectorBindings.push_back(v);
          return Status::Ok;
        });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedFunctionalValueSets, [&](const auto &,
                                                             uint64_t,
                                                             const uint8_t *p) {
      ResolvedFunctionalValueSet v;
      v.type = ResolvedFunctionalValueSetRecord::getType(p);
      std::copy(ResolvedFunctionalValueSetRecord::getConfiguration(p),
                ResolvedFunctionalValueSetRecord::getConfiguration(p) +
                    v.configuration.size(),
                v.configuration.begin());
      v.id = ResolvedFunctionalValueSetRecord::getId(p);
      v.templateValueSet =
          ResolvedFunctionalValueSetRecord::getTemplateValueSet(p);
      v.item = ResolvedFunctionalValueSetRecord::getItem(p);
      v.firstAtom = ResolvedFunctionalValueSetRecord::getFirstAtom(p);
      v.atomCount = ResolvedFunctionalValueSetRecord::getAtomCount(p);
      v.bitWidth = ResolvedFunctionalValueSetRecord::getBitWidth(p);
      v.kind = static_cast<FunctionalValueSetKind>(
          ResolvedFunctionalValueSetRecord::getKind(p));
      v.flags = ResolvedFunctionalValueSetRecord::getFlags(p);
      v.signedness = static_cast<CoverageSignedness>(
          ResolvedFunctionalValueSetRecord::getSignedness(p));
      v.ownerBin = ResolvedFunctionalValueSetRecord::getOwnerBin(p);
      v.ownerSelector = ResolvedFunctionalValueSetRecord::getOwnerSelector(p);
      v.ownerOrdinal = ResolvedFunctionalValueSetRecord::getOwnerOrdinal(p);
      v.ownerSubordinal =
          ResolvedFunctionalValueSetRecord::getOwnerSubordinal(p);
      v.role = static_cast<ResolvedFunctionalValueSetRole>(
          ResolvedFunctionalValueSetRecord::getRole(p));
      result.resolvedFunctionalValueSets.push_back(v);
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedTransitionAlternatives, [&](const auto &,
                                                                uint64_t,
                                                                const uint8_t
                                                                    *p) {
      ResolvedTransitionAlternative v;
      v.type = ResolvedTransitionAlternativeRecord::getType(p);
      std::copy(ResolvedTransitionAlternativeRecord::getConfiguration(p),
                ResolvedTransitionAlternativeRecord::getConfiguration(p) +
                    v.configuration.size(),
                v.configuration.begin());
      v.id = ResolvedTransitionAlternativeRecord::getId(p);
      v.bin = ResolvedTransitionAlternativeRecord::getBin(p);
      v.templateAlternativeOrdinal =
          ResolvedTransitionAlternativeRecord::getTemplateAlternativeOrdinal(p);
      v.expansionOrdinal =
          ResolvedTransitionAlternativeRecord::getExpansionOrdinal(p);
      v.firstStep = ResolvedTransitionAlternativeRecord::getFirstStep(p);
      v.stepCount = ResolvedTransitionAlternativeRecord::getStepCount(p);
      v.ordinal = ResolvedTransitionAlternativeRecord::getOrdinal(p);
      v.flags = ResolvedTransitionAlternativeRecord::getFlags(p);
      result.resolvedTransitionAlternatives.push_back(v);
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(
        SectionKind::ResolvedFunctionalBinGroups,
        [&](const auto &, uint64_t, const uint8_t *p) {
          ResolvedFunctionalBinGroup v;
          v.type = ResolvedFunctionalBinGroupRecord::getType(p);
          std::copy(ResolvedFunctionalBinGroupRecord::getConfiguration(p),
                    ResolvedFunctionalBinGroupRecord::getConfiguration(p) +
                        v.configuration.size(),
                    v.configuration.begin());
          v.item = ResolvedFunctionalBinGroupRecord::getItem(p);
          v.templateBin = ResolvedFunctionalBinGroupRecord::getTemplateBin(p);
          v.firstBin = ResolvedFunctionalBinGroupRecord::getFirstBin(p);
          v.binCount = ResolvedFunctionalBinGroupRecord::getBinCount(p);
          v.arrayCardinality =
              ResolvedFunctionalBinGroupRecord::getArrayCardinality(p);
          v.arrayMode = static_cast<FunctionalBinArrayMode>(
              ResolvedFunctionalBinGroupRecord::getArrayMode(p));
          v.distribution = static_cast<FunctionalBinDistributionKind>(
              ResolvedFunctionalBinGroupRecord::getDistribution(p));
          v.flags = ResolvedFunctionalBinGroupRecord::getFlags(p);
          v.kind = static_cast<FunctionalBinKind>(
              ResolvedFunctionalBinGroupRecord::getKind(p));
          result.resolvedFunctionalBinGroups.push_back(v);
          return Status::Ok;
        });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedTransitionExpansionGroups, [&](const auto &,
                                                                   uint64_t,
                                                                   const uint8_t
                                                                       *p) {
      ResolvedTransitionExpansionGroup v;
      v.type = ResolvedTransitionExpansionGroupRecord::getType(p);
      std::copy(ResolvedTransitionExpansionGroupRecord::getConfiguration(p),
                ResolvedTransitionExpansionGroupRecord::getConfiguration(p) +
                    v.configuration.size(),
                v.configuration.begin());
      v.item = ResolvedTransitionExpansionGroupRecord::getItem(p);
      v.templateBin = ResolvedTransitionExpansionGroupRecord::getTemplateBin(p);
      v.templateAlternativeOrdinal =
          ResolvedTransitionExpansionGroupRecord::getTemplateAlternativeOrdinal(
              p);
      v.firstAlternative =
          ResolvedTransitionExpansionGroupRecord::getFirstAlternative(p);
      v.alternativeCount =
          ResolvedTransitionExpansionGroupRecord::getAlternativeCount(p);
      v.flags = ResolvedTransitionExpansionGroupRecord::getFlags(p);
      v.expansionCount =
          ResolvedTransitionExpansionGroupRecord::getExpansionCount(p);
      result.resolvedTransitionExpansionGroups.push_back(v);
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::TransitionAlternatives,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.transitionAlternatives.push_back(
                     {TransitionAlternativeRecord::getBin(p),
                      TransitionAlternativeRecord::getTerminalValueSet(p),
                      TransitionAlternativeRecord::getFirstStep(p),
                      TransitionAlternativeRecord::getStepCount(p),
                      TransitionAlternativeRecord::getOrdinal(p),
                      TransitionAlternativeRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::TransitionSteps,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.transitionSteps.push_back(
                     {TransitionStepRecord::getBin(p),
                      TransitionStepRecord::getValueSet(p),
                      TransitionStepRecord::getLowerExpression(p),
                      TransitionStepRecord::getUpperExpression(p),
                      TransitionStepRecord::getLowerBound(p),
                      TransitionStepRecord::getUpperBound(p),
                      TransitionStepRecord::getAlternativeOrdinal(p),
                      TransitionStepRecord::getOrdinal(p),
                      static_cast<TransitionRepetitionKind>(
                          TransitionStepRecord::getRepetition(p)),
                      TransitionStepRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::CrossTargets, [&](const auto &, uint64_t,
                                              const uint8_t *p) {
      result.crossTargets.push_back(
          {CrossTargetRecord::getCross(p), CrossTargetRecord::getTarget(p),
           CrossTargetRecord::getOrdinal(p),
           CrossTargetRecord::getTupleBitOffset(p),
           CrossTargetRecord::getTupleBitWidth(p),
           static_cast<FunctionalExpressionResultKind>(
               CrossTargetRecord::getTupleResultKind(p)),
           static_cast<CoverageSignedness>(
               CrossTargetRecord::getTupleSignedness(p)),
           CrossTargetRecord::getTupleFlags(p)});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::CrossBins, [&](const auto &, uint64_t,
                                           const uint8_t *p) {
      result.crossBins.push_back(
          {CrossBinRecord::getBin(p), CrossBinRecord::getCross(p),
           CrossBinRecord::getRootSelector(p), CrossBinRecord::getFlags(p)});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::CrossSelectorNodes, [&](const auto &, uint64_t,
                                                    const uint8_t *p) {
      result.crossSelectorNodes.push_back(
          {CrossSelectorNodeRecord::getId(p),
           CrossSelectorNodeRecord::getCross(p),
           CrossSelectorNodeRecord::getTarget(p),
           CrossSelectorNodeRecord::getBin(p),
           CrossSelectorNodeRecord::getValueSet(p),
           CrossSelectorNodeRecord::getWithExpression(p),
           CrossSelectorNodeRecord::getConstructionExpression(p),
           CrossSelectorNodeRecord::getTupleSet(p),
           CrossSelectorNodeRecord::getMatchesExpression(p),
           CrossSelectorNodeRecord::getFirstOperand(p),
           CrossSelectorNodeRecord::getOperandCount(p),
           static_cast<CrossSelectorKind>(CrossSelectorNodeRecord::getKind(p)),
           CrossSelectorNodeRecord::getOrdinal(p),
           CrossSelectorNodeRecord::getFlags(p),
           static_cast<CrossMatchesPolicy>(
               CrossSelectorNodeRecord::getMatchesPolicy(p)),
           CrossSelectorNodeRecord::getMatchesCount(p),
           CrossSelectorNodeRecord::getPredicateRoot(p)});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::CrossPredicateNodes,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.crossPredicateNodes.push_back(
                     {CrossPredicateNodeRecord::getId(p),
                      CrossPredicateNodeRecord::getSelector(p),
                      CrossPredicateNodeRecord::getFirstOperand(p),
                      CrossPredicateNodeRecord::getOperandCount(p),
                      CrossPredicateNodeRecord::getExpression(p),
                      CrossPredicateNodeRecord::getTarget(p),
                      static_cast<CrossPredicateKind>(
                          CrossPredicateNodeRecord::getKind(p)),
                      CrossPredicateNodeRecord::getBitWidth(p),
                      static_cast<CoverageSignedness>(
                          CrossPredicateNodeRecord::getSignedness(p)),
                      CrossPredicateNodeRecord::getOrdinal(p),
                      CrossPredicateNodeRecord::getFlags(p),
                      CrossPredicateNodeRecord::getElementWidth(p),
                      CrossPredicateNodeRecord::getIndexBase(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::CrossPredicateOperands,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.crossPredicateOperands.push_back(
                     CrossPredicateOperandRecord::getOperand(p));
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::CrossSelectorOperands,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.crossSelectorOperands.push_back(
                     {CrossSelectorOperandRecord::getNode(p),
                      CrossSelectorOperandRecord::getOperand(p),
                      CrossSelectorOperandRecord::getOrdinal(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::SparseCrossTupleComponents,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.sparseCrossTupleComponents.push_back(
                     SparseCrossTupleComponentRecord::getBin(p));
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalValueSets,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.functionalValueSets.push_back(
                     {FunctionalValueSetRecord::getId(p),
                      FunctionalValueSetRecord::getItem(p),
                      FunctionalValueSetRecord::getFirstAtom(p),
                      FunctionalValueSetRecord::getAtomCount(p),
                      FunctionalValueSetRecord::getBitWidth(p),
                      static_cast<FunctionalValueSetKind>(
                          FunctionalValueSetRecord::getKind(p)),
                      FunctionalValueSetRecord::getFlags(p),
                      static_cast<CoverageSignedness>(
                          FunctionalValueSetRecord::getSignedness(p)),
                      FunctionalValueSetRecord::getSetExpression(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalValueAtoms,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.functionalValueAtoms.push_back(
                     {FunctionalValueAtomRecord::getValueSet(p),
                      FunctionalValueAtomRecord::getRealLowBits(p),
                      FunctionalValueAtomRecord::getRealHighBits(p),
                      FunctionalValueAtomRecord::getFirstLimb(p),
                      FunctionalValueAtomRecord::getLimbCount(p),
                      FunctionalValueAtomRecord::getOrdinal(p),
                      static_cast<FunctionalValueAtomKind>(
                          FunctionalValueAtomRecord::getKind(p)),
                      FunctionalValueAtomRecord::getFlags(p),
                      FunctionalValueAtomRecord::getLowerExpression(p),
                      FunctionalValueAtomRecord::getUpperExpression(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalValueLimbs,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.functionalValueLimbs.push_back(
                     {FunctionalValueLimbRecord::getValueSet(p),
                      FunctionalValueLimbRecord::getAtomOrdinal(p),
                      FunctionalValueLimbRecord::getOrdinal(p),
                      FunctionalValueLimbRecord::getLowAval(p),
                      FunctionalValueLimbRecord::getLowBval(p),
                      FunctionalValueLimbRecord::getHighAval(p),
                      FunctionalValueLimbRecord::getHighBval(p),
                      FunctionalValueLimbRecord::getWildcardMask(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalExpressions, [&](const auto &, uint64_t,
                                                       const uint8_t *p) {
      FunctionalExpression v;
      v.id = FunctionalExpressionRecord::getId(p);
      v.owner = FunctionalExpressionRecord::getOwner(p);
      v.ownerKind = static_cast<FunctionalExpressionOwnerKind>(
          FunctionalExpressionRecord::getOwnerKind(p));
      v.role = static_cast<FunctionalExpressionRole>(
          FunctionalExpressionRecord::getRole(p));
      v.resultKind = static_cast<FunctionalExpressionResultKind>(
          FunctionalExpressionRecord::getResultKind(p));
      v.flags = FunctionalExpressionRecord::getFlags(p);
      std::copy(FunctionalExpressionRecord::getSemanticDigest(p),
                FunctionalExpressionRecord::getSemanticDigest(p) +
                    v.semanticDigest.size(),
                v.semanticDigest.begin());
      v.bitWidth = FunctionalExpressionRecord::getBitWidth(p);
      v.signedness = static_cast<CoverageSignedness>(
          FunctionalExpressionRecord::getSignedness(p));
      v.ownerOrdinal = FunctionalExpressionRecord::getOwnerOrdinal(p);
      v.ownerSubordinal = FunctionalExpressionRecord::getOwnerSubordinal(p);
      v.evaluationPhase = static_cast<FunctionalExpressionEvaluationPhase>(
          FunctionalExpressionRecord::getEvaluationPhase(p));
      v.resultOrdinal = FunctionalExpressionRecord::getResultOrdinal(p);
      result.functionalExpressions.push_back(v);
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalFormals,
               [&](const auto &e, uint64_t i, const uint8_t *p) {
                 const auto *name = str(FunctionalFormalRecord::getName(p), e,
                                        i, FunctionalFormalRecord::NameName);
                 if (!name)
                   return Status::InvalidReference;
                 result.functionalFormals.push_back(
                     {FunctionalFormalRecord::getId(p),
                      FunctionalFormalRecord::getType(p), *name,
                      static_cast<FunctionalFormalKind>(
                          FunctionalFormalRecord::getKind(p)),
                      static_cast<FunctionalFormalDirection>(
                          FunctionalFormalRecord::getDirection(p)),
                      static_cast<FunctionalExpressionResultKind>(
                          FunctionalFormalRecord::getResultKind(p)),
                      FunctionalFormalRecord::getFlags(p),
                      FunctionalFormalRecord::getBitWidth(p),
                      static_cast<CoverageSignedness>(
                          FunctionalFormalRecord::getSignedness(p)),
                      FunctionalFormalRecord::getOrdinal(p),
                      FunctionalFormalRecord::getDefaultExpression(p),
                      FunctionalFormalRecord::getValueType(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalContainerTypes,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.functionalContainerTypes.push_back(
                     {FunctionalContainerTypeRecord::getId(p),
                      static_cast<FunctionalContainerKind>(
                          FunctionalContainerTypeRecord::getKind(p)),
                      static_cast<FunctionalContainerKeyKind>(
                          FunctionalContainerTypeRecord::getKeyKind(p)),
                      FunctionalContainerTypeRecord::getElementType(p),
                      FunctionalContainerTypeRecord::getKeyWidth(p),
                      FunctionalContainerTypeRecord::getBound(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalAggregateTypes,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.functionalAggregateTypes.push_back(
                     {FunctionalAggregateTypeRecord::getId(p),
                      FunctionalAggregateTypeRecord::getElementType(p),
                      FunctionalAggregateTypeRecord::getValueSize(p),
                      FunctionalAggregateTypeRecord::getAlignment(p),
                      FunctionalAggregateTypeRecord::getBitWidth(p),
                      FunctionalAggregateTypeRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalClassTypes,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.functionalClassTypes.push_back(
                     {FunctionalClassTypeRecord::getId(p),
                      FunctionalClassTypeRecord::getClassType(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(
        SectionKind::FunctionalVirtualInterfaceTypes,
        [&](const auto &, uint64_t, const uint8_t *p) {
          result.functionalVirtualInterfaceTypes.push_back(
              {FunctionalVirtualInterfaceTypeRecord::getId(p),
               FunctionalVirtualInterfaceTypeRecord::getInterfaceType(p)});
          return Status::Ok;
        });
    if (st != Status::Ok)
      return st;
    st = fixed(
        SectionKind::FunctionalVirtualInterfaceScopes,
        [&](const auto &, uint64_t, const uint8_t *p) {
          result.functionalVirtualInterfaceScopes.push_back(
              {FunctionalVirtualInterfaceScopeRecord::getId(p),
               FunctionalVirtualInterfaceScopeRecord::getInterfaceType(p)});
          return Status::Ok;
        });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::Scopes, [&](const auto &e, uint64_t i,
                                        const uint8_t *p) {
      const auto *s = str(ScopeRecord::getName(p), e, i, ScopeRecord::NameName);
      const auto *definition =
          str(ScopeRecord::getDefinition(p), e, i, ScopeRecord::DefinitionName);
      if (!s || !definition)
        return Status::InvalidReference;
      result.scopes.push_back({ScopeRecord::getId(p), ScopeRecord::getParent(p),
                               *s, ScopeRecord::getKind(p), *definition});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::LinePoints, [&](const auto &e, uint64_t i,
                                            const uint8_t *p) {
      const auto *macro = str(LinePointRecord::getMacroName(p), e, i,
                              LinePointRecord::MacroNameName);
      if (!macro)
        return Status::InvalidReference;
      result.linePoints.push_back(
          {LinePointRecord::getId(p), LinePointRecord::getFile(p),
           LinePointRecord::getEndFile(p), LinePointRecord::getScope(p), *macro,
           LinePointRecord::getLine(p), LinePointRecord::getColumn(p),
           LinePointRecord::getEndLine(p), LinePointRecord::getEndColumn(p),
           LinePointRecord::getSemanticPhase(p), LinePointRecord::getFlags(p)});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::AssertionPoints, [&](const auto &e, uint64_t i,
                                                 const uint8_t *p) {
      const auto *name = str(AssertionPointRecord::getName(p), e, i,
                             AssertionPointRecord::NameName);
      if (!name)
        return Status::InvalidReference;
      result.assertionPoints.push_back(
          {AssertionPointRecord::getId(p), AssertionPointRecord::getScope(p),
           AssertionPointRecord::getFile(p), *name,
           static_cast<AssertionKind>(AssertionPointRecord::getKind(p)),
           AssertionPointRecord::getLine(p), AssertionPointRecord::getColumn(p),
           AssertionPointRecord::getEndLine(p),
           AssertionPointRecord::getEndColumn(p),
           AssertionPointRecord::getFlags(p)});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FSMStates, [&](const auto &e, uint64_t i,
                                           const uint8_t *p) {
      const auto *machine = str(FSMStateRecord::getMachineName(p), e, i,
                                FSMStateRecord::MachineNameName);
      const auto *name =
          str(FSMStateRecord::getName(p), e, i, FSMStateRecord::NameName);
      if (!machine || !name)
        return Status::InvalidReference;
      result.fsmStates.push_back(
          {FSMStateRecord::getId(p), FSMStateRecord::getScope(p),
           FSMStateRecord::getFile(p), FSMStateRecord::getMachine(p),
           FSMStateRecord::getValue(p), *machine, *name,
           FSMStateRecord::getWidth(p), FSMStateRecord::getLine(p),
           FSMStateRecord::getColumn(p), FSMStateRecord::getFlags(p)});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ToggleObjects, [&](const auto &e, uint64_t i,
                                               const uint8_t *p) {
      const auto *s = str(ToggleObjectRecord::getName(p), e, i,
                          ToggleObjectRecord::NameName);
      if (!s)
        return Status::InvalidReference;
      result.toggleObjects.push_back(
          {ToggleObjectRecord::getId(p), ToggleObjectRecord::getScope(p),
           ToggleObjectRecord::getFile(p), *s,
           ToggleObjectRecord::getTypeRoot(p),
           ToggleObjectRecord::getBitWidth(p), ToggleObjectRecord::getLine(p),
           ToggleObjectRecord::getColumn(p), ToggleObjectRecord::getEndLine(p),
           ToggleObjectRecord::getEndColumn(p),
           ToggleObjectRecord::getFlags(p)});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ToggleTypeDimensions, [&](const auto &e, uint64_t i,
                                                      const uint8_t *p) {
      const auto *name = str(ToggleDimensionRecord::getName(p), e, i,
                             ToggleDimensionRecord::NameName);
      if (!name)
        return Status::InvalidReference;
      result.toggleDimensions.push_back(
          {ToggleDimensionRecord::getObject(p),
           ToggleDimensionRecord::getParent(p),
           static_cast<ToggleDimensionKind>(ToggleDimensionRecord::getKind(p)),
           ToggleDimensionRecord::getFirstChild(p),
           ToggleDimensionRecord::getChildCount(p),
           ToggleDimensionRecord::getLeft(p),
           ToggleDimensionRecord::getRight(p),
           ToggleDimensionRecord::getBitOffset(p),
           ToggleDimensionRecord::getBitWidth(p), *name,
           ToggleDimensionRecord::getFlags(p)});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalTypes, [&](const auto &e, uint64_t i,
                                                 const uint8_t *p) {
      const auto *s = str(FunctionalTypeRecord::getName(p), e, i,
                          FunctionalTypeRecord::NameName);
      const auto *hierarchy = str(FunctionalTypeRecord::getHierarchy(p), e, i,
                                  FunctionalTypeRecord::HierarchyName);
      if (!s || !hierarchy)
        return Status::InvalidReference;
      result.functionalTypes.push_back(
          {FunctionalTypeRecord::getId(p), FunctionalTypeRecord::getScope(p),
           *s, FunctionalTypeRecord::getBase(p),
           FunctionalTypeRecord::getLanguageVersion(p), *hierarchy});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    for (auto &type : result.functionalTypes) {
      if (type.base > result.functionalTypes.size())
        return Status::InvalidReference;
      if (type.base)
        type.base = result.functionalTypes[type.base - 1].id;
    }
    st = fixed(SectionKind::FunctionalItems, [&](const auto &e, uint64_t i,
                                                 const uint8_t *p) {
      const auto *s = str(FunctionalItemRecord::getName(p), e, i,
                          FunctionalItemRecord::NameName);
      const auto *hierarchy = str(FunctionalItemRecord::getHierarchy(p), e, i,
                                  FunctionalItemRecord::HierarchyName);
      if (!s || !hierarchy)
        return Status::InvalidReference;
      result.functionalItems.push_back(
          {FunctionalItemRecord::getId(p), FunctionalItemRecord::getType(p), *s,
           static_cast<FunctionalItemKind>(FunctionalItemRecord::getKind(p)),
           FunctionalItemRecord::getFlags(p), FunctionalItemRecord::getGoal(p),
           FunctionalItemRecord::getWeight(p),
           FunctionalItemRecord::getOrdinal(p), *hierarchy});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::FunctionalBins, [&](const auto &e, uint64_t i,
                                                const uint8_t *p) {
      const auto *s = str(FunctionalBinRecord::getName(p), e, i,
                          FunctionalBinRecord::NameName);
      const auto *hierarchy = str(FunctionalBinRecord::getHierarchy(p), e, i,
                                  FunctionalBinRecord::HierarchyName);
      if (!s || !hierarchy)
        return Status::InvalidReference;
      result.functionalBins.push_back(
          {FunctionalBinRecord::getId(p), FunctionalBinRecord::getItem(p), *s,
           static_cast<FunctionalBinKind>(FunctionalBinRecord::getKind(p)),
           FunctionalBinRecord::getFlags(p), FunctionalBinRecord::getAtLeast(p),
           FunctionalBinRecord::getOrdinal(p), *hierarchy});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::TransitionPrograms,
               [&](const auto &, uint64_t, const uint8_t *p) {
                 result.transitionPrograms.push_back(
                     {TransitionProgramRecord::getBin(p),
                      TransitionProgramRecord::getItem(p),
                      TransitionProgramRecord::getFirstAlternative(p),
                      TransitionProgramRecord::getAlternativeCount(p),
                      TransitionProgramRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::CrossPlans, [&](const auto &, uint64_t,
                                            const uint8_t *p) {
      result.crossPlans.push_back(
          {CrossPlanRecord::getItem(p), CrossPlanRecord::getFirstTarget(p),
           CrossPlanRecord::getTargetCount(p), CrossPlanRecord::getFirstBin(p),
           CrossPlanRecord::getBinCount(p),
           static_cast<CrossRetainAutoPolicy>(
               CrossPlanRecord::getRetainAutoPolicy(p)),
           CrossPlanRecord::getFlags(p), CrossPlanRecord::getIffExpression(p),
           CrossPlanRecord::getTupleElementType(p),
           CrossPlanRecord::getTupleProvenanceSpan(p),
           CrossPlanRecord::getTupleFlags(p)});
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::Exclusions,
               [&](const auto &e, uint64_t i, const uint8_t *p) {
                 uint32_t m = ExclusionRecord::getMetric(p);
                 const auto *s = str(ExclusionRecord::getReason(p), e, i,
                                     ExclusionRecord::ReasonName);
                 if (!s)
                   return Status::InvalidReference;
                 result.exclusions.push_back({ExclusionRecord::getEntity(p),
                                              static_cast<MetricKind>(m), *s,
                                              ExclusionRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    IndexMap<UUID, uint32_t> expectedTagCounts;
    st = fixed(
        SectionKind::Runs, [&](const auto &e, uint64_t i, const uint8_t *p) {
          const auto *s = str(RunRecord::getName(p), e, i, RunRecord::NameName);
          if (!s)
            return Status::InvalidReference;
          Run v;
          std::copy(RunRecord::getUUID(p),
                    RunRecord::getUUID(p) + v.uuid.size(), v.uuid.begin());
          v.name = *s;
          v.status = RunRecord::getStatus(p);
          v.simulationTime = RunRecord::getSimulationTime(p);
          v.timestamp = RunRecord::getTimestamp(p);
          v.seed = RunRecord::getSeed(p);
          expectedTagCounts.emplace(v.uuid, RunRecord::getTagCount(p));
          v.flags = RunRecord::getFlags(p);
          result.runs.push_back(std::move(v));
          return Status::Ok;
        });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedCovergroupInstances,
               [&](const auto &e, uint64_t i, const uint8_t *p) {
                 const auto *s = str(ResolvedInstanceRecord::getName(p), e, i,
                                     ResolvedInstanceRecord::NameName);
                 if (!s)
                   return Status::InvalidReference;
                 ResolvedInstance v;
                 std::copy(ResolvedInstanceRecord::getRun(p),
                           ResolvedInstanceRecord::getRun(p) + v.run.size(),
                           v.run.begin());
                 v.type = ResolvedInstanceRecord::getType(p);
                 v.id = ResolvedInstanceRecord::getId(p);
                 v.name = *s;
                 v.flags = ResolvedInstanceRecord::getFlags(p);
                 std::copy(ResolvedInstanceRecord::getConfiguration(p),
                           ResolvedInstanceRecord::getConfiguration(p) +
                               v.configuration.size(),
                           v.configuration.begin());
                 result.resolvedInstances.push_back(std::move(v));
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::ResolvedInstanceOptions, [&](const auto &e,
                                                         uint64_t i,
                                                         const uint8_t *p) {
      const auto *s = str(ResolvedInstanceOptionRecord::getStringValue(p), e, i,
                          ResolvedInstanceOptionRecord::StringValueName);
      if (!s)
        return Status::InvalidReference;
      ResolvedInstanceOption v;
      std::copy(ResolvedInstanceOptionRecord::getRun(p),
                ResolvedInstanceOptionRecord::getRun(p) + v.run.size(),
                v.run.begin());
      v.instance = ResolvedInstanceOptionRecord::getInstance(p);
      v.owner = ResolvedInstanceOptionRecord::getOwner(p);
      v.ownerKind = static_cast<FunctionalConfigurationOptionOwnerKind>(
          ResolvedInstanceOptionRecord::getOwnerKind(p));
      v.option = static_cast<FunctionalConfigurationOptionKind>(
          ResolvedInstanceOptionRecord::getOption(p));
      v.valueKind = static_cast<FunctionalConfigurationValueKind>(
          ResolvedInstanceOptionRecord::getValueKind(p));
      v.stringValue = *s;
      v.value = ResolvedInstanceOptionRecord::getValue(p);
      v.flags = ResolvedInstanceOptionRecord::getFlags(p);
      result.resolvedInstanceOptions.push_back(std::move(v));
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::Counters, [&](const auto &e, uint64_t i,
                                          const uint8_t *p) {
      uint32_t m = CounterRecord::getMetric(p);
      Counter v;
      std::copy(CounterRecord::getRun(p),
                CounterRecord::getRun(p) + v.run.size(), v.run.begin());
      v.entity = CounterRecord::getEntity(p);
      v.instance = CounterRecord::getInstance(p);
      v.value = CounterRecord::getValue(p);
      v.metric = static_cast<MetricKind>(m);
      v.subindex = CounterRecord::getSubindex(p);
      v.flags = CounterRecord::getFlags(p);
      result.counters.push_back(v);
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st = fixed(SectionKind::SparseCrossTuples, [&](const auto &, uint64_t,
                                                   const uint8_t *p) {
      SparseCrossTuple v;
      std::copy(SparseCrossTupleRecord::getRun(p),
                SparseCrossTupleRecord::getRun(p) + v.run.size(),
                v.run.begin());
      v.instance = SparseCrossTupleRecord::getInstance(p);
      v.cross = SparseCrossTupleRecord::getCross(p);
      v.firstComponent = SparseCrossTupleRecord::getFirstComponent(p);
      v.componentCount = SparseCrossTupleRecord::getComponentCount(p);
      v.hits = SparseCrossTupleRecord::getHits(p);
      v.flags = SparseCrossTupleRecord::getFlags(p);
      result.sparseCrossTuples.push_back(v);
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    st =
        fixed(SectionKind::IllegalBinDiagnostics, [&](const auto &e, uint64_t i,
                                                      const uint8_t *p) {
          const auto *s = str(IllegalBinDiagnosticRecord::getMessage(p), e, i,
                              IllegalBinDiagnosticRecord::MessageName);
          if (!s)
            return Status::InvalidReference;
          IllegalBinDiagnostic v;
          std::copy(IllegalBinDiagnosticRecord::getRun(p),
                    IllegalBinDiagnosticRecord::getRun(p) + v.run.size(),
                    v.run.begin());
          v.bin = IllegalBinDiagnosticRecord::getBin(p);
          v.instance = IllegalBinDiagnosticRecord::getInstance(p);
          v.simulationTime = IllegalBinDiagnosticRecord::getSimulationTime(p);
          v.count = IllegalBinDiagnosticRecord::getCount(p);
          v.message = *s;
          v.flags = IllegalBinDiagnosticRecord::getFlags(p);
          result.illegalBinDiagnostics.push_back(std::move(v));
          return Status::Ok;
        });
    if (st != Status::Ok)
      return st;
    bool sawProducer = false;
    std::optional<std::pair<UUID, std::string>> previousMetadataKey;
    IndexMap<UUID, size_t> runPositions;
    for (size_t index = 0; index != result.runs.size(); ++index)
      runPositions.emplace(result.runs[index].uuid, index);
    st = fixed(SectionKind::UserMetadata, [&](const auto &e, uint64_t i,
                                              const uint8_t *p) {
      UUID run;
      std::copy(UserMetadataRecord::getRun(p),
                UserMetadataRecord::getRun(p) + run.size(), run.begin());
      const auto *k = str(UserMetadataRecord::getKey(p), e, i,
                          UserMetadataRecord::KeyName),
                 *v = str(UserMetadataRecord::getValue(p), e, i,
                          UserMetadataRecord::ValueName);
      if (!k || !v)
        return Status::InvalidReference;
      std::pair<UUID, std::string> physicalKey{run, *k};
      if (previousMetadataKey && !(*previousMetadataKey < physicalKey))
        return fail(Status::UnsortedOrDuplicate, e.offset + i * 24, e.kind, i,
                    "run_key");
      previousMetadataKey = std::move(physicalKey);
      UUID zero{};
      if (run == zero && k->empty()) {
        if (sawProducer)
          return fail(Status::UnsortedOrDuplicate, e.offset + i * 24, e.kind, i,
                      "producer");
        sawProducer = true;
        result.producer = *v;
        return Status::Ok;
      }
      auto found = runPositions.find(run);
      if (found == runPositions.end())
        return fail(Status::InvalidReference, e.offset + i * 24, e.kind, i,
                    "run");
      result.runs[found->second].tags.emplace_back(*k, *v);
      return Status::Ok;
    });
    if (st != Status::Ok)
      return st;
    if (!sawProducer)
      return fail(Status::MissingSection, 0, SectionKind::UserMetadata,
                  NoRecord, "producer");
    for (const Run &run : result.runs) {
      auto expected = expectedTagCounts.find(run.uuid);
      if (expected == expectedTagCounts.end() ||
          expected->second != run.tags.size())
        return fail(Status::BadCount, 0, SectionKind::Runs, NoRecord,
                    "tag_count");
    }
    st = fixed(SectionKind::FunctionalSourceRanges,
               [&](const auto &e, uint64_t i, const uint8_t *p) {
                 uint32_t role = FunctionalSourceRangeRecord::getRole(p);
                 const auto *macro =
                     str(FunctionalSourceRangeRecord::getMacroName(p), e, i,
                         FunctionalSourceRangeRecord::MacroNameName);
                 if (!macro)
                   return Status::InvalidReference;
                 result.functionalSourceRanges.push_back(
                     {FunctionalSourceRangeRecord::getBin(p),
                      static_cast<FunctionalSourceRole>(role),
                      FunctionalSourceRangeRecord::getOrdinal(p),
                      FunctionalSourceRangeRecord::getFile(p),
                      FunctionalSourceRangeRecord::getEndFile(p), *macro,
                      FunctionalSourceRangeRecord::getLine(p),
                      FunctionalSourceRangeRecord::getColumn(p),
                      FunctionalSourceRangeRecord::getEndLine(p),
                      FunctionalSourceRangeRecord::getEndColumn(p),
                      FunctionalSourceRangeRecord::getFlags(p)});
                 return Status::Ok;
               });
    if (st != Status::Ok)
      return st;
    st = validate(result, diagnostic);
    if (st != Status::Ok)
      return st;
    output = std::move(result);
    if (diagnostic)
      *diagnostic = {};
    return Status::Ok;
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  } catch (const std::bad_alloc &) {
    return fail(Status::OutOfMemory, 0, SectionKind::Strings, NoRecord,
                "allocation");
  }
#endif
}

static Status discardTestDetailInPlace(Database &destination,
                                       Diagnostic *diagnostic) {
  if (destination.runs.empty())
    return Status::Ok;
  Run aggregate;
  aggregate.name = "aggregate";
  SHA256 h;
  std::vector<UUID> aggregateRunIDs;
  aggregateRunIDs.reserve(destination.runs.size());
  for (const auto &r : destination.runs) {
    aggregateRunIDs.push_back(r.uuid);
    aggregate.flags |= r.flags & RunContainsCoverageMask;
  }
  sortByKey(aggregateRunIDs.begin(), aggregateRunIDs.end(),
            [](const auto &value) { return value; });
  for (const UUID &uuid : aggregateRunIDs)
    h.update(uuid.data(), uuid.size());
  Digest d = h.finish();
  std::copy(d.begin(), d.begin() + 16, aggregate.uuid.begin());
  if (isNil(aggregate.uuid))
    aggregate.uuid.back() = 1;
  sortByKey(destination.resolvedInstances.begin(),
            destination.resolvedInstances.end(),
            [](const auto &left) { return std::tie(left.run, left.id); });
  IndexMap<std::tuple<uint64_t, std::string, Digest>, uint64_t> namedInstances;
  IndexMap<std::pair<UUID, uint64_t>, uint64_t> remappedInstances;
  uint64_t nextInstanceID = 1;
  std::vector<ResolvedInstance> aggregateInstances;
  for (auto instance : destination.resolvedInstances) {
    const auto oldKey = std::make_pair(instance.run, instance.id);
    uint64_t aggregateID = 0;
    instance.run = aggregate.uuid;
    if (!instance.name.empty() &&
        !(instance.flags & ResolvedInstanceGeneratedName)) {
      auto key =
          std::make_tuple(instance.type, instance.name, instance.configuration);
      auto [position, inserted] =
          namedInstances.emplace(std::move(key), nextInstanceID);
      if (!inserted) {
        aggregateID = position->second;
        remappedInstances.emplace(oldKey, aggregateID);
        continue;
      }
    }
    aggregateID = nextInstanceID++;
    instance.id = aggregateID;
    aggregateInstances.push_back(std::move(instance));
    remappedInstances.emplace(oldKey, aggregateID);
  }
  destination.resolvedInstances = std::move(aggregateInstances);

  IndexMap<std::tuple<uint64_t, FunctionalConfigurationOptionOwnerKind,
                      uint64_t, FunctionalConfigurationOptionKind>,
           ResolvedInstanceOption>
      aggregateOptions;
  for (auto option : destination.resolvedInstanceOptions) {
    // Final distribution-policy edits describe a particular run, not an
    // aggregate execution. Keep the captured configuration policies below;
    // discarding run detail must not invent a final value by taking their max.
    if (!option.instance &&
        option.option == FunctionalConfigurationOptionKind::DistributeFirst)
      continue;
    if (option.instance) {
      auto remapped = remappedInstances.find({option.run, option.instance});
      if (remapped == remappedInstances.end()) {
        setDiagnostic(diagnostic, Status::InvalidReference, 0,
                      SectionKind::ResolvedInstanceOptions, NoRecord,
                      "instance");
        return Status::InvalidReference;
      }
      option.instance = remapped->second;
    }
    option.run = aggregate.uuid;
    auto key = std::make_tuple(option.instance, option.ownerKind, option.owner,
                               option.option);
    auto [position, inserted] = aggregateOptions.try_emplace(key, option);
    if (!inserted) {
      if (option.valueKind == FunctionalConfigurationValueKind::String)
        position->second.stringValue =
            std::max(position->second.stringValue, option.stringValue);
      else
        position->second.value = std::max(position->second.value, option.value);
    }
  }
  destination.resolvedInstanceOptions.clear();
  for (auto &[key, option] : aggregateOptions) {
    (void)key;
    destination.resolvedInstanceOptions.push_back(std::move(option));
  }

  IndexMap<std::tuple<uint32_t, uint64_t, uint64_t, uint32_t>, Counter> sums;
  for (auto counter : destination.counters) {
    if (counter.metric == MetricKind::Functional) {
      auto instance = remappedInstances.find({counter.run, counter.instance});
      if (instance == remappedInstances.end()) {
        setDiagnostic(diagnostic, Status::InvalidReference, 0,
                      SectionKind::Counters, NoRecord, "instance");
        return Status::InvalidReference;
      }
      counter.instance = instance->second;
    }
    auto key =
        std::make_tuple(static_cast<uint32_t>(counter.metric), counter.entity,
                        counter.instance, counter.subindex);
    auto [position, inserted] = sums.try_emplace(key, counter);
    Counter &value = position->second;
    value.run = aggregate.uuid;
    if (!inserted) {
      value.flags |= counter.flags;
      if (UINT64_MAX - value.value < counter.value) {
        value.value = UINT64_MAX;
        value.flags |= 1;
      } else
        value.value += counter.value;
    }
  }
  destination.runs = {aggregate};
  destination.counters.clear();
  for (auto &entry : sums)
    destination.counters.push_back(entry.second);

  IndexMap<std::tuple<uint64_t, uint64_t, std::vector<uint64_t>>,
           SparseCrossTuple>
      sparseSums;
  for (const auto &tuple : destination.sparseCrossTuples) {
    auto instance = remappedInstances.find({tuple.run, tuple.instance});
    if (instance == remappedInstances.end())
      return Status::InvalidReference;
    std::vector<uint64_t> components(
        destination.sparseCrossTupleComponents.begin() + tuple.firstComponent,
        destination.sparseCrossTupleComponents.begin() + tuple.firstComponent +
            tuple.componentCount);
    auto key = std::make_tuple(instance->second, tuple.cross, components);
    auto [position, inserted] = sparseSums.try_emplace(key, tuple);
    auto &value = position->second;
    value.run = aggregate.uuid;
    value.instance = instance->second;
    if (!inserted) {
      value.flags |= tuple.flags;
      if (UINT64_MAX - value.hits < tuple.hits) {
        value.hits = UINT64_MAX;
        value.flags |= SparseCrossTupleOverflow;
      } else
        value.hits += tuple.hits;
    }
  }
  destination.sparseCrossTuples.clear();
  destination.sparseCrossTupleComponents.clear();
  for (auto &[key, tuple] : sparseSums) {
    const auto &components = std::get<2>(key);
    tuple.firstComponent = destination.sparseCrossTupleComponents.size();
    destination.sparseCrossTuples.push_back(tuple);
    destination.sparseCrossTupleComponents.insert(
        destination.sparseCrossTupleComponents.end(), components.begin(),
        components.end());
  }

  IndexMap<std::tuple<uint64_t, uint64_t, uint64_t>, IllegalBinDiagnostic>
      illegalSums;
  for (auto diagnosticValue : destination.illegalBinDiagnostics) {
    auto instance =
        remappedInstances.find({diagnosticValue.run, diagnosticValue.instance});
    if (instance == remappedInstances.end())
      return Status::InvalidReference;
    diagnosticValue.run = aggregate.uuid;
    diagnosticValue.instance = instance->second;
    auto key = std::make_tuple(diagnosticValue.instance, diagnosticValue.bin,
                               diagnosticValue.simulationTime);
    auto [position, inserted] = illegalSums.try_emplace(key, diagnosticValue);
    auto &value = position->second;
    if (!inserted) {
      if (value.message != diagnosticValue.message)
        return Status::SchemaMismatch;
      value.flags |= diagnosticValue.flags;
      if (UINT64_MAX - value.count < diagnosticValue.count) {
        value.count = UINT64_MAX;
        value.flags |= IllegalBinDiagnosticOverflow;
      } else
        value.count += diagnosticValue.count;
    }
  }
  destination.illegalBinDiagnostics.clear();
  for (auto &entry : illegalSums)
    destination.illegalBinDiagnostics.push_back(std::move(entry.second));
  return Status::Ok;
}

static Status mergeInPlace(Database &destination, const Database &source,
                           bool discard, Diagnostic *diagnostic) {
  Status status = validate(destination, diagnostic);
  if (status != Status::Ok)
    return status;
  status = validate(source, diagnostic);
  if (status != Status::Ok)
    return status;
  Digest a = computeSchemaFingerprint(destination),
         b = computeSchemaFingerprint(source);
  if (a != b) {
    setDiagnostic(diagnostic, Status::SchemaMismatch, 0, SectionKind::Strings,
                  NoRecord, "schema_fingerprint");
    return Status::SchemaMismatch;
  }
  IndexSet<UUID> existingRuns;
  for (const auto &run : destination.runs)
    existingRuns.insert(run.uuid);
  for (const auto &r : source.runs) {
    if (!existingRuns.count(r.uuid))
      continue;
    setDiagnostic(diagnostic, Status::DuplicateRun, 0, SectionKind::Runs,
                  NoRecord, "uuid", formatUUID(r.uuid));
    return Status::DuplicateRun;
  }

  using ConfigurationKey = std::pair<uint64_t, Digest>;
  Database existingConfigurationData = destination;
  const ConfigurationIndex existingIndex(existingConfigurationData);
  const ConfigurationIndex sourceIndex(source);
  IndexMap<ConfigurationKey, const Database *> configurationSources;
  for (const auto &configuration :
       existingConfigurationData.functionalConfigurations)
    configurationSources.emplace(
        ConfigurationKey{configuration.type, configuration.configuration},
        &existingConfigurationData);
  for (const auto &configuration : source.functionalConfigurations) {
    ConfigurationKey key{configuration.type, configuration.configuration};
    auto [found, inserted] = configurationSources.emplace(key, &source);
    if (!inserted &&
        computeConfigurationBundleDigest(existingConfigurationData,
                                         existingIndex, key.first, key.second,
                                         /*includeResolvedIDs=*/false) !=
            computeConfigurationBundleDigest(source, sourceIndex, key.first,
                                             key.second,
                                             /*includeResolvedIDs=*/false)) {
      setDiagnostic(diagnostic, Status::SchemaMismatch, 0,
                    SectionKind::FunctionalConfigurations, NoRecord,
                    "configuration", "conflicting resolved bundle");
      return Status::SchemaMismatch;
    }
    if (!inserted &&
        computeConfigurationBundleDigest(source, sourceIndex, key.first,
                                         key.second,
                                         /*includeResolvedIDs=*/true) <
            computeConfigurationBundleDigest(
                existingConfigurationData, existingIndex, key.first, key.second,
                /*includeResolvedIDs=*/true))
      found->second = &source;
  }
  destination.functionalConfigurations.clear();
  destination.functionalConfigurationOptions.clear();
  destination.resolvedFunctionalItems.clear();
  destination.resolvedFunctionalBins.clear();
  destination.resolvedFunctionalValueSets.clear();
  destination.resolvedFunctionalValueAtoms.clear();
  destination.resolvedFunctionalValueLimbs.clear();
  destination.resolvedFunctionalBinPlans.clear();
  destination.resolvedFunctionalBinGroups.clear();
  destination.resolvedTransitionAlternatives.clear();
  destination.resolvedTransitionExpansionGroups.clear();
  destination.resolvedTransitionSteps.clear();
  destination.resolvedCrossPlans.clear();
  destination.resolvedCrossAutomaticBinCountLimbs.clear();
  destination.resolvedCrossAutomaticNodes.clear();
  destination.resolvedCrossAutomaticEdges.clear();
  destination.resolvedCrossSelectorBindings.clear();
  destination.resolvedFunctionalTupleSets.clear();
  destination.resolvedFunctionalTupleSetTuples.clear();
  destination.resolvedFunctionalTupleSetComponents.clear();
  for (const auto &[key, provider] : configurationSources) {
    const auto &view = (provider == &source ? sourceIndex : existingIndex)
                           .get(key.first, key.second);
    Status status = appendConfigurationView(destination, *provider, view);
    if (status != Status::Ok)
      return status;
  }
  using ResolvedIDKey = std::tuple<uint64_t, Digest, uint64_t>;
  const auto canonicalItems =
      indexRecords(destination.resolvedFunctionalItems, [](const auto &item) {
        return std::tie(item.type, item.configuration, item.id);
      });
  const auto canonicalBins =
      indexRecords(destination.resolvedFunctionalBins, [&](const auto &bin) {
        const auto *item =
            lookupRecord(canonicalItems,
                         ResolvedIDKey{bin.type, bin.configuration, bin.item});
        return std::make_tuple(bin.type, bin.configuration, bin.templateBin,
                               item->templateItem, bin.expansionOrdinal,
                               bin.kind);
      });
  auto buildBinRemap = [&](const Database &input,
                           IndexMap<ResolvedIDKey, uint64_t> &result) {
    const auto inputItems =
        indexRecords(input.resolvedFunctionalItems, [](const auto &item) {
          return std::tie(item.type, item.configuration, item.id);
        });
    for (const auto &inputBin : input.resolvedFunctionalBins) {
      const auto *item = lookupRecord(
          inputItems,
          ResolvedIDKey{inputBin.type, inputBin.configuration, inputBin.item});
      if (!item)
        return Status::InvalidReference;
      const auto *bin = lookupRecord(
          canonicalBins,
          std::make_tuple(inputBin.type, inputBin.configuration,
                          inputBin.templateBin, item->templateItem,
                          inputBin.expansionOrdinal, inputBin.kind));
      if (!bin)
        return Status::SchemaMismatch;
      result.emplace(
          ResolvedIDKey{inputBin.type, inputBin.configuration, inputBin.id},
          bin->id);
    }
    return Status::Ok;
  };
  IndexMap<ResolvedIDKey, uint64_t> existingBinRemap;
  IndexMap<ResolvedIDKey, uint64_t> sourceBinRemap;
  if ((status = buildBinRemap(existingConfigurationData, existingBinRemap)) !=
          Status::Ok ||
      (status = buildBinRemap(source, sourceBinRemap)) != Status::Ok)
    return status;
  auto instanceKey = [](const auto &instance) {
    return std::tie(instance.run, instance.id);
  };
  const auto existingInstances =
      indexRecords(existingConfigurationData.resolvedInstances, instanceKey);
  const auto sourceInstances =
      indexRecords(source.resolvedInstances, instanceKey);
  auto remapBin =
      [&](const Database &input, const IndexMap<ResolvedIDKey, uint64_t> &remap,
          const UUID &run, uint64_t instance, uint64_t bin) -> uint64_t {
    const auto &instances =
        &input == &source ? sourceInstances : existingInstances;
    const auto *resolved =
        lookupRecord(instances, std::make_tuple(run, instance));
    if (!resolved)
      return 0;
    auto found = remap.find({resolved->type, resolved->configuration, bin});
    return found == remap.end() ? uint64_t{0} : found->second;
  };
  for (auto &counter : destination.counters)
    if (counter.metric == MetricKind::Functional) {
      counter.entity = remapBin(existingConfigurationData, existingBinRemap,
                                counter.run, counter.instance, counter.entity);
      if (!counter.entity)
        return Status::SchemaMismatch;
    }
  for (auto &illegal : destination.illegalBinDiagnostics) {
    illegal.bin = remapBin(existingConfigurationData, existingBinRemap,
                           illegal.run, illegal.instance, illegal.bin);
    if (!illegal.bin)
      return Status::SchemaMismatch;
  }
  for (const auto &tuple : destination.sparseCrossTuples)
    for (uint32_t index = 0; index != tuple.componentCount; ++index) {
      auto &component =
          destination.sparseCrossTupleComponents[tuple.firstComponent + index];
      component = remapBin(existingConfigurationData, existingBinRemap,
                           tuple.run, tuple.instance, component);
      if (!component)
        return Status::SchemaMismatch;
    }
  destination.schemaFingerprint = a;
  destination.runs.insert(destination.runs.end(), source.runs.begin(),
                          source.runs.end());
  destination.resolvedInstances.insert(destination.resolvedInstances.end(),
                                       source.resolvedInstances.begin(),
                                       source.resolvedInstances.end());
  destination.resolvedInstanceOptions.insert(
      destination.resolvedInstanceOptions.end(),
      source.resolvedInstanceOptions.begin(),
      source.resolvedInstanceOptions.end());
  for (auto counter : source.counters) {
    if (counter.metric == MetricKind::Functional) {
      counter.entity = remapBin(source, sourceBinRemap, counter.run,
                                counter.instance, counter.entity);
      if (!counter.entity)
        return Status::SchemaMismatch;
    }
    destination.counters.push_back(counter);
  }
  for (auto illegal : source.illegalBinDiagnostics) {
    illegal.bin = remapBin(source, sourceBinRemap, illegal.run,
                           illegal.instance, illegal.bin);
    if (!illegal.bin)
      return Status::SchemaMismatch;
    destination.illegalBinDiagnostics.push_back(std::move(illegal));
  }
  using SparseEntry = std::pair<SparseCrossTuple, std::vector<uint64_t>>;
  std::vector<SparseEntry> sparseEntries;
  auto collectSparse = [&](const Database &db, bool remapSource) {
    for (const auto &tuple : db.sparseCrossTuples) {
      std::vector<uint64_t> components;
      components.reserve(tuple.componentCount);
      for (uint32_t index = 0; index != tuple.componentCount; ++index) {
        uint64_t component =
            db.sparseCrossTupleComponents[tuple.firstComponent + index];
        if (remapSource)
          component = remapBin(source, sourceBinRemap, tuple.run,
                               tuple.instance, component);
        if (!component)
          return false;
        components.push_back(component);
      }
      sparseEntries.emplace_back(tuple, std::move(components));
    }
    return true;
  };
  if (!collectSparse(destination, false) || !collectSparse(source, true))
    return Status::SchemaMismatch;
  sortByKey(sparseEntries.begin(), sparseEntries.end(), [](const auto &a) {
    return std::tie(a.first.run, a.first.instance, a.first.cross, a.second);
  });
  destination.sparseCrossTuples.clear();
  destination.sparseCrossTupleComponents.clear();
  for (auto &entry : sparseEntries) {
    entry.first.firstComponent = destination.sparseCrossTupleComponents.size();
    destination.sparseCrossTuples.push_back(entry.first);
    destination.sparseCrossTupleComponents.insert(
        destination.sparseCrossTupleComponents.end(), entry.second.begin(),
        entry.second.end());
  }
  if (discard) {
    status = discardTestDetailInPlace(destination, diagnostic);
    if (status != Status::Ok)
      return status;
  }
  sortByKey(destination.runs.begin(), destination.runs.end(),
            [](const auto &left) { return left.uuid; });
  sortByKey(destination.resolvedInstances.begin(),
            destination.resolvedInstances.end(),
            [](const auto &left) { return std::tie(left.run, left.id); });
  sortByKey(destination.resolvedInstanceOptions.begin(),
            destination.resolvedInstanceOptions.end(), [](const auto &left) {
              return std::tie(left.run, left.instance, left.ownerKind,
                              left.owner, left.option);
            });
  sortByKey(destination.counters.begin(), destination.counters.end(),
            [](const auto &left) {
              return std::tie(left.run, left.metric, left.entity, left.instance,
                              left.subindex);
            });
  sortByKey(destination.illegalBinDiagnostics.begin(),
            destination.illegalBinDiagnostics.end(), [](const auto &left) {
              return std::tie(left.run, left.instance, left.bin,
                              left.simulationTime);
            });
  if (diagnostic)
    *diagnostic = {};
  return Status::Ok;
}

Status merge(Database &destination, const Database &source, bool discard,
             Diagnostic *diagnostic) {
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  try {
#endif
    Database result = destination;
    Status status = mergeInPlace(result, source, discard, diagnostic);
    if (status != Status::Ok)
      return status;
    status = validate(result, diagnostic);
    if (status != Status::Ok)
      return status;
    destination = std::move(result);
    return Status::Ok;
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  } catch (const std::bad_alloc &) {
    setDiagnostic(diagnostic, Status::OutOfMemory, 0, SectionKind::Strings,
                  NoRecord, "allocation");
    return Status::OutOfMemory;
  }
#endif
}

Status discardTestDetail(Database &database, Diagnostic *diagnostic) {
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  try {
#endif
    Database result = database;
    Status status = validate(result, diagnostic);
    if (status == Status::Ok)
      status = discardTestDetailInPlace(result, diagnostic);
    if (status != Status::Ok)
      return status;
    status = validate(result, diagnostic);
    if (status != Status::Ok)
      return status;
    database = std::move(result);
    return Status::Ok;
#if TALOS_COVERAGE_HAS_EXCEPTIONS
  } catch (const std::bad_alloc &) {
    setDiagnostic(diagnostic, Status::OutOfMemory, 0, SectionKind::Strings,
                  NoRecord, "allocation");
    return Status::OutOfMemory;
  }
#endif
}

Status readFile(const std::string &path, Database &result,
                const ParseLimits &limits, Diagnostic *diagnostic) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    setDiagnostic(diagnostic, Status::IoError, 0, SectionKind::Strings,
                  NoRecord, "open", path);
    return Status::IoError;
  }
  input.seekg(0, std::ios::end);
  auto end = input.tellg();
  if (end < 0 || static_cast<uint64_t>(end) > limits.maxImageBytes) {
    setDiagnostic(diagnostic, Status::LimitExceeded, 0, SectionKind::Strings,
                  NoRecord, "file_size", path);
    return Status::LimitExceeded;
  }
  std::vector<uint8_t> bytes(static_cast<size_t>(end));
  input.seekg(0);
  if (!bytes.empty())
    input.read(reinterpret_cast<char *>(bytes.data()), bytes.size());
  if (!input && !bytes.empty()) {
    setDiagnostic(diagnostic, Status::IoError, 0, SectionKind::Strings,
                  NoRecord, "read", path);
    return Status::IoError;
  }
  return parse(bytes.data(), bytes.size(), result, limits, diagnostic);
}

Status writeFileAtomically(const std::string &path, const Database &db,
                           Diagnostic *diagnostic) {
  static std::atomic<uint64_t> sequence{0};
  std::string temp;
  std::FILE *out = nullptr;
  for (unsigned attempt = 0; attempt != 100 && !out; ++attempt) {
    std::ostringstream name;
    name << path << ".tmp." << std::hex
         << std::chrono::high_resolution_clock::now().time_since_epoch().count()
         << '.' << reinterpret_cast<uintptr_t>(&db) << '.'
         << sequence.fetch_add(1, std::memory_order_relaxed);
    temp = name.str();
    errno = 0;
    out = std::fopen(temp.c_str(), "wbx");
    if (!out && errno != EEXIST)
      break;
  }
  if (!out) {
    setDiagnostic(diagnostic, Status::IoError, 0, SectionKind::Strings,
                  NoRecord, "open", temp);
    return Status::IoError;
  }
  auto write = [](const uint8_t *data, size_t size, void *user) {
    auto *stream = static_cast<std::FILE *>(user);
    return !size || std::fwrite(data, 1, size, stream) == size;
  };
  Status status = serialize(db, write, out, diagnostic);
  bool flushed = std::fflush(out) == 0;
  bool closed = std::fclose(out) == 0;
  closed = flushed && closed;
  if (status != Status::Ok || !closed) {
    std::remove(temp.c_str());
    if (status != Status::Ok)
      return status;
    setDiagnostic(diagnostic, Status::IoError, 0, SectionKind::Strings,
                  NoRecord, "write", temp);
    return Status::IoError;
  }
  std::string renameError;
  if (!detail::atomicReplaceFile(temp, path, renameError)) {
    std::remove(temp.c_str());
    setDiagnostic(diagnostic, Status::IoError, 0, SectionKind::Strings,
                  NoRecord, "rename", std::move(renameError));
    return Status::IoError;
  }
  return Status::Ok;
}

const char *statusName(Status s) {
  switch (s) {
  case Status::Ok:
    return "ok";
  case Status::InvalidArgument:
    return "invalid argument";
  case Status::IoError:
    return "I/O error";
  case Status::OutOfMemory:
    return "out of memory";
  case Status::LimitExceeded:
    return "limit exceeded";
  case Status::BadMagic:
    return "bad magic";
  case Status::Truncated:
    return "truncated input";
  case Status::IntegerOverflow:
    return "integer overflow";
  case Status::Misaligned:
    return "misaligned section";
  case Status::SectionOverlap:
    return "overlapping or unordered section";
  case Status::MissingSection:
    return "missing required section";
  case Status::DuplicateSection:
    return "duplicate section";
  case Status::BadRecordSize:
    return "bad record size";
  case Status::BadCount:
    return "bad count";
  case Status::InvalidEnum:
    return "invalid enum";
  case Status::InvalidUtf8:
    return "invalid UTF-8";
  case Status::InvalidReference:
    return "invalid reference";
  case Status::UnsortedOrDuplicate:
    return "unsorted or duplicate key";
  case Status::ChecksumMismatch:
    return "checksum mismatch";
  case Status::FingerprintMismatch:
    return "schema fingerprint mismatch";
  case Status::SchemaMismatch:
    return "schemas do not match";
  case Status::DuplicateRun:
    return "duplicate run UUID";
  case Status::InvalidDatabase:
    return "invalid coverage database";
  }
  return "unknown error";
}
const char *metricName(MetricKind m) {
  switch (m) {
  case MetricKind::Line:
    return "line";
  case MetricKind::Toggle:
    return "toggle";
  case MetricKind::Functional:
    return "functional";
  case MetricKind::FSM:
    return "fsm";
  case MetricKind::Assertion:
    return "assertion";
  case MetricKind::Branch:
    return "branch";
  case MetricKind::MCDC:
    return "mcdc";
  }
  return "unknown";
}
bool parseMetric(const std::string &n, MetricKind &m) {
  for (uint32_t i = 1; i <= 7; ++i) {
    auto k = static_cast<MetricKind>(i);
    if (n == metricName(k)) {
      m = k;
      return true;
    }
  }
  return false;
}
std::string formatUUID(const UUID &uuid) {
  static constexpr char hex[] = "0123456789abcdef";
  std::string out;
  out.reserve(36);
  for (size_t i = 0; i != 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10)
      out.push_back('-');
    out.push_back(hex[uuid[i] >> 4]);
    out.push_back(hex[uuid[i] & 15]);
  }
  return out;
}
bool parseUUID(const std::string &text, UUID &uuid) {
  std::string compact;
  for (char c : text)
    if (c != '-')
      compact.push_back(c);
  if (compact.size() != 32)
    return false;
  auto digit = [](char c) -> int {
    if (c >= '0' && c <= '9')
      return c - '0';
    if (c >= 'a' && c <= 'f')
      return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
      return c - 'A' + 10;
    return -1;
  };
  for (size_t i = 0; i != 16; ++i) {
    int a = digit(compact[i * 2]), b = digit(compact[i * 2 + 1]);
    if (a < 0 || b < 0)
      return false;
    uuid[i] = uint8_t(a * 16 + b);
  }
  return true;
}

} // namespace talos::coverage
