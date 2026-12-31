//===- RuntimeInternal.h - Shared native runtime internals -------*- C++
//-*-===//

#ifndef TALOS_RUNTIME_LIB_RUNTIMEINTERNAL_H
#define TALOS_RUNTIME_LIB_RUNTIMEINTERNAL_H

#include "../../lib/Coverage/CoverageIndex.h"
#include "CanonicalPlane.h"
#include "ContextMutex.h"
#include "DesignBytecodeImage.h"
#include "ExceptionSupport.h"
#include "FlatU64Table.h"
#include "GeneratedWriteRanges.h"
#include "NativeRangeSync.h"
#include "NetBitTables.h"
#include "PrivateEntries.h"
#include "StrengthFormat.h"
#include "TimedUpdateQueue.h"
#include "talos/Coverage/CoverageDatabase.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Runtime/EvalNBAQueue.h"
#include "talos/Runtime/ReadySet.h"
#include "talos/Runtime/Runtime.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#if !defined(_WIN32)
#include <fcntl.h>
#endif

// Named feature sections are an ELF optimization. Mach-O and COFF use
// different section naming rules, while WebAssembly has a single code section.
#if defined(__ELF__) && (defined(__clang__) || defined(__GNUC__)) &&           \
    !defined(__wasm__)
#define TALOS_RT_FEATURE_TEXT                                                  \
  __attribute__((noinline, cold, section(".talos.feature.text")))
#define TALOS_RT_FEATURE_HELPER __attribute__((section(".talos.feature.text")))
#define TALOS_RT_RECURSIVE_BITSTREAM_TEXT                                      \
  __attribute__((noinline, cold,                                               \
                 section(".talos.feature.recursive_bitstream.text")))
#define TALOS_RT_RECURSIVE_BITSTREAM_HELPER                                    \
  __attribute__((section(".talos.feature.recursive_bitstream.text")))

// Do not apply the explicit section attributes to closure call operators.
// GCC emits closures as COMDAT functions and, on AArch64, rejects mixing them
// with ordinary functions in the same named section. Their enclosing feature
// functions stay in the sections above; -ffunction-sections keeps an outlined
// closure independently collectible when it is not inlined.
#elif defined(__clang__) || defined(__GNUC__)
// WebAssembly has a single code section, so it cannot provide the ELF-style
// feature text section above.  Keep feature services out of their callers and
// give the backend its portable cold-placement hint instead.
#define TALOS_RT_FEATURE_TEXT __attribute__((noinline, cold))
#define TALOS_RT_FEATURE_HELPER
#define TALOS_RT_RECURSIVE_BITSTREAM_TEXT __attribute__((noinline, cold))
#define TALOS_RT_RECURSIVE_BITSTREAM_HELPER
#else
#define TALOS_RT_FEATURE_TEXT
#define TALOS_RT_FEATURE_HELPER
#define TALOS_RT_RECURSIVE_BITSTREAM_TEXT
#define TALOS_RT_RECURSIVE_BITSTREAM_HELPER
#endif

constexpr uint64_t TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG =
    TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;

/// Decode the fixed-width managed-word ABI without truncating it on 32-bit
/// targets. Heap objects are aligned and therefore always use tag zero.
inline talos_rt_object_v1 *
talos_rt_object_from_managed_word(talos_rt_managed_word_v1 word) noexcept {
  if (word > std::numeric_limits<uintptr_t>::max() || (word & UINT64_C(3)) != 0)
    return nullptr;
  return reinterpret_cast<talos_rt_object_v1 *>(static_cast<uintptr_t>(word));
}

inline talos_rt_managed_word_v1
talos_rt_managed_word_from_object(const talos_rt_object_v1 *object) noexcept {
  return static_cast<talos_rt_managed_word_v1>(
      reinterpret_cast<uintptr_t>(object));
}

inline std::optional<uint64_t> talos_rt_scan_raw_size(uint64_t bitWidth,
                                                      bool fourState) noexcept {
  if (bitWidth == 0 || bitWidth > UINT64_MAX - 31)
    return std::nullopt;
  uint64_t words = (bitWidth + 31) / 32;
  uint64_t bytesPerWord = fourState ? 8 : 4;
  if (words > UINT64_MAX / bytesPerWord)
    return std::nullopt;
  return words * bytesPerWord;
}

inline bool talos_rt_decode_scan_raw(const char *input, uint64_t inputSize,
                                     uint64_t bitWidth, bool fourState,
                                     void *value, uint64_t valueSize,
                                     void *unknown,
                                     uint64_t unknownSize) noexcept {
  auto rawSize = talos_rt_scan_raw_size(bitWidth, fourState);
  if (!rawSize || inputSize != *rawSize || bitWidth > UINT64_MAX - 7)
    return false;
  uint64_t packedSize = (bitWidth + 7) / 8;
  if (packedSize > std::numeric_limits<size_t>::max() || !value || !unknown ||
      valueSize < packedSize || unknownSize < packedSize)
    return false;
  std::memset(value, 0, static_cast<size_t>(packedSize));
  std::memset(unknown, 0, static_cast<size_t>(packedSize));
  auto *valueBytes = static_cast<unsigned char *>(value);
  auto *unknownBytes = static_cast<unsigned char *>(unknown);
  uint64_t words = (bitWidth + 31) / 32;
  for (uint64_t word = 0; word != words; ++word) {
    uint32_t aval = 0;
    uint32_t bval = 0;
    uint64_t source = word * (fourState ? 8 : 4);
    std::memcpy(&aval, input + source, sizeof(aval));
    if (fourState)
      std::memcpy(&bval, input + source + sizeof(aval), sizeof(bval));
    uint32_t internal = fourState ? aval ^ bval : aval;
    uint64_t destination = word * sizeof(uint32_t);
    uint64_t count =
        std::min<uint64_t>(sizeof(uint32_t), packedSize - destination);
    std::memcpy(valueBytes + destination, &internal,
                static_cast<size_t>(count));
    std::memcpy(unknownBytes + destination, &bval, static_cast<size_t>(count));
  }
  if ((bitWidth & 7) != 0) {
    unsigned char mask =
        static_cast<unsigned char>((UINT32_C(1) << (bitWidth & 7)) - 1);
    valueBytes[packedSize - 1] &= mask;
    unknownBytes[packedSize - 1] &= mask;
  }
  return true;
}

struct SAIFCause;

// What the arguments of a subscribed monitor read changed since they were
// evaluated last (MonitorWaits.cpp).
enum class MonitorChange : uint8_t {
  // The wait is no monitor's.
  Unused,
  None,
  // Signals only. They can have changed back.
  Signal,
  // An object or a named event. Its earlier state is not kept.
  Object,
};

struct SignalWaitLatch {
  bool triggered = false;
  bool affected = false;
  // An event control is armed only while its process is waiting. The index
  // may be retained for reuse while the resumed body runs (9.4.2).
  bool armed = true;
  // Source event controls (TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF) disarm while
  // their process runs. Internal waits, such as IEEE 1801-2018 9.7.3
  // retention handlers querying process.event_pending, keep latching.
  bool disarmWhileRunning = false;
  // TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES of the wait.
  bool suppressOwnUpdates = false;
  // TALOS_RT_WAIT_TAKE_CLIENT_CHANGES of the wait.
  bool takesClientChanges = false;
  // Its subscriptions are parked through a delay of the process
  // (talos_rt_park_signal_wait_unlocked) until an identical wait re-arms them.
  bool parked = false;
  // The value that an `iff` wait tests when its event happens. Width zero: the
  // wait has no condition.
  uint64_t conditionID = UINT64_MAX;
  uint64_t conditionWidth = 0;
  MonitorChange monitorChange = MonitorChange::Unused;
};

struct SignalSubscription;

// A 64-bit word of the design state that the arguments of a monitor read: the
// bits that they use, and the word as it was when the monitor last evaluated
// them (MonitorWaits.cpp).
struct MonitorWord {
  uint64_t word;
  uint64_t mask;
  uint64_t value;
  uint64_t unknown;
};

// A process whose random state the arguments of a monitor read, and the state
// after their last evaluation (IEEE 1800-2023 18.13.4).
struct MonitorRandomState {
  uint64_t logical;
  talos_rt_random_state_v1 state;
};

// A report of talos_rt_v1_monitor_read.
struct MonitorRead {
  uint32_t kind;
  uint64_t handle;
  uint64_t width;
  bool operator==(const MonitorRead &other) const {
    return kind == other.kind && handle == other.handle && width == other.width;
  }
};

// A $monitor or $fmonitor by logical process. The record stays from one wait of
// the monitor to the next.
struct MonitorWaiter {
  uint64_t logical = 0;
  // The monitor waits. Otherwise it displays, or it ended.
  bool waiting = false;
  // It subscribes to what its arguments read. Otherwise `words` has all of it.
  bool subscribed = false;
  // `words` has every signal that the arguments read.
  bool comparesWords = false;
  // slotWatchEntries has the comparisons of `delayedWords`, of `words`, unless
  // it subscribes, and of `strengthWords`, from `firstEntry` on.
  bool compared = false;
  // A value may differ in each time step.
  bool readsTime = false;
  // `strengthWords` does not decide all strengths.
  bool comparesStrengths = false;
  // A change made it run (talos_rt_v1_monitor_changed).
  bool changed = false;
  // The sampler of a ring that it reads makes this step due.
  bool dueNow = false;
  // A sampled read accesses a container or class object, so a managed object
  // change also makes the next time step due.
  bool hasSampledObject = false;
  size_t firstEntry = 0;
  // The time step that last evaluated the arguments.
  uint64_t evaluatedAt = UINT64_MAX;
  // The time step after which a follow-up evaluation is due: the state of an
  // event ends with the step (15.5.3), and sampled and past values follow in
  // the next time step (16.5.1, 16.9.3).
  uint64_t dueAfter = UINT64_MAX;
  // Packed arguments of the last evaluation, in display-list order. Each
  // plane occupies whole words, whatever its declared width (21.2.3).
  std::vector<uint64_t> values;
  std::vector<MonitorWord> words;
  // The live state words of $sampled reads (16.5.1).
  std::vector<MonitorWord> sampledWords;
  // The variables whose value of the previous time step is read. A change shows
  // in the next time step and not in its own (16.9.3).
  std::vector<MonitorWord> delayedWords;
  // The bits of the nets whose strength is shown, their strengths at the last
  // evaluation, and the words that decide these.
  std::vector<uint64_t> strengthBits;
  std::vector<uint16_t> strengths;
  std::vector<MonitorWord> strengthWords;
  std::vector<MonitorRandomState> randomStates;
  // The observers and dependencies of the wait and the reports of the
  // evaluation that all of these come from.
  std::vector<talos_rt_computed_observer_v1> observers;
  std::vector<talos_rt_computed_dependency_v1> dependencies;
  std::vector<MonitorRead> reads;
};

// talos_rt_slot_watches_v1::pending: why the end of a time slot needs the
// runtime for a monitor, whatever the comparisons say. Something that a
// subscribed monitor reads changed, a value follows a step later, or a force
// can have changed a strength.
inline constexpr uint32_t kMonitorPendingDue = 1;
// An argument may have another value in each time step, or reads the random
// state of a process.
inline constexpr uint32_t kMonitorPendingStep = 2;
// No one image holds the state, so the runtime reads the words.
inline constexpr uint32_t kMonitorPendingRead = 4;

struct FileEntry {
  enum class Direction { None, Input, Output };

  FILE *stream = nullptr;
  int lastError = 0;
  bool writable = false;
  bool readable = false;
  // The back is the next input byte. Failed formatted conversions can return
  // several bytes of lookahead at once.
  std::string pendingInput{};
  // Original SystemVerilog/VPI pathname. This is populated only when a file
  // is opened, so dormant VPI support adds no scheduler-side work.
  std::string name{};
  Direction direction = Direction::None;
  // The talos_rt_context::fileEpoch at which this entry last opened or closed.
  uint64_t changedAt = 0;
};

bool talos_rt_file_name_unlocked(talos_rt_context *context, uint32_t descriptor,
                                 std::string_view &name) noexcept;

// std::from_chars(first, last, value, std::chars_format::general) for double.
// libc++ provides that overload only from macOS 26, so the runtime matches its
// subject sequence itself and converts it in the "C" locale.
std::from_chars_result
talos_rt_from_chars_real(const char *first, const char *last, double &value);

// Parse a validated, NUL-terminated decimal spelling without locale effects.
double talos_rt_parse_real_in_c_locale(const char *spelling);

// Parsed dynamic $sscanf/$fscanf formats are feature-local and immutable.
// Prefix strings are owned by the plan, so scanners may use their bytes after
// releasing the cache mutex. The cache itself is allocated only on the first
// dynamic-format scan and remains bounded independently of user input.
struct DynamicScanConversion {
  std::string prefix;
  uint64_t width = 0;
  uint32_t specifier = 0;
  bool suppressed = false;
};

struct DynamicScanPlan {
  std::string format;
  std::vector<DynamicScanConversion> conversions;
  std::string suffix;
  std::string error;
};

struct DynamicScanCacheEntry {
  uint64_t hash = 0;
  uint64_t size = 0;
  uint64_t identity = 0;
  talos_rt_string_v1 inlineValue = 0;
  std::shared_ptr<const DynamicScanPlan> plan;
};

struct DynamicScanState {
  void (*destroy)(DynamicScanState *) = nullptr;
  std::mutex mutex;
  std::vector<DynamicScanCacheEntry> plans;
  uint64_t parseCount = 0;
  uint64_t contentCompareBytes = 0;
};

talos_rt_status talos_rt_dynamic_scan_plan(
    talos_rt_context *context, talos_rt_string_v1 format,
    std::shared_ptr<const DynamicScanPlan> &plan) noexcept;

// The declared default of a container element type.
struct ElementDefault {
  // The value plane, and the unknown plane of a four-state type.
  std::vector<uint8_t> image;
  // The bit offsets in the value plane of the events the element holds.
  std::vector<uint64_t> events;

  bool operator==(const ElementDefault &other) const {
    return image == other.image && events == other.events;
  }
};

struct OwnedElementTypeDescriptor {
  talos_rt_element_type_v1 descriptor{};
  talos_rt_trace_layout_v1 trace{};
  std::vector<talos_rt_trace_entry_v1> entries;
  std::shared_ptr<const std::vector<uint64_t>> pattern;
  std::shared_ptr<const ElementDefault> elementDefault;
};

// Append `text` as a string literal (IEEE 1800-2023 5.9), with quotes and
// escapes, as %p prints a string in a pattern (21.2.1.6).
void talos_rt_append_string_literal(std::string &output, std::string_view text);

// Append an IEEE-style recursive assignment-pattern representation of a
// managed sequential container. This is shared by display formatting while
// keeping the container storage layout private to Containers.cpp. The
// storage does not record the sign of its elements: signedElements says that
// the integral ones print as signed decimals.
talos_rt_status talos_rt_container_pattern(talos_rt_object_v1 *container,
                                           bool signedElements,
                                           std::string &output);

// Append the characters of a managed dynamic array or queue of 8-bit
// integral elements, as %s formats an unpacked array of byte (IEEE 1800-2023
// 21.2.1.7). Any other container is an argument mismatch.
// Whether the container is a sequence of bytes, which is text by default (IEEE
// 1800-2023 21.2.1.1). A null handle is an empty one.
bool talos_rt_container_holds_bytes(talos_rt_object_v1 *container);
talos_rt_status talos_rt_container_byte_text(talos_rt_object_v1 *container,
                                             std::string &output);

struct CoverageTupleQueueSnapshot {
  uint64_t count = 0;
  uint64_t valueSize = 0;
  bool fourState = false;
  std::vector<uint8_t> value;
  std::vector<uint8_t> unknown;
};

struct CoverageSetSnapshot {
  uint64_t count = 0;
  uint64_t valueSize = 0;
  uint64_t bitWidth = 0;
  uint32_t elementKind = 0;
  bool fourState = false;
  std::vector<uint8_t> value;
  std::vector<uint8_t> unknown;
};

// Validate and copy one transient CrossQueueType before functional coverage
// resolution. Container internals remain private; Coverage.cpp receives only
// canonical logical-order planes and never retains the managed owner.
talos_rt_status talos_rt_coverage_tuple_queue_snapshot(
    talos_rt_context *context, talos_rt_object_v1 *queue,
    uint64_t expectedElementType, uint64_t expectedProvenanceSpan,
    bool expectedFourState, uint64_t maximumElements,
    CoverageTupleQueueSnapshot &output);

// Private constructor staging. Tokens belong to one context; preparation
// resolves point bins without publishing a configuration or instance. Candidate
// snapshots contain distinct selected value tuples in CrossValType layout.
talos_rt_status talos_rt_coverage_prepare_construction(
    talos_rt_context *context, uint64_t type,
    const talos_rt_functional_value_v1 *expressions, uint64_t expressionCount,
    uint64_t *outToken);
talos_rt_status talos_rt_coverage_prepared_candidates(
    talos_rt_context *context, uint64_t token, uint64_t selector,
    uint32_t maximumCandidates, CoverageTupleQueueSnapshot &output);
talos_rt_status talos_rt_coverage_release_preparation(talos_rt_context *context,
                                                      uint64_t token);

// Validate and copy one transient state-bin set expression before functional
// coverage resolution. Both dynamic arrays and queues are accepted and queue
// storage is linearized in logical index order. Coverage.cpp receives only
// canonical planes and never retains the managed owner.
talos_rt_status talos_rt_coverage_set_snapshot(talos_rt_context *context,
                                               talos_rt_object_v1 *container,
                                               uint64_t expectedBitWidth,
                                               uint32_t expectedElementKind,
                                               bool expectedFourState,
                                               uint64_t maximumElements,
                                               CoverageSetSnapshot &output);

// Exact membership set optimized for monotonically allocated process tokens.
// Completed tokens normally form long contiguous runs, so retaining their
// await/join semantics costs one pair of endpoints per run rather than one
// hash-table node per process.
class TerminatedTokenSet {
public:
  struct InsertResult {
    bool second;
  };

  InsertResult insert(uint64_t token) {
    auto next = std::lower_bound(
        ranges.begin(), ranges.end(), token,
        [](const auto &range, uint64_t value) { return range.second < value; });
    if (next != ranges.end() && next->first <= token)
      return {false};

    bool joinsPrevious = next != ranges.begin() &&
                         (next - 1)->second != UINT64_MAX &&
                         (next - 1)->second + 1 == token;
    bool joinsNext =
        next != ranges.end() && token != UINT64_MAX && next->first == token + 1;
    if (joinsPrevious) {
      auto previous = next - 1;
      previous->second = token;
      if (joinsNext) {
        previous->second = next->second;
        ranges.erase(next);
      }
      return {true};
    }
    if (joinsNext) {
      next->first = token;
      return {true};
    }
    ranges.insert(next, {token, token});
    return {true};
  }

  InsertResult insert(uint64_t token,
                      const talos_rt_random_state_v1 &randomState) {
    auto state = std::lower_bound(
        randomStates.begin(), randomStates.end(), token,
        [](const auto &entry, uint64_t value) { return entry.first < value; });
    if (state != randomStates.end() && state->first == token) {
      state->second = randomState;
      return insert(token);
    }
    randomStates.insert(state, {token, randomState});
    TALOS_RT_TRY { return insert(token); }
    TALOS_RT_CATCH_ALL {
      state = std::lower_bound(randomStates.begin(), randomStates.end(), token,
                               [](const auto &entry, uint64_t value) {
                                 return entry.first < value;
                               });
      if (state != randomStates.end() && state->first == token)
        randomStates.erase(state);
      TALOS_RT_RETHROW;
    }
  }

  size_t erase(uint64_t token) {
    auto state = std::lower_bound(
        randomStates.begin(), randomStates.end(), token,
        [](const auto &entry, uint64_t value) { return entry.first < value; });
    if (state != randomStates.end() && state->first == token)
      randomStates.erase(state);
    auto found = std::lower_bound(
        ranges.begin(), ranges.end(), token,
        [](const auto &range, uint64_t value) { return range.second < value; });
    if (found == ranges.end() || found->first > token)
      return 0;
    if (found->first == token && found->second == token) {
      ranges.erase(found);
      return 1;
    }
    if (found->first == token) {
      ++found->first;
      return 1;
    }
    if (found->second == token) {
      --found->second;
      return 1;
    }

    size_t index = static_cast<size_t>(found - ranges.begin());
    uint64_t upper = found->second;
    ranges.insert(found + 1, {token + 1, upper});
    ranges[index].second = token - 1;
    return 1;
  }

  size_t count(uint64_t token) const {
    auto found = std::lower_bound(
        ranges.begin(), ranges.end(), token,
        [](const auto &range, uint64_t value) { return range.second < value; });
    return found != ranges.end() && found->first <= token ? 1 : 0;
  }

  // The callers reserve once before transactional batches. One new range per
  // token is the worst case and also leaves enough room for rollback splits.
  // Capacity grows geometrically: the sets mostly grow over a simulation,
  // and an exact reserve per batch would copy the whole set every time.
  void reserveRanges(size_t rangeCount) {
    reserveGeometric(ranges, rangeCount);
  }
  void reserveRandomStates(size_t stateCount) {
    reserveGeometric(randomStates, stateCount);
  }
  size_t rangeCount() const { return ranges.size(); }
  size_t randomStateCount() const { return randomStates.size(); }
  /// Drop the random state kept for `token`, which stays terminated.
  void eraseRandomState(uint64_t token) {
    auto found = std::lower_bound(
        randomStates.begin(), randomStates.end(), token,
        [](const auto &entry, uint64_t value) { return entry.first < value; });
    if (found != randomStates.end() && found->first == token)
      randomStates.erase(found);
  }
  talos_rt_random_state_v1 *randomState(uint64_t token) {
    auto found = std::lower_bound(
        randomStates.begin(), randomStates.end(), token,
        [](const auto &entry, uint64_t value) { return entry.first < value; });
    return found != randomStates.end() && found->first == token ? &found->second
                                                                : nullptr;
  }
  bool empty() const { return ranges.empty(); }

private:
  template <typename T>
  static void reserveGeometric(std::vector<T> &entries, size_t count) {
    if (count > entries.capacity())
      entries.reserve(std::max(
          count, std::min(entries.max_size(), entries.capacity() * 2)));
  }

  std::vector<std::pair<uint64_t, uint64_t>> ranges;
  std::vector<std::pair<uint64_t, talos_rt_random_state_v1>> randomStates;
};

// Small persistent design frames are recycled within a simulation context.
// Independent size buckets avoid a single allocator lock when the dynamic
// frontier is driven by multiple worker lanes. Atomic aggregate bounds ensure
// that a transient concurrency spike cannot become a second memory leak.
class ReusableByteBufferPool {
public:
  std::vector<uint8_t> acquire(size_t size) {
    std::vector<uint8_t> result;
    for (size_t index = bucketIndex(size); index != buckets.size(); ++index) {
      Bucket &bucket = buckets[index];
      std::lock_guard<std::mutex> lock(bucket.mutex);
      auto best = bucket.buffers.end();
      for (auto current = bucket.buffers.begin();
           current != bucket.buffers.end(); ++current) {
        if (current->capacity() < size)
          continue;
        if (best == bucket.buffers.end() ||
            current->capacity() < best->capacity())
          best = current;
      }
      if (best == bucket.buffers.end())
        continue;

      size_t capacity = best->capacity();
      result = std::move(*best);
      if (best != bucket.buffers.end() - 1)
        *best = std::move(bucket.buffers.back());
      bucket.buffers.pop_back();
      cachedBytes.fetch_sub(capacity, std::memory_order_relaxed);
      cachedBufferCount.fetch_sub(1, std::memory_order_relaxed);
      break;
    }
    if (result.capacity() < size)
      return std::vector<uint8_t>(size);
    result.assign(size, 0);
    return result;
  }

  void release(std::vector<uint8_t> buffer) noexcept {
    size_t capacity = buffer.capacity();
    if (capacity == 0 || capacity > kMaxBufferBytes)
      return;
    buffer.clear();

    size_t count = cachedBufferCount.fetch_add(1, std::memory_order_relaxed);
    if (count >= kMaxBuffers) {
      cachedBufferCount.fetch_sub(1, std::memory_order_relaxed);
      return;
    }
    size_t bytes = cachedBytes.load(std::memory_order_relaxed);
    for (;;) {
      if (capacity > kMaxCachedBytes - bytes) {
        cachedBufferCount.fetch_sub(1, std::memory_order_relaxed);
        return;
      }
      if (cachedBytes.compare_exchange_weak(bytes, bytes + capacity,
                                            std::memory_order_relaxed))
        break;
    }

    TALOS_RT_TRY {
      Bucket &bucket = buckets[bucketIndex(capacity)];
      std::lock_guard<std::mutex> lock(bucket.mutex);
      bucket.buffers.push_back(std::move(buffer));
    }
    TALOS_RT_CATCH_ALL {
      cachedBytes.fetch_sub(capacity, std::memory_order_relaxed);
      cachedBufferCount.fetch_sub(1, std::memory_order_relaxed);
      // Recycling is an optimization; the buffer is freed by its destructor.
    }
  }

  size_t size() const {
    return cachedBufferCount.load(std::memory_order_relaxed);
  }
  size_t byteSize() const {
    return cachedBytes.load(std::memory_order_relaxed);
  }

private:
  static constexpr unsigned kMinSizeShift = 6;
  static constexpr unsigned kMaxSizeShift = 20;
  static constexpr size_t kBucketCount = kMaxSizeShift - kMinSizeShift + 1;
  static constexpr size_t kMaxBuffers = 64;
  static constexpr size_t kMaxBufferBytes = size_t{1} << kMaxSizeShift;
  static constexpr size_t kMaxCachedBytes = 16 * 1024 * 1024;

  struct alignas(64) Bucket {
    std::mutex mutex;
    std::vector<std::vector<uint8_t>> buffers;
  };

  static size_t bucketIndex(size_t size) {
    size_t classSize = size_t{1} << kMinSizeShift;
    size_t index = 0;
    while (classSize < size && index + 1 != kBucketCount) {
      classSize <<= 1;
      ++index;
    }
    return index;
  }

  std::array<Bucket, kBucketCount> buckets;
  std::atomic<size_t> cachedBytes{0};
  std::atomic<size_t> cachedBufferCount{0};
};

inline bool talos_rt_is_process_home_region(uint32_t region) {
  return region == TALOS_RT_REGION_ACTIVE ||
         region == TALOS_RT_REGION_OBSERVED ||
         region == TALOS_RT_REGION_REACTIVE ||
         region == TALOS_RT_REGION_POSTPONED;
}

inline bool talos_rt_is_mutable_home_region(uint32_t region) {
  return region == TALOS_RT_REGION_ACTIVE || region == TALOS_RT_REGION_REACTIVE;
}

/// A region a suspension may resume in: a home region, or the Inactive
/// (Re-Inactive) region that follows a mutable home. The latter is checked
/// against the actual home when the process suspends.
inline bool talos_rt_is_process_resume_region(uint32_t region) {
  return talos_rt_is_process_home_region(region) ||
         region == TALOS_RT_REGION_INACTIVE ||
         region == TALOS_RT_REGION_RE_INACTIVE;
}

/// The action flag bits that describe where a suspension resumes.
inline constexpr uint32_t kResumeActionFlags =
    TALOS_RT_ACTION_RESUME_REGION_VALID | TALOS_RT_ACTION_RESUME_REGION_MASK |
    TALOS_RT_ACTION_RESUME_POST_OBSERVED;

/// A resumption with a distinct position in the Active or Observed region.
/// A process that is Promoted was ordered after Observed, which has passed: it
/// has been woken and is queued in its home region.
enum class ObservedResumption : uint8_t {
  Ordinary = 0,
  Post = 1,
  End = 2,
  Promoted = 3,
  DeferredClock = 4
};

/// Whether the resume bits of `flags` request at most one region override.
inline bool talos_rt_valid_resume_action_flags(uint32_t flags) {
  uint32_t region = (flags & TALOS_RT_ACTION_RESUME_REGION_MASK) >>
                    TALOS_RT_ACTION_RESUME_REGION_SHIFT;
  if ((flags & TALOS_RT_ACTION_RESUME_REGION_VALID) == 0)
    return region == 0;
  if ((flags & TALOS_RT_ACTION_RESUME_POST_OBSERVED) != 0)
    return region == 0 || region == TALOS_RT_REGION_INACTIVE;
  return talos_rt_is_process_resume_region(region);
}

inline bool talos_rt_decode_schedule_flags(uint32_t flags, uint32_t &phase,
                                           uint32_t &homeRegion) {
  constexpr uint32_t known =
      TALOS_RT_SCHEDULE_FINAL | TALOS_RT_SCHEDULE_HOME_MASK |
      TALOS_RT_SCHEDULE_INITIAL | TALOS_RT_SCHEDULE_STARTUP |
      TALOS_RT_SCHEDULE_DETACHED_CONTROLS | TALOS_RT_SCHEDULE_PRIORITY_SIGNAL |
      TALOS_RT_SCHEDULE_ROOT | TALOS_RT_SCHEDULE_DETACHED_RANDOM |
      TALOS_RT_SCHEDULE_NO_RANDOM_STREAM;
  if ((flags & ~known) != 0)
    return false;
  phase = (flags & TALOS_RT_SCHEDULE_FINAL) != 0 ? 1u : 0u;
  homeRegion =
      (flags & TALOS_RT_SCHEDULE_HOME_MASK) >> TALOS_RT_SCHEDULE_HOME_SHIFT;
  return talos_rt_is_process_home_region(homeRegion) &&
         (phase == 0 || homeRegion == TALOS_RT_REGION_ACTIVE);
}

/// Computes the region and distinct Observed positions for a resumption.
inline bool
talos_rt_next_queued_region(uint32_t homeRegion, uint32_t suspendKind,
                            uint64_t delayPayload, uint32_t actionFlags,
                            uint32_t &queuedRegion,
                            ObservedResumption &observedResumption) {
  // The process-action or bytecode validator has checked the flag encoding.
  assert((actionFlags &
          ~(TALOS_RT_ACTION_FRAME_WAIT_RECORD | kResumeActionFlags)) == 0 &&
         talos_rt_valid_resume_action_flags(actionFlags));
  observedResumption = ObservedResumption::Ordinary;
  if ((actionFlags & kResumeActionFlags) == 0) [[likely]] {
    if (suspendKind == TALOS_RT_SUSPEND_DELAY && delayPayload == 0) {
      if (!talos_rt_is_mutable_home_region(homeRegion))
        return false;
      queuedRegion = homeRegion + 1;
    } else {
      queuedRegion = homeRegion;
    }
    return true;
  }
  if ((actionFlags & TALOS_RT_ACTION_RESUME_POST_OBSERVED) != 0) {
    if ((actionFlags & kResumeActionFlags) ==
        TALOS_RT_ACTION_RESUME_DEFERRED_CLOCK) {
      queuedRegion = TALOS_RT_REGION_INACTIVE;
      observedResumption = ObservedResumption::DeferredClock;
      return homeRegion == TALOS_RT_REGION_ACTIVE &&
             (suspendKind == TALOS_RT_SUSPEND_CHANGE ||
              suspendKind == TALOS_RT_SUSPEND_EDGE);
    }
    // Post-Observed returns to the home iteration. An Observed-end check
    // runs after sampling while still in Observed (IEEE 1800-2023 14.13,
    // lrm-2023.txt:23484-23499).
    if (!talos_rt_is_mutable_home_region(homeRegion))
      return false;
    observedResumption = actionFlags & TALOS_RT_ACTION_RESUME_REGION_VALID
                             ? ObservedResumption::End
                             : ObservedResumption::Post;
    queuedRegion = TALOS_RT_REGION_OBSERVED;
    return true;
  }
  queuedRegion = (actionFlags & TALOS_RT_ACTION_RESUME_REGION_MASK) >>
                 TALOS_RT_ACTION_RESUME_REGION_SHIFT;
  // An explicit resume in the home iteration's Inactive region is the same
  // position as @(event) #0 (IEEE 1800-2023 4.4.2.3). Other explicit regions
  // have already been validated as process home regions.
  if (queuedRegion != TALOS_RT_REGION_INACTIVE &&
      queuedRegion != TALOS_RT_REGION_RE_INACTIVE)
    return true;
  return talos_rt_is_mutable_home_region(homeRegion) &&
         queuedRegion == homeRegion + 1;
}

/// Whether a suspension is an Active handoff: a zero delay that resumes in the
/// home region itself, behind the processes that the compiler ordered before
/// it. A `#0` of the source resumes in the inactive region instead.
inline bool talos_rt_is_active_handoff(uint32_t homeRegion,
                                       uint32_t suspendKind,
                                       uint64_t delayPayload,
                                       uint32_t actionFlags) {
  return suspendKind == TALOS_RT_SUSPEND_DELAY && delayPayload == 0 &&
         (actionFlags & kResumeActionFlags) ==
             TALOS_RT_ACTION_RESUME_REGION(homeRegion);
}

inline uint32_t talos_rt_commit_region(uint32_t homeRegion) {
  return talos_rt_is_mutable_home_region(homeRegion) ? homeRegion + 2
                                                     : UINT32_MAX;
}

// A live descriptor-loop ready cache may accept newly unblocked waiters
// without rescanning its existing cohort. The loop owns this transient record;
// unrelated selection-generation changes and reentry invalidate it.
struct NativeReadyPublicationBatch {
  uint64_t generation = 0;
  bool valid = false;
  std::vector<uint64_t> tokens;
  uint64_t ticket = 0;
};

struct ProcessCallerDepths {
  size_t controlDepth = 0;
  uint64_t vpiFrameDepth = 0;
};

// A clause of a computed waiter that is being evaluated (ComputedWaits.h).
struct EvaluatingComputedWait {
  uint64_t logicalProcess = 0;
  uint32_t clause = 0;
};

// A change that computed waiters may wait for: the kind of dependency
// (TALOS_RT_OBSERVER_DEPENDENCY_*) and what changed.
struct ObserverPublication {
  uint32_t kind = 0;
  uint64_t handle = 0;
  uint64_t width = 0;
};

// Orders a final procedure after all other work of the final phase: assertion
// reports and what an earlier final procedure scheduled, such as a $strobe. No
// scheduled event may remain once the final procedures have run (IEEE
// 1800-2023 9.2.3).
inline constexpr uint32_t kFinalProcedureOrderingRegion =
    TALOS_RT_REGION_POSTPONED + 2;

/// --debug-check-wakeups (WakeupCheck.cpp): the bits, as (value, unknown), that
/// each logical process watched when it went to sleep, by wait entry.
struct WakeupCheck {
  using Bit = std::pair<bool, bool>;
  std::unordered_map<uint64_t, std::vector<std::vector<Bit>>> asleep;
  bool reported = false;
  // The copies of a clock that the periodic loop now writes with the clock,
  // in place of the processes that forward it.
  const talos_rt_native_periodic_alias_v1 *aliases = nullptr;
  uint64_t aliasCount = 0;
  // Of each wait, by actor slot and continuation, whose process does not read
  // all that it watches: the rows of the installed plan, which cover what it
  // reads (TALOS_RT_FANOUT_LIVE_INPUTS).
  std::map<std::pair<uint32_t, uint32_t>,
           std::vector<const talos_rt_static_fanout_entry *>>
      liveInputs;
  const talos_rt_static_fanout_entry *liveInputsOf = nullptr;
  // The generated Active activations that the last drain before an NBA commit
  // returned for, as words of the context's nativeScheduleActiveSets in order.
  std::vector<uint64_t> returnedFor;
  // How often in a row the coordinator has then run none of them that it did
  // not make ready again, and where the runtime stood.
  uint64_t idleReturns = 0;
  std::pair<uint64_t, uint64_t> idleSince{UINT64_MAX, 0};
  // A variable of which the runtime queued an update without the order of all
  // assignments, although a VPI client watched it or an older assignment of
  // generated code was still outside of the queue. No later one may take place
  // before that update, and no older one after it (1800-2023 4.6(b)).
  uint32_t unorderedUpdate = UINT32_MAX;
  // What each clocking event that the runtime tracks saw at the end of the last
  // time slot, by the descriptor, the width and the edge of the event.
  using ClockingEvents =
      std::map<std::tuple<uint64_t, uint64_t, uint32_t>, std::vector<Bit>>;
  ClockingEvents clockingEvents;
  // The assignments by <= to a static signal that are captured and not yet
  // committed, as they were before any merging: the first and the last value of
  // each written bit, and how it changed in between (1800-2023 4.6(b), 9.4.2).
  struct Capture {
    // Valid once `written` holds a word. No time is free to say so.
    uint64_t time = 0;
    std::vector<uint64_t> written, first, firstUnknown, value, unknown, changed,
        rose, fell;
    // Allocated only when successive captures change a known one.
    std::vector<uint64_t> convertedChanged;
  };
  // By the region that commits them and the signal.
  std::map<std::pair<uint32_t, uint32_t>, Capture> captures;
};

/// What a ready bit of the installed plan stands for: the actor slots and
/// continuations of the processes that wait there.
struct ReadyBit {
  uint32_t kernel = UINT32_MAX;
  // The bit is the wake of an event control: it has a row of the fanout.
  // Without one it belongs to a continuation inside a body, which is `deferred`
  // at a #0.
  bool hasRow = false, deferred = false;
  std::vector<std::pair<uint32_t, uint32_t>> waits;
};

/// A ready set of the installed plan, shared by one or more clock kernels, and
/// which of its bits are activations in the Active region.
struct GeneratedActiveSet {
  const talos_rt_native_clock_kernel *kernel = nullptr;
  std::vector<uint64_t> active;
};

/// The runs of each process in one time slot (SlotConvergence.h). A process
/// that was there before the slot was counted keeps its count itself.
struct SlotRuns {
  /// The processes that one statement made while the slot was counted: those
  /// with one body that descend from one process (`root`) through the same
  /// statements. One that descends from a process with its own body counts
  /// with that process, so that recursion ends in a finite tree.
  struct Spawned {
    uint64_t root = 0;
    // One more than the index of the group that the spawner is in, or 0 for
    // the root itself.
    uint32_t spawner = 0;
    // The body: a descriptor, or a function of the design's bytecode.
    const talos_rt_process_descriptor_v1 *descriptor = nullptr;
    uint32_t function = 0;
    uint64_t runs = 0;
  };
  uint64_t generation = 0;
  uint64_t time = 0;
  std::vector<Spawned> spawned;
  std::map<std::tuple<uint64_t, uint32_t,
                      const talos_rt_process_descriptor_v1 *, uint32_t>,
           uint32_t>
      spawnedIndices;
  std::map<std::string, uint64_t> callbacks;
  // Runs in this slot that take no step of the scheduler, counted or not.
  uint64_t unscheduled = 0;
  uint64_t unscheduledTime = UINT64_MAX;
  // Varies the number of rounds of the generated coordinator that one sample
  // stands for.
  uint32_t sampling = 1;
  // Samples have brought an owner close to the limit.
  bool countsEachRound = false;
  // By ready bit of the generated coordinator.
  std::vector<uint64_t> owners;
  // The ready bits that were set in the last rounds before the limit.
  std::vector<uint64_t> lastReady;
  // The step of the scheduler that began the slot, as far as it is known. The
  // count can start again within the slot, so only differences to it count
  // (modulo 2^64).
  uint64_t firstStep = 0;
  // Rounds of the generated coordinator, and the one at which its next look
  // begins or goes on.
  uint64_t rounds = 0;
  uint64_t lookRound = 0;
  // The generated coordinator leaves the rest of the slot to the runtime.
  bool wantsSlot = false;
  // One look at whether the runs still change anything (SlotConvergence.h). It
  // begins, or goes on, at step `begin` of the slot.
  struct Look {
    uint64_t begin = 0;
    // `state` holds the design state, and may be compared so many times.
    bool copied = false;
    uint64_t compares = 0;
    // The look is about each run, or round of the coordinator, from here on.
    bool eachRun = false;
    uint32_t rounds = 0;
    // The last run: its step, its logical process, whether that resumed from a
    // marked wait, and the hidden changes before it.
    uint64_t step = 0;
    uint64_t process = 0;
    uint64_t hiddenChanges = 0;
    bool marked = false;
    // A process has slept on.
    bool slept = false;
  } look;
  std::vector<uint8_t> state;
  // Names the copies of all slots.
  uint64_t version = 0;
};

/// The random number generator of a process, or one that seeds processes (IEEE
/// 1800-2023 18.14.1). The process that a statement starts takes its seed from
/// the generator of the process that runs the statement. A detached action
/// gets a number at creation without advancing the generator (18.14.2).
/// An exported task runs on its caller's thread and shares its counter.
struct RandomStream : talos_rt_random_state_v1 {
  std::shared_ptr<uint64_t> internalStreams;
};

/// The runs of one process in the slot that SlotRuns::generation names.
struct ProcessSlotRuns {
  uint64_t generation = 0;
  uint64_t runs = 0;
  // One more than the index of its SlotRuns::Spawned, which has the count, or
  // 0.
  uint32_t spawned = 0;
  // The copy of the design state (SlotRuns::version) with which its last run
  // from a marked wait began, or 0.
  uint64_t version = 0;
};

/// In place of the origin of a process: what the process schedules now belongs
/// to no process. An always_comb does not write what a task that it calls
/// writes with <= (IEEE 1800-2023 9.2.2.2.1). The process keeps this while it
/// is suspended in the task.
inline constexpr uint64_t kNoUpdateOwner = UINT64_MAX;

struct ScheduledProcess {
  talos_rt_process_instance_v1 *instance = nullptr;
  std::vector<talos_rt_process_instance_v1 *> callers;
  // Control-stack size immediately before each corresponding task call.
  // This identifies the caller continuation to restore when a live task
  // activation is disabled from another logical process.
  // Capture both stacks before the callee activation starts.
  std::vector<ProcessCallerDepths> callerDepths;
  std::vector<uint64_t> controls;
  uint64_t token = 0;
  uint64_t readyBatchTicket = 0;
  uint64_t parent = 0;
  // Outermost user procedure that spawned this child or deferred action, or 0
  // if this process is itself a top-level procedure (9.2.2.2.1). It is
  // kNoUpdateOwner while this process runs a task of its always_comb or
  // always_latch.
  uint64_t originProcess = 0;
  uint64_t programOwner = 0;
  uint64_t initializationRandomScope = 0;
  uint64_t observedEpoch = 0;
  uint64_t wakeTime = 0;
  uint64_t waitOffset = 0;
  uint64_t waitSize = 0;
  // Consecutive activations usually suspend at the same wait. Revalidate this
  // index in the current layout, including after returning from a task.
  mutable uint32_t waitFieldIndex = UINT32_MAX;
  std::vector<uint64_t> waitGenerations;
  uint32_t waitOrderIndex = 0;
  std::vector<std::unique_ptr<SignalSubscription>> signalSubscriptions;
  std::unique_ptr<SignalWaitLatch> signalLatch;
  std::vector<std::pair<uint32_t, uint32_t>> continuationRanks;
  // AOT-owned actors may execute selected continuation activations through
  // bytecode without leaving the static schedule. The sorted table includes
  // continuation zero when the initial activation is bytecode-only. A process
  // whose body drives a gate VPI gave delays runs every continuation through
  // bytecode (VPIGateDelays.cpp).
  std::vector<uint32_t> bytecodeContinuations;
  uint32_t aotActorSlot = UINT32_MAX;
  // A task borrows the logical process, not the caller's generated frame
  // layout or continuation inventory. Park that binding until the outermost
  // task returns; unrelated AOT slots remain executable in the shared loop.
  uint32_t suspendedAOTActorSlot = UINT32_MAX;
  // The running process has changed a signal of its wait at this continuation,
  // which static fanout owns. If it suspends there again, that change is its
  // next activation (wakeStaticFanoutUnlocked).
  uint32_t selfWokenContinuation = UINT32_MAX;
  uint32_t suspendKind = TALOS_RT_SUSPEND_NONE;
  uint32_t phase = 0;
  uint32_t homeRegion = TALOS_RT_REGION_ACTIVE;
  uint32_t scheduleRank = UINT32_MAX;
  uint64_t insertionSequence = 0;
  uint64_t waitSequence = 0;
  ProcessSlotRuns slotRuns;
  // Nonzero while the process is parked at the await or join wait it adopted
  // under this serial: it is out of nativePollCandidates until a termination
  // makes the wait ready (talos_rt_park_termination_wait_unlocked).
  uint64_t terminationParkSerial = 0;
  // Nonzero while nativeObserverWaiters lists it under the events and managed
  // watches its observer wait, registered under this serial, depends on.
  uint64_t observerIndexSerial = 0;
  RandomStream random{};
  // Executable event-region ordinal. Normally the immutable home region,
  // temporarily an inactive region after #0 or an explicit resume override.
  uint32_t queuedRegion = 0;
  // The position within Observed or at the end of Active.
  ObservedResumption observedResumption = ObservedResumption::Ordinary;
  bool postObserved() const {
    return observedResumption == ObservedResumption::Post;
  }
  // Meaningful while the process waits for a delay: the delay is an Active
  // handoff. While a procedure of the design has not started, signal
  // resumptions of its region wait. The processes that a handoff is for may be
  // among them, so it waits too (IEEE 1800-2023 4.7).
  bool activeHandoff = false;
  bool atActiveHandoff() const {
    return started && suspendKind == TALOS_RT_SUSPEND_DELAY && activeHandoff;
  }
  // Another process than the root created this one while the design ran. While
  // a process is at an Active handoff, this one takes the place that its rank
  // gives it and holds nothing back: it may write what the body of the other
  // has read (IEEE 1800-2023 4.7, 9.4.2).
  bool forked = false;
  // See kFinalProcedureOrderingRegion.
  bool finalProcedure = false;
  bool started = false;
  bool urgent = false;
  bool prioritySignal = false;
  bool signalTriggered = false;
  bool waitOrderReady = false;
  bool waitOrderFailed = false;
  bool initialProcess = false;
  bool startupProcess = false;
  bool rootProcess = false;
  bool detachedRandom = false;
  bool explicitlySuspended = false;
  bool computedObserverWaitRegistered = false;
  // The process is in talos_rt_context::monitorWaiters.
  bool postponedObserverWait = false;
  // The managed values its computed wait watches beyond the dependencies of
  // its record, by observer: what the subroutines its expressions call read
  // (rearmManagedObserverDependencies).
  std::vector<std::vector<uint64_t>> computedExtraReads;
};

// A change or edge wakes a waiting process once (IEEE 1800-2023 9.4.2). A
// runtime subscription walk marks only the wait's latch, so a later route
// must check both before it adds another activation.
template <typename Scheduled>
inline bool signalWaitWoken(const Scheduled &process) {
  return process.signalTriggered ||
         (process.signalLatch && process.signalLatch->triggered);
}

// A process blocked in a mailbox get, peek or put. The entry is live while
// the process still waits under `sequence`; one whose process was selected,
// killed or disabled is stale and dropped by the next lookup.
struct MailboxWaiter {
  talos_rt_object_v1 *mailbox;
  uint64_t sequence;
  uint64_t token;
  uint32_t kind;
  bool native;
};
// What a mailbox operation may use: the first message not kept for a process
// that already waits, or with a grant the one kept for the resumed waiter.
struct MailboxView {
  // Messages ahead of `position` are kept for earlier gets.
  uint64_t position = 0;
  // An earlier peek has yet to read the message at `position`.
  bool peekPending = false;
  // An earlier put waits for room; its message comes first.
  bool putPending = false;
};
talos_rt_status talos_rt_mailbox_wait_enqueue(talos_rt_context *context,
                                              const MailboxWaiter &waiter);
// The view of the waiter of `kind` with this sequence, or of a new operation
// with UINT64_MAX. Stops once `limit` messages are kept for earlier gets.
MailboxView talos_rt_mailbox_view(talos_rt_context *context,
                                  talos_rt_object_v1 *mailbox, uint32_t kind,
                                  uint64_t sequence = UINT64_MAX,
                                  uint64_t limit = UINT64_MAX);
// The view of an operation the running process makes, which first uses up the
// grant of the wait it resumed from. `operation` is the wait kind.
MailboxView talos_rt_mailbox_operation_view(talos_rt_object_v1 *mailbox,
                                            uint32_t operation);
void talos_rt_mailbox_wait_grant(talos_rt_context *context,
                                 const talos_rt_wait_record_v1 *wait,
                                 uint64_t process, uint64_t &sequence);
// Drops the waiters that a kill or disable ended. A message kept for one is
// back in its mailbox, which wakes the processes that watch it.
void talos_rt_mailbox_drop_cancelled_waiters(talos_rt_context *context);
void talos_rt_mailbox_message_returned(talos_rt_object_v1 *mailbox);
struct MailboxCancellation {
  talos_rt_context *context;
  ~MailboxCancellation() { talos_rt_mailbox_drop_cancelled_waiters(context); }
};
talos_rt_status talos_rt_mailbox_wait_ready(talos_rt_context *context,
                                            talos_rt_object_v1 *mailbox,
                                            uint32_t kind, uint64_t sequence,
                                            bool &ready);
talos_rt_status talos_rt_semaphore_keys_ready(talos_rt_object_v1 *semaphore,
                                              int32_t keys, bool &ready);
talos_rt_status talos_rt_semaphore_try_get_raw(talos_rt_object_v1 *semaphore,
                                               int32_t keys,
                                               uint32_t *outSuccess);
talos_rt_status talos_rt_semaphore_wait_ready(talos_rt_context *context,
                                              talos_rt_object_v1 *semaphore,
                                              int32_t keys,
                                              uint64_t waitSequence,
                                              bool &ready);
talos_rt_status
talos_rt_semaphore_wait_acquire(const talos_rt_wait_record_v1 *wait,
                                bool &acquired);

struct SignalValueSnapshot {
  uint64_t sequence = 0;
  bool value = false;
  bool unknown = false;
};

// Read-only VPI access to an existing automatic allocation. Validation checks
// the entire requested extent without copying it. Neither function retains the
// allocation, changes scheduler status, nor supplies executable out-of-range
// fallback bits. The caller keeps an active GC lane while consuming managed
// words copied from a successful read.
talos_rt_status talos_rt_vpi_automatic_validate(talos_rt_context *context,
                                                uint64_t reference,
                                                uint64_t bitWidth) noexcept;
talos_rt_status
talos_rt_vpi_automatic_read(talos_rt_context *context, uint64_t reference,
                            uint64_t bitOffset, uint64_t bitWidth,
                            uint8_t *outValue, uint8_t *outUnknown) noexcept;

// Query-only access to a complete stable state reference, including design
// and static roots. Invalid extents never use executable fallback bits.
talos_rt_status talos_rt_vpi_state_validate(talos_rt_context *context,
                                            uint64_t reference,
                                            uint64_t bitWidth) noexcept;
talos_rt_status talos_rt_vpi_state_read(talos_rt_context *context,
                                        uint64_t reference, uint64_t bitOffset,
                                        uint64_t bitWidth, uint8_t *outValue,
                                        uint8_t *outUnknown) noexcept;

struct NativeAutomaticState {
  struct CandidateRoot {
    uint64_t byteOffset;
    uint32_t allowedKinds;
  };
  uint64_t bitWidth = 0;
  talos_rt_process_instance_v1 *owner = nullptr;
  uint64_t designOwner = 0;
  /// Whether one of the references is still that of the owner. Code outside of
  /// a process owns a state without an ID.
  bool ownerHeld = true;
  uint64_t referenceCount = 1;
  std::vector<uint8_t> value;
  std::vector<uint8_t> unknown;
  talos_rt_object_v1 *managedValue = nullptr;
  bool managedRootRegistered = false;
  std::vector<uint64_t> managedRootByteOffsets;
  std::vector<CandidateRoot> candidateRootByteOffsets;

  void endOwnership() {
    owner = nullptr;
    designOwner = 0;
    ownerHeld = false;
  }
};

struct EventState {
  uint64_t generation = 0;
  uint64_t lastTriggeredTime = 0;
  bool expirationPending = false;

  /// Records a trigger at `time`. Returns whether it begins the triggered
  /// state, which then lasts for the rest of the time step (IEEE 1800-2023
  /// 15.5.3).
  bool trigger(uint64_t time) {
    bool begins = generation == 0 || lastTriggeredTime != time;
    if (++generation == 0)
      generation = 1;
    lastTriggeredTime = time;
    return begins;
  }
};

struct InertialDriverSite {
  uint64_t codeUnit = 0;
  uint32_t component = 0;
  bool pathStorage = false;

  bool operator==(const InertialDriverSite &other) const {
    return codeUnit == other.codeUnit && component == other.component &&
           pathStorage == other.pathStorage;
  }
};

struct InertialDriverSiteHash {
  size_t operator()(const InertialDriverSite &site) const {
    uint64_t mixed = site.codeUnit ^
                     (uint64_t{site.component} + UINT64_C(0x9e3779b97f4a7c15) +
                      (site.codeUnit << 6) + (site.codeUnit >> 2));
    mixed ^= uint64_t{site.pathStorage} * UINT64_C(0xd6e8feb86659fd93);
    return static_cast<size_t>(mixed);
  }
};

enum class InertialDecision { Keep, Replace, Reject, Schedule };

// IEEE 1800-2023 10.3.3, lines 15988-15993, 16007-16010.
inline InertialDecision decideInertial(bool pending, bool same, bool changed) {
  if (same)
    return InertialDecision::Keep;
  if (!changed)
    return InertialDecision::Reject;
  return pending ? InertialDecision::Replace : InertialDecision::Schedule;
}

struct InertialDriverPending {
  uint64_t destination = UINT64_MAX;
  uint64_t width = 0;
  std::vector<uint8_t> value;
  std::vector<uint8_t> unknown;
  uint64_t remaining = 0;
  uint64_t secondDestination = UINT64_MAX;
  std::vector<uint8_t> secondValue{};
  std::vector<uint8_t> secondUnknown{};
};

// The last transition is a property of the source, independent of the
// number and activation times of writers to the destination (30.5.3).
struct PathSourceChange {
  uint64_t time = 0;
  bool valid = false;
  bool edge = false;
  bool guard = false;
};

struct ProceduralSpecifyPathInput {
  std::vector<PathSourceChange> changes;
  uint32_t staticID = 0;
  uint64_t handle = UINT64_MAX;
  uint64_t low = 0;
  uint64_t width = 0;
  uint64_t lsb = 0;
};

struct ProceduralSpecifyPathRule {
  std::vector<ProceduralSpecifyPathInput> inputs;
  uint64_t outputLow = 0;
  uint64_t outputWidth = 0;
  uint32_t flags = 0;
  uint64_t conditionObserverID = 0;
  std::vector<talos_rt_computed_capture_v1> conditionCaptures;
  bool nativeCondition = false;
  std::array<uint64_t, 12> delays{};
  std::array<uint64_t, 12> pulseReject{};
  std::array<uint64_t, 12> pulseError{};
  unsigned condition() const {
    return (flags & TALOS_RT_PROCEDURAL_PATH_CONDITION_MASK) >>
           TALOS_RT_PROCEDURAL_PATH_CONDITION_SHIFT;
  }
  unsigned edge() const {
    return (flags & TALOS_RT_PROCEDURAL_PATH_EDGE_MASK) >>
           TALOS_RT_PROCEDURAL_PATH_EDGE_SHIFT;
  }
};

struct PathTiming {
  uint64_t due, reject, error;
  uint32_t flags;
};

// One live event costs no allocation. Only a pulse train needs more room.
// A calendar entry can cover several bits of the same assignment.
struct ProceduralPathBit {
  struct Event {
    uint64_t due = 0, id = 0;
    uint8_t symbol = 0;
    // A resolved net carries the complete strength range across a delay.
    uint16_t strengths = 0;
  };
  Event first;
  std::unique_ptr<std::deque<Event>> more;

  bool empty() const { return !first.id; }
  Event &last() { return more ? more->back() : first; }
  const Event &last() const { return more ? more->back() : first; }
  template <class Visit> void forEach(Visit visit) const {
    if (empty())
      return;
    visit(first);
    if (more)
      for (const Event &event : *more)
        visit(event);
  }
  uint8_t target(uint8_t visible) const {
    return empty() ? visible : last().symbol;
  }
  bool deliver(uint64_t id, uint8_t &symbol) {
    if (empty() || first.id != id)
      return false;
    symbol = first.symbol;
    if (!more) {
      first = {};
    } else {
      first = more->front();
      more->pop_front();
      if (more->empty())
        more.reset();
    }
    return true;
  }
  Event pop() {
    Event event = last();
    if (!more) {
      first = {};
    } else {
      more->pop_back();
      if (more->empty())
        more.reset();
    }
    return event;
  }
  void push(Event event) {
    if (empty()) {
      first = event;
      return;
    }
    if (!more)
      more = std::make_unique<std::deque<Event>>();
    more->push_back(event);
  }

  // The trailing edge supplies both limits (30.7). Filter before publishing
  // even when the deadline is now. A rejected excursion exposes its previous
  // target. Keep a different endpoint and check its new neighbor too.
  template <class Cancel, class Schedule>
  void update(uint64_t now, uint8_t visible, uint8_t next,
              std::optional<PathTiming> timing, Cancel cancel,
              Schedule schedule) {
    if (target(visible) == next)
      return;
    auto emit = [&](uint64_t due, uint8_t symbol) {
      uint64_t id = schedule(due, symbol);
      if (due > now)
        push({due, id, symbol});
    };
    if (!timing) {
      while (!empty())
        cancel(pop());
      emit(now, next);
      return;
    }
    auto [due, reject, error, flags] = *timing;
    while (!empty()) {
      auto lead = last().due;
      bool detect = flags & TALOS_RT_PROCEDURAL_PATH_PULSE_ON_DETECT;
      bool show = flags & TALOS_RT_PROCEDURAL_PATH_PULSE_SHOW_CANCELLED;
      // Figure 30-9 also shows an on-detect X for coincident dates.
      bool reversed = due < lead || (due == lead && show && detect);
      if (!reversed && due - lead >= error)
        break;
      cancel(pop());
      if (reversed ? show : due - lead >= reject) {
        uint64_t start = detect ? now : std::min(lead, due);
        due = std::max(lead, due);
        // An earlier X masks all pending changes inside its interval.
        while (!empty() && last().due >= start)
          cancel(pop());
        emit(start, 2);
        break;
      }
      if (target(visible) == next)
        return;
    }
    emit(due, next);
  }
};

/// The place of an update among all that are queued: updates take place in the
/// order of their numbers (IEEE 1800-2023 4.6(b), 10.4.2). Only UpdateOrder
/// makes one, so no queue can take an update without asking for what generated
/// code has captured before.
class UpdateNumber {
  uint64_t number = 0;
  explicit UpdateNumber(uint64_t number) : number(number) {}
  friend class UpdateOrder;

public:
  UpdateNumber() = default;
  operator uint64_t() const { return number; }
};

/// The sources that reach a net in a network of switches, with the nets on
/// their way (IEEE 1800-2023 28.8, 28.12). A module path and a net with a delay
/// pass on such a record from the time when they took their value.
struct SwitchRoutes {
  /// The reduction of a link between two sides of one net. Others are those of
  /// NetPassComponent::ReachableSource.
  static constexpr uint8_t sameNet = 6;
  struct Drive {
    uint32_t node;
    uint16_t strengths;
    bool operator==(const Drive &other) const {
      return node == other.node && strengths == other.strengths;
    }
  };
  struct Charge {
    uint32_t node;
    uint16_t strengths;
    uint8_t level;
    uint8_t capacity;
    bool operator==(const Charge &other) const {
      return node == other.node && strengths == other.strengths &&
             level == other.level && capacity == other.capacity;
    }
  };
  /// Conducts from `source` to `node`.
  struct Link {
    uint32_t node;
    uint32_t source;
    uint8_t definiteReduction;
    uint8_t possibleReduction;
    bool directed = false;
    bool operator==(const Link &other) const {
      return node == other.node && source == other.source &&
             definiteReduction == other.definiteReduction &&
             possibleReduction == other.possibleReduction &&
             directed == other.directed;
    }
  };
  /// Places in PathSwitchNetwork::nodes. The net itself comes first. The lists
  /// below name the nodes by their position here and are sorted by node.
  std::vector<uint32_t> nodes;
  std::vector<Drive> drives;
  std::vector<Charge> charges;
  std::vector<Link> links;
  bool operator==(const SwitchRoutes &other) const {
    return nodes == other.nodes && drives == other.drives &&
           charges == other.charges && links == other.links;
  }
};
using SwitchRoutesRef = std::shared_ptr<const SwitchRoutes>;

/// A network of switches in which a module with a path has a switch at the
/// output (IEEE 1800-2023 28.8, 30.6). A net with such an output has a second
/// node, the inside of the output, with the drivers and switches of the module.
/// The path leads from the inside to the outside. The inside sees the outside
/// without a delay, but not what came over its own path.
struct PathSwitchNetwork {
  static constexpr uint32_t none = UINT32_MAX;
  struct Device {
    uint32_t source;
    uint32_t passSwitchId;
    bool controlled;
    bool resistive;
    bool directed;
  };
  struct Node {
    uint64_t root;
    /// The node around an inside.
    uint32_t outer = none;
    uint8_t resolution = 0;
    /// Whether a delayed MOS switch reads this node.
    bool hasDelayedMosSource = false;
    /// Indices into the drivers of the root, and MOS switches with a delay.
    std::vector<size_t> drivers;
    std::vector<uint64_t> delayedDevices;
    std::vector<Device> devices;
    /// The outputs that lead to this node.
    std::vector<uint32_t> outputs;
  };
  struct OutDevice {
    uint32_t target;
    uint32_t deviceIndex;
  };
  struct Output {
    uint32_t node;
    /// The node whose `outputs` list holds this output.
    uint32_t target = none;
    size_t dest;
    uint64_t bit;
    /// What the path passes on now, and what it took last.
    SwitchRoutesRef visible;
    SwitchRoutesRef requested;
    /// By the number of the waiting change.
    std::vector<std::pair<uint64_t, SwitchRoutesRef>> pending;
  };
  struct DirtySeed {
    uint32_t node;
    /// Joined class of this node is avoided during forward propagation, or
    /// none.
    uint32_t avoid = none;
    /// Whether propagation may continue past a delayed root node.
    bool passThrough = false;
  };
  /// The roots of the component in their order, then the insides.
  std::vector<Node> nodes;
  /// An output comes after those that it depends on, except on a ring.
  std::vector<Output> outputs;
  /// Precomputed forward consumers without crossing path outputs.
  std::vector<std::vector<uint32_t>> innerReaders;
  std::vector<std::vector<OutDevice>> deviceReaders;
  std::vector<std::vector<uint32_t>> nodeOutputs;
  /// For each root index: the root node itself and all of its inside nodes.
  std::vector<std::vector<uint32_t>> rootAndInsides;
  /// By root: what a net with a delay passes on.
  std::vector<SwitchRoutesRef> held;
  bool hasCharge = false;
  /// The most nets and devices in one of these records. Their number can grow
  /// with that of all routes through a mesh, which has no useful bound.
  size_t mostRoutes = 0;
  /// Cached joined equivalence classes (valid while controls and forces hold).
  std::vector<uint32_t> joined;
  uint64_t lastForceBitCount = 0;
  /// Incremental settlement state for the next settlePathNetwork call.
  bool dirtyAll = true;
  bool explicitSeed = false;
  std::vector<DirtySeed> dirtySeeds;
};

struct ProceduralSpecifyPathDest {
  uint32_t staticID = 0;
  uint64_t rootHandle = UINT64_MAX;
  uint64_t width = 0;
  std::vector<ProceduralPathBit> transitions;
  std::vector<ProceduralSpecifyPathRule> rules;
  // The rules of each output bit, in order: those of bit b are
  // bitRules[firstBitRule[b]] up to bitRules[firstBitRule[b + 1]]. Built at the
  // first use after a registration.
  std::vector<uint32_t> firstBitRule;
  std::vector<uint32_t> bitRules;
  // Whether there can be an ifnone path; exact once the index exists.
  bool hasFallback = true;
  void indexRules();
  // Present on a module output net. Different scopes can share one
  // collapsed net while contributing separate module delays (30.6).
  struct NetBit {
    uint64_t root = UINT64_MAX;
    uint16_t visible = 0;
    uint16_t requested = 0;
    // Set if the output belongs to a PathSwitchNetwork.
    PathSwitchNetwork::Output *output = nullptr;
  };
  std::vector<NetBit> net;
  std::vector<talos_rt_path_source_v1> sources;
  // The number of the module of the path, or UINT64_MAX.
  uint64_t module = UINT64_MAX;
};

std::optional<PathTiming>
selectProceduralPath(talos_rt_context *context,
                     ProceduralSpecifyPathDest &dest, uint64_t bit,
                     uint8_t from, uint8_t target);

struct NetDriverBit;
struct NetPathRoot {
  // Each raw driver or nested output contributes once to a resolution.
  // `delayedDevices` are keys of NetAliasCache::delayedMosEdges.
  struct Inputs {
    std::vector<size_t> drivers;
    std::vector<size_t> children;
    std::vector<uint64_t> delayedDevices;
  };
  struct Stage {
    size_t dest;
    uint64_t bit;
    Inputs inputs;
  };
  // Nested stages come before those that contain them.
  std::vector<Stage> stages;
  Inputs outside;
  // The drivers of the root, and how drives of equal strength resolve.
  const NetDriverBit *drivers = nullptr;
  uint8_t resolution = 0;
  // What a wire takes over from the only drive that it has, if no force, put or
  // delay of its own can change that.
  const uint16_t *onlyDrive = nullptr;
  bool fourState = false;
};

struct SDFState;

struct ProceduralSpecifyPathState {
  // Null before the first call. A design has one table.
  std::shared_ptr<SDFState> sdf;
  // SDF references the root initializer's ordered registrations. Keep
  // indices stable even as another declaration grows a destination.
  std::vector<std::pair<size_t, size_t>> registrations;
  std::unordered_map<uint64_t, size_t> netSites;
  std::unordered_map<uint64_t, NetPathRoot> netRoots;
  // Whether some NetPassComponent has a PathSwitchNetwork.
  bool hasSwitchNetworks = false;
  bool boundNets = false;
  struct SourceRef {
    size_t destIndex = 0;
    size_t ruleIndex = 0;
    size_t inputIndex = 0;
  };
  std::vector<ProceduralSpecifyPathDest> dests;
  std::vector<uint32_t> destIndexByStaticID;
  std::vector<uint8_t> sourceBitmap;
  std::vector<std::vector<SourceRef>> sourceRefsByStaticID;
  std::vector<uint32_t> sourceStaticIDs;
  bool isSource(uint32_t staticID) const {
    return staticID < sourceBitmap.size() && sourceBitmap[staticID] != 0;
  }
  ProceduralSpecifyPathDest *findDest(uint32_t staticID) {
    if (staticID >= destIndexByStaticID.size())
      return nullptr;
    uint32_t index = destIndexByStaticID[staticID];
    return index == UINT32_MAX ? nullptr : &dests[index];
  }
};

struct SwitchNetRecord;
using SwitchNetView = std::vector<std::shared_ptr<const SwitchNetRecord>>;

struct InertialNetPending {
  bool value = false;
  bool unknown = false;
  bool chargeDecay = false;
  // The resolved value that selected the delay. With two states `value` holds
  // its z and x as 0.
  bool delayValue = false;
  bool delayUnknown = false;
  uint16_t switchStrengths = 0;
  uint32_t delayedRootId = UINT32_MAX;
  uint64_t sequence = 0;
  // Of a root in a cyclic or path switch network: what it passes on then.
  SwitchNetView switchView;
  SwitchRoutesRef routes;
};

struct NativeStaticState {
  uint64_t bitOffset = 0;
  uint64_t bitWidth = 0;
};

struct NativeStaticStateRange {
  uint64_t bitOffset = 0;
  uint64_t bitEnd = 0;
  uint64_t prefixEnd = 0;
  uint32_t id = 0;
};

// For a bounded source whose static destinations are all change-sensitive
// clock-kernel rows, map its changed bits to a local bitmap of those rows.
// Arming remains a property of the live process at each FIFO publication.
struct PackedNBAChangeMap {
  struct Root {
    uint64_t all = 0;
    size_t firstWord = 0, words = 0;
  };
  struct Word {
    uint64_t all = 0;
    size_t firstMask = 0, masks = 0;
    size_t run = 1;
  };
  struct Mask {
    uint64_t bits, rows;
  };
  std::vector<Root> roots;
  std::vector<Word> words;
  std::vector<Mask> masks;
  uint64_t publications = 0;
};

// The generated per-root unknown summary
// (talos_rt_v1_native_state_bind_unknown_summary), which generated code
// tests directly. With TALOS_RT_VERIFY_UNKNOWN_SUMMARY set, scheduler steps
// and refreshes check the root of every clear bit against its pattern.
struct NativeUnknownSummary {
  uint64_t *generated = nullptr;
  const uint8_t *plane = nullptr;
  uint64_t planeBits = 0;
  std::vector<talos_rt_native_unknown_root_v1> roots;
  std::vector<uint64_t> patterns;
  // Root indices sorted by bit offset; roots are disjoint.
  std::vector<uint32_t> byOffset;
  uint32_t lastWriteRoot = UINT32_MAX;
  // Per root, the 64-bit chunk where the last refresh found it differing from
  // its pattern (bit = UINT64_MAX if none) and the pattern cursor for it.
  struct Mismatch {
    uint64_t bit = UINT64_MAX;
    uint32_t cursor = 0;
  };
  std::vector<Mismatch> mismatches;
  bool verify = false;
  // Reported with TALOS_RT_SIGNAL_DIAGNOSTICS.
  uint64_t refreshes = 0, rescans = 0, cleared = 0, markedAll = 0,
           markedRoots = 0;
};

// Static transitions merged while one statement executes as one event; see
// talos_rt_v1_scheduler_publication_batch_begin. The window covers
// kWindowBits root-relative bits from windowLow plus one word of overhang.
// changed/posedge/negedge accumulate the OR of every write; old* holds each
// bit before its first write and new* its latest value.
struct PublicationBatch {
  static constexpr uint64_t kWindowWords = 1024;
  static constexpr uint64_t kWindowBits = kWindowWords * 64;
  enum Plane : unsigned {
    Changed,
    Posedge,
    Negedge,
    Seen,
    OldValue,
    OldUnknown,
    NewValue,
    NewUnknown,
    PlaneCount
  };
  uint32_t depth = 0;
  bool merging = false;
  bool flushing = false;
  uint32_t staticID = 0; // zero while the window is empty
  uint64_t logicalProcessToken = 0;
  uint64_t logicalProcessParent = 0;
  uint64_t originProcess = 0;
  const talos_rt_context *aotContext = nullptr;
  uint64_t rootWidth = 0;
  uint64_t windowLow = 0;
  uint64_t touchedLow = 0;
  uint64_t touchedHigh = 0;
  std::vector<uint64_t> words; // PlaneCount planes of kWindowWords + 1
  uint64_t *plane(Plane plane) {
    return words.data() + plane * (kWindowWords + 1);
  }
};

// Reuse the existing conditional-commit discriminator: ordinary NBAs take
// the original None fast path without a separate power-feature check.
enum class NBACommitGuard : uint8_t {
  None,
  ProceduralPath,
  ProceduralDelivery,
  NetDelivery,
  PowerFirst,
  PowerSecond
};

struct ScheduledNBA {
  std::shared_ptr<const SAIFCause> saifCause;
  uint64_t saifInputTime = 0;
  UpdateNumber sequence;
  // The top-level logical process whose statement or deferred action scheduled
  // this update, for TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES (9.2.2.2.1).
  uint64_t process = 0;
  uint64_t dueTime = 0;
  uint64_t clockingOutput = UINT64_MAX;
  uint32_t execRegion = TALOS_RT_REGION_NBA;
  uint32_t retainedAutomaticID = 0;
  uint8_t *valuePlane = nullptr;
  uint8_t *unknownPlane = nullptr;
  uint64_t planeBitCount = 0;
  uint64_t bitOffset = 0;
  uint64_t bitWidth = 0;
  // A bounded ordinary packed capture can reuse its validated address at
  // commit. A detached image or an intervening override uses normal replay.
  uint64_t packedPlaneBit = UINT64_MAX;
  bool stringValue = false;
  bool driver = false;
  bool deferDriverResolution = false;
  bool forceDriverResolution = false;
  bool publishDriverTransition = false;
  bool managedValue = false;
  bool inlinePacked = false;
  // Set only for an immediate scalar captured against the installed shared
  // image. Releasing that plan clears the binding on every remaining record.
  uint32_t packedStaticState = 0;
  talos_rt_string_v1 rootedString = 0;
  talos_rt_object_v1 *rootedManaged = nullptr;
  uint64_t inlineValue = 0;
  uint64_t inlineUnknown = 0;
  std::vector<uint8_t> value;
  std::vector<uint8_t> unknown;
  InertialDriverSite inertialSite{UINT64_MAX, 0, false};
  NBACommitGuard commitGuard = NBACommitGuard::None;
  // A captured store can retain the offset of its static root. A net
  // delivery uses the first affected bit and the count of live bits.
  uint64_t pathStart = UINT64_MAX;
  uint64_t livePathBits = 0;
  uint64_t inertialNetBit = UINT64_MAX;
  uint64_t inertialNetGroup = UINT64_MAX;
  bool inertialNetChargeDecay = false;
  bool cancelled = false;
  bool continuousUpdate = false;

  uint8_t powerGuardHalf() const {
    if (commitGuard == NBACommitGuard::PowerFirst)
      return 1;
    return commitGuard == NBACommitGuard::PowerSecond ? 2 : 0;
  }
};

bool prepareProceduralPathUpdate(talos_rt_context *context,
                                 ScheduledNBA &update);

// Path events enter through Active even when their commit is an NBA.
struct InertialKey {
  uint64_t time, sequence;
  uint32_t region = TALOS_RT_REGION_ACTIVE;

  bool operator<(const InertialKey &other) const {
    if (region != other.region)
      return region < other.region;
    return time != other.time ? time < other.time : sequence < other.sequence;
  }
};
using InertialCalendar = std::map<InertialKey, ScheduledNBA>;

void cancelPathEvent(talos_rt_context *context, ProceduralPathBit::Event event,
                     uint64_t handle = UINT64_MAX, uint8_t next = 0);
ScheduledNBA *allocatePathDelivery(talos_rt_context *context, uint64_t due);
// Removes the pending changes of module paths on net bits [start, start + width),
// or only those after `after`.
bool cancelNetPathTarget(talos_rt_context *context, uint64_t start,
                         uint64_t width, std::optional<uint64_t> after);
// Records the strengths with which the nets with a delay start, for a design
// that can show them: those of the drives that the root initializer left.
bool holdInitialNetStrengths(talos_rt_context *context);
// A net with a delay took its value: it now passes on `routes`.
void holdSwitchRoutes(talos_rt_context *context, uint64_t root,
                      SwitchRoutesRef routes);
bool deliverNetPath(talos_rt_context *context, ScheduledNBA &event,
                    bool &changed);

template <typename Calendar>
inline auto firstInRegion(Calendar &calendar, uint32_t region) {
  auto it = region == TALOS_RT_REGION_ACTIVE
                ? calendar.begin()
                : calendar.lower_bound({0, 0, region});
  return it != calendar.end() && it->first.region == region ? it
                                                            : calendar.end();
}

// Time advancement must consider both queues, regardless of eligibility.
inline auto earliestInertial(const InertialCalendar &calendar) {
  auto first = calendar.begin();
  if (first != calendar.end() &&
      first->first.region == TALOS_RT_REGION_ACTIVE &&
      calendar.rbegin()->first.region == TALOS_RT_REGION_REACTIVE) {
    auto reactive = firstInRegion(calendar, TALOS_RT_REGION_REACTIVE);
    if (reactive->first.time < first->first.time ||
        (reactive->first.time == first->first.time &&
         reactive->first.sequence < first->first.sequence))
      return reactive;
  }
  return first;
}

// The converted RHS survives cancellation and delivery. The calendar owns
// the first leaf of a pending update, including the common scalar case.
struct ContinuousAssignmentState {
  std::vector<ScheduledNBA> sample;
  std::optional<InertialCalendar::iterator> event;
  std::vector<ScheduledNBA> additional;
};

// IEEE 1801-2018 9.7.3: qualify a retained update at its actual NBA commit,
// before either backing or visible data can publish a transition. The two
// adjacent entries share one decision, making one register update atomic.
struct PowerNBACondition {
  const uint8_t *globalValue = nullptr;
  uint64_t globalBitCount = 0;
  talos_rt_power_nba_guard_v1 guard{};
  bool checked = false, allowed = false;
  uint8_t pending = 3;
};
struct PowerNBAFeatureState {
  std::unordered_map<uint64_t, PowerNBACondition> conditions;
};

struct StaticNBAAccumulator {
  StaticNBAAccumulator() = default;
  StaticNBAAccumulator(const StaticNBAAccumulator &) = delete;
  StaticNBAAccumulator &operator=(const StaticNBAAccumulator &) = delete;
  StaticNBAAccumulator(StaticNBAAccumulator &&) = default;
  StaticNBAAccumulator &operator=(StaticNBAAccumulator &&) = default;

  uint8_t *valuePlane = nullptr;
  uint8_t *unknownPlane = nullptr;
  uint64_t planeBitCount = 0;
  uint32_t execRegion = TALOS_RT_REGION_NBA;
  uint64_t sequence = 0;
  bool valid = false;
  // The preceding runtime root staged this round. Only for the guards,
  // never for deciding commit order (IEEE 1800-2023 4.6(b)).
  uint32_t previousPending = UINT32_MAX;
  // Disjoint slices of the plan's zero-initialized accumulator storage.
  // Two-state models use an implicit zero plane for unknown bits.
  struct Words {
    uint64_t *first = nullptr;
    size_t count = 0;
    size_t size() const { return count; }
    uint64_t *data() { return first; }
    const uint64_t *data() const { return first; }
    uint64_t *begin() { return first; }
    const uint64_t *begin() const { return first; }
    uint64_t *end() { return count ? first + count : first; }
    const uint64_t *end() const { return count ? first + count : first; }
    uint64_t &operator[](size_t i) { return first[i]; }
    uint64_t operator[](size_t i) const { return first[i]; }
  };
  Words value;
  CanonicalPlane unknown;
  Words writeMask;
  // Staged bits rewritten with a different value since the last barrier.
  // The merge keeps only the final value; the commit reports these bits as
  // changed so change waiters still see a round trip (IEEE 1800-2017 4.6(b)).
  Words transient;
  Words changed;
  Words posedge;
  Words negedge;
};

struct ScheduledManagedNBA {
  UpdateNumber sequence;
  // The logical process that executed the assignment.
  uint64_t process = 0;
  uint64_t dueTime = 0;
  uint32_t execRegion = TALOS_RT_REGION_NBA;
  talos_rt_object_v1 *destination = nullptr;
  uint64_t offset = 0;
  uint64_t planeSize = 0;
  bool referencePath = false;
  std::vector<uint8_t> value;
  std::vector<uint8_t> unknown;
  // Empty for a whole-property update; otherwise the bits it replaces.
  std::vector<uint8_t> mask;
  std::vector<talos_rt_object_v1 *> managedValues;
};

struct ScheduledDesignNBA {
  std::shared_ptr<const SAIFCause> saifCause;
  uint64_t saifInputTime = 0;
  UpdateNumber sequence;
  uint64_t process = 0;
  uint64_t dueTime = 0;
  uint32_t execRegion = TALOS_RT_REGION_NBA;
  uint32_t handleKind = 0;
  int64_t begin = 0;
  int64_t start = 0;
  int64_t end = 0;
  uint64_t bitWidth = 0;
  bool stringValue = false;
  talos_rt_string_v1 rootedString = 0;
  std::vector<uint64_t> value;
  std::vector<uint64_t> unknown;
};

struct ScheduledDesignEvent {
  UpdateNumber sequence;
  uint64_t dueTime = 0;
  uint32_t execRegion = TALOS_RT_REGION_NBA;
  uint64_t stableID = 0;
  uint32_t retainedAutomaticID = 0;
};

struct ScheduledPassSwitchEvent {
  uint32_t passSwitchID = UINT32_MAX;
  uint8_t state = 0;
  uint64_t delayedMosEdge = UINT64_MAX;
  uint16_t strengths = 0;
};

using ScheduledPassSwitchEvents =
    std::map<std::pair<uint64_t, uint64_t>, ScheduledPassSwitchEvent>;

struct DelayedPassSwitchPending {
  ScheduledPassSwitchEvents::iterator event;
  uint8_t state = 0;
};

struct DelayedMosPending {
  ScheduledPassSwitchEvents::iterator event;
  uint16_t strengths = 0;
};

struct MosDelaySource {
  uint64_t offset = 0;
  uint32_t width = 0;
  uint32_t flags = 0;
  uint64_t scale = 0, quantum = 0;
};

struct DelayedMosControl {
  MosDelaySource source;
  const talos_rt_observer_descriptor_v1 *evaluator = nullptr;
  uint8_t state = 3;
  std::array<uint64_t, 3> delays{};
};

struct DesignActivation {
  uint32_t function = 0;
  uint32_t continuation = 0;
  std::vector<uint8_t> frame;
  uint64_t scratchOffset = 0;
  uint64_t scratchSize = 0;
  uint32_t scheduleRank = UINT32_MAX;
  size_t controlDepth = 0;
  uint64_t vpiFrameDepth = 0;
  uint64_t vpiSourceCallID = 0;
  // For a suspended caller: the first automatic state id the frames it called
  // can own. UINT32_MAX when unknown.
  uint32_t automaticWatermark = UINT32_MAX;
};

struct ScheduledDesignTask {
  ProcessSlotRuns slotRuns;
  uint64_t id = 0;
  uint64_t parent = 0;
  uint64_t originProcess = 0;
  uint64_t programOwner = 0;
  uint64_t initializationRandomScope = 0;
  uint32_t function = 0;
  uint32_t continuation = 0;
  std::vector<DesignActivation> callers;
  std::vector<uint64_t> controls;
  std::vector<uint8_t> frame;
  uint64_t scratchOffset = 0;
  uint64_t scratchSize = 0;
  uint64_t observedEpoch = 0;
  uint64_t wakeTime = 0;
  uint64_t waitOffset = 0;
  uint64_t waitSize = 0;
  std::vector<uint64_t> waitGenerations;
  uint32_t waitOrderIndex = 0;
  std::vector<std::unique_ptr<SignalSubscription>> signalSubscriptions;
  std::unique_ptr<SignalWaitLatch> signalLatch;
  uint32_t suspendKind = TALOS_RT_SUSPEND_NONE;
  uint32_t phase = 0;
  uint32_t homeRegion = TALOS_RT_REGION_ACTIVE;
  uint32_t scheduleRank = UINT32_MAX;
  uint32_t queuedRegion = 0;
  // See ScheduledProcess::observedResumption.
  ObservedResumption observedResumption = ObservedResumption::Ordinary;
  bool postObserved() const {
    return observedResumption == ObservedResumption::Post;
  }
  // See ScheduledProcess::activeHandoff.
  bool activeHandoff = false;
  bool atActiveHandoff() const {
    return started && suspendKind == TALOS_RT_SUSPEND_DELAY && activeHandoff;
  }
  // See ScheduledProcess::forked.
  bool forked = false;
  uint64_t insertionSequence = 0;
  uint64_t waitSequence = 0;
  RandomStream random{};
  bool started = false;
  bool urgent = false;
  bool terminated = false;
  bool signalTriggered = false;
  bool waitOrderReady = false;
  bool waitOrderFailed = false;
  bool startupProcess = false;
  bool detachedRandom = false;
  bool prioritySignal = false;
  bool explicitlySuspended = false;
  bool computedObserverWaitRegistered = false;
  // See ScheduledProcess::postponedObserverWait.
  bool postponedObserverWait = false;
  // The task's last wait was not proven (designWaitProven); the context counts
  // it in unprovenDesignTasks until the next wait begins or the task ends.
  bool unprovenWait = false;
  // See kFinalProcedureOrderingRegion.
  bool finalProcedure = false;
  uint64_t vpiSourceCallID = 0;
  // See ScheduledProcess::computedExtraReads.
  std::vector<std::vector<uint64_t>> computedExtraReads;
};

// The generated sampler ranks precede the qualifier. Post-Observed
// resumptions use UINT32_MAX.
inline constexpr uint32_t kObservedEndSchedulerRank = UINT32_MAX - 1;

/// The scheduler rank that orders a queued process or design task within its
/// region. IEEE 1800-2023 9.4.2.4, 14.10: a post-Observed resumption executes
/// in the first iteration of its home region after the Observed region, so it
/// follows the other work queued with Observed, such as clocking-block input
/// samples.
template <typename Process>
inline uint32_t talos_rt_scheduler_rank(const Process &process) {
  if (process.observedResumption != ObservedResumption::Ordinary &&
      process.queuedRegion == TALOS_RT_REGION_OBSERVED)
    return process.postObserved() ? UINT32_MAX : kObservedEndSchedulerRank;
  return process.scheduleRank;
}

// IEEE 18.14.1 startup streams, allocated only when a compiled lexical scope
// is entered. The synthetic root process retains its separate legacy stream.
struct InitializationRandomScopes {
  struct SourceStreams {
    struct State {
      RandomStream stream;
      // The initialization stream before the draw, and the copy that a spawn
      // draws from.
      RandomStream parent;
      RandomStream spawnParent;
    };
    struct Binding {
      uint64_t token;
      uint64_t logicalProcess;
      RandomStream *previous;
    };
    std::map<uint64_t, State> states;
    std::vector<RandomStream *> bySource;
    std::vector<Binding> bindings;
    uint64_t nextToken = 1;
  };
  std::unique_ptr<SourceStreams> sourceStreams;
  struct Activation {
    uint64_t token;
    uint64_t previousScope;
    uint64_t previousProcess;
    uint64_t previousParent;
    RandomStream *previousRandom;
  };
  // Map nodes keep saved stream pointers stable across nested scope entries.
  std::map<uint64_t, RandomStream> streams;
  std::vector<Activation> activations;
  uint64_t activeScope = 0;
  uint64_t nextToken = 1;
};

// Cold, bytecode-only scheduler state for a large direct-signal publication
// cohort. The generic scheduler owns no instance of this state until more
// than a small candidate set becomes ready at once.
struct DesignReadyCohortEntry {
  uint64_t id = 0;
  uint32_t region = UINT32_MAX;
  uint32_t rank = UINT32_MAX;
  uint64_t insertionSequence = UINT64_MAX;
};

inline constexpr size_t minCachedDesignSignalCohort = 16;

struct DesignReadyCohortState {
  // Min-heap of ordinary starts and direct CHANGE/EDGE resumes. Every
  // other readiness source stays on the general scan.
  std::vector<DesignReadyCohortEntry> ready;
  // Candidates outside the homogeneous direct-signal batch are rescanned
  // exactly on every cached selection and compared with the cached head.
  std::vector<uint64_t> slowCandidates;
  // Direct wakes append to the poll set. Consume that suffix at selection.
  size_t pendingWakes = 0;
  bool canExtend = false;
  uint64_t selectionGeneration = 0;
  uint64_t schedulerTime = 0;
  uint64_t nextDesignTaskID = 0;
  size_t suppressedCandidateHighWater = 0;
  bool runningFinals = false;
  bool valid = false;
  bool suppressed = false;
  // Once a batch with ready work is rejected, tie order follows the live poll
  // set until structural invalidation, even while a later batch is indexed.
  bool requiresLivePollOrder = false;
};

struct ElementWatches;
struct ElementWatchesDeleter {
  void operator()(ElementWatches *watches) const;
};

struct SignalSubscriptionBucketKey {
  uint32_t kind = 0;
  uint32_t id = 0;
  int64_t page = 0;

  bool operator==(const SignalSubscriptionBucketKey &other) const {
    return kind == other.kind && id == other.id && page == other.page;
  }
};

struct SignalSubscriptionBucketKeyHash {
  size_t operator()(const SignalSubscriptionBucketKey &key) const {
    size_t hash =
        std::hash<uint64_t>{}((uint64_t{key.kind} << 32) | uint64_t{key.id});
    size_t page = std::hash<int64_t>{}(key.page);
    return hash ^ (page + size_t{0x9e3779b9} + (hash << 6) + (hash >> 2));
  }
};

// A counting membership filter for signal objects. Collisions only cause an
// extra exact bucket lookup; zero proves that no page of the object is watched.
// Fixed size also bounds memory when stable handles have sparse, large IDs.
inline size_t signalSubscriptionObjectFilterIndex(uint32_t kind, uint32_t id) {
  return (id ^ (kind * uint32_t{0x9e3779b9})) & 255;
}

struct SignalSubscriptionBucketSlot {
  SignalSubscriptionBucketKey key;
  size_t bucketIndex = 0;
};

struct SignalSubscriptionBucketEntry {
  SignalSubscription *subscription = nullptr;
  size_t slotIndex = 0;
};

struct SignalSubscription {
  enum Target : uint8_t {
    NativeDirectWait,
    DesignDirectWait,
    NativeComputedWait,
    DesignComputedWait,
    NativeManagedWait,
    DesignManagedWait,
    VPIValueChange,
    // A variable that holds a container with watched elements.
    ContainerVariable,
  };

  uint64_t stableID = 0;
  uint64_t bitWidth = 0;
  uint64_t lastExaminedSequence = 0;
  uint64_t waiterToken = 0;
  uint32_t edge = 0;
  Target target = NativeDirectWait;
  bool suppressActiveSelf = false;
  bool outsideStaticFanout = false;
  // Kept through a delay of its process (releaseSignalWaitForDelay): its latch
  // is disarmed and a bucket holding only parked entries is left out of the
  // static watched index until the next identical event control re-arms it.
  bool parked = false;
  SignalWaitLatch *latch = nullptr;
  std::vector<SignalSubscriptionBucketSlot> bucketSlots;

  // Of an `iff` wait: the event counts only while the latch's condition holds.
  bool conditional() const { return latch && latch->conditionWidth != 0; }
};

static_assert(sizeof(void *) != 8 || sizeof(SignalSubscription) == 72,
              "clock occurrence metadata must not grow ordinary waits");

struct ClockOccurrenceCondition {
  uint64_t stableID = UINT64_MAX;
  uint32_t width = 0;
  uint32_t predicate = TALOS_RT_WAIT_CONDITION_KNOWN_ONE;
  uint64_t observerCodeUnitID = 0;
  std::vector<talos_rt_computed_capture_v1> observerCaptures;

  bool isObserver() const { return observerCodeUnitID != 0; }
};

struct ClockOccurrenceWaveKey {
  uint64_t time = 0;
  uint64_t progress = 0;
  uint32_t region = UINT32_MAX;

  bool operator==(const ClockOccurrenceWaveKey &other) const {
    return time == other.time && progress == other.progress &&
           region == other.region;
  }
};

struct ClockOccurrenceWaitState {
  uint64_t occurrenceSite = 0;
  ClockOccurrenceWaveKey currentKey;
  bool hasCurrentKey = false;
  std::array<uint64_t, 64> occurrenceCounts{};
  std::vector<uint64_t> currentCohorts;
  std::vector<uint64_t> finalizedCohorts;
  size_t consumedCohorts = 0;
  std::vector<ClockOccurrenceCondition> conditions;
  uint64_t conditionMask = 0;
};

struct ClockOccurrenceSubscription {
  uint64_t stableID = 0;
  uint64_t bitWidth = 0;
  uint64_t lastExaminedSequence = 0;
  uint64_t waiterToken = 0;
  uint32_t edge = 0;
  uint8_t occurrenceBit = 0;
  bool native = false;
  bool clockingOutputSeen = false;
  // Token zero denotes a design-lifetime clocking-output tracker rather than
  // a suspend.clock_set waiter. It records only matching numeric time and is
  // queried by zero-skew output helpers in the same time slot.
  uint64_t lastClockingOutputTime = 0;
  // context->observedRegionEpoch when that edge was recorded.
  uint64_t lastClockingOutputEpoch = 0;
  // Whether the Observed region had passed for an earlier edge of that time.
  bool clockingBlockEventOccurred = false;

  /// Records a clocking event of a tracker (`waiterToken` 0) now.
  void recordClockingOutput(uint64_t time, uint64_t epoch) {
    clockingBlockEventOccurred = blockEventOccurred(time, epoch);
    clockingOutputSeen = true;
    lastClockingOutputTime = time;
    lastClockingOutputEpoch = epoch;
  }
  /// Whether a clocking block event of this tracker has occurred in the time
  /// step `time`: the Observed region passed after a clocking event (IEEE
  /// 1800-2023 14.10).
  bool blockEventOccurred(uint64_t time, uint64_t epoch) const {
    return clockingOutputSeen && lastClockingOutputTime == time &&
           (clockingBlockEventOccurred || lastClockingOutputEpoch != epoch);
  }
  // Clause 31.5 state exists only for a noncanonical descriptor subscription.
  // Six standard transition classes fit in the frozen edge word; three packed
  // feature-local planes retain value, unknown, and initialization without
  // changing the ordinary wait ABI.
  std::vector<uint8_t> previousValue;
  std::vector<uint8_t> previousUnknown;
  std::vector<uint8_t> previousInitialized;
  std::vector<SignalSubscriptionBucketSlot> bucketSlots;
};

struct ClockingOutputOccurrenceKey {
  uint64_t stableID = UINT64_MAX;
  uint64_t bitWidth = 0;
  uint32_t edge = 0;

  bool operator==(const ClockingOutputOccurrenceKey &other) const {
    return stableID == other.stableID && bitWidth == other.bitWidth &&
           edge == other.edge;
  }
};

struct ClockingOutputOccurrenceKeyHash {
  size_t operator()(const ClockingOutputOccurrenceKey &key) const {
    size_t hash = std::hash<uint64_t>{}(key.stableID);
    hash ^= std::hash<uint64_t>{}(key.bitWidth) + size_t{0x9e3779b9} +
            (hash << 6) + (hash >> 2);
    hash ^= std::hash<uint32_t>{}(key.edge) + size_t{0x9e3779b9} + (hash << 6) +
            (hash >> 2);
    return hash;
  }
};

struct ClockOccurrenceBucketEntry {
  ClockOccurrenceSubscription *subscription = nullptr;
  size_t slotIndex = 0;
};

// One stack-owned publication view exposed only while a compiled Clause 31.7
// condition is evaluated. The lazy clock-occurrence feature retains the
// pointer; observer loads merge overlapping bits without copying publication
// planes. Nested event evaluation walks this stack-only chain. Ordinary state
// loads see a null pointer.
struct ClockConditionPublicationView {
  uint64_t stableID = UINT64_MAX;
  uint64_t bitWidth = 0;
  uint64_t planeBitOffset = 0;
  const uint8_t *newValue = nullptr;
  const uint8_t *newUnknown = nullptr;
  // Synchronous sampler evaluation may itself publish another signal. Retain
  // the enclosing views so nested evaluators observe every post-transition
  // value at its exact event instant; the newest overlapping publication wins.
  const ClockConditionPublicationView *previous = nullptr;
};

struct ExactEventRegistration;

struct EventSnapshotIdentity {};
struct EventSnapshotOccurrence {
  uint64_t ownerLogicalToken = 0;
  uint64_t mask = 0;
  std::shared_ptr<EventSnapshotIdentity> identity;
};
struct EventSnapshotTarget {
  talos_rt_event_snapshot_target_v1 abi;
  uint64_t bitOffset = 0;
  uint64_t publicationHandle = UINT64_MAX;
};
struct EventSnapshotWork {
  uint64_t ownerLogicalToken = 0;
  std::shared_ptr<EventSnapshotIdentity> identity;
  std::vector<EventSnapshotTarget> targets;
  std::vector<uint64_t> value, unknown;
};
using EventSnapshotBatch = std::vector<EventSnapshotWork>;

struct ExactEventClause {
  ExactEventRegistration *registration = nullptr;
  uint32_t clauseIndex = 0;
  uint64_t lastExaminedSequence = 0;
  std::vector<SignalSubscriptionBucketSlot> bucketSlots;
  std::vector<uint64_t> eventKeys;
};

struct ExactEventRegistration {
  uint64_t ownerLogicalToken = 0;
  uint64_t observerCodeUnitID = 0;
  uint64_t covergroupHandle = 0;
  uint64_t lastSampledSequence = 0;
  uint64_t lastStrobeTime = 0;
  bool native = false;
  bool strobe = false;
  bool strobePending = false;
  bool lastStrobeTimeValid = false;
  // The codec is byte-addressed, but observers and clauses are read as their
  // fixed-width v1 records. Own the image in aligned storage so those typed
  // views remain well-defined on hosts with strict alignment requirements.
  std::vector<uint64_t> eventPlan;
  std::vector<talos_rt_computed_capture_v1> captures;
  std::vector<std::unique_ptr<ExactEventClause>> clauses;
  std::shared_ptr<EventSnapshotIdentity> snapshotIdentity;
  std::vector<EventSnapshotTarget> snapshotTargets;
};

struct ExactEventBucketEntry {
  ExactEventClause *clause = nullptr;
  size_t slotIndex = 0;
};

// Cold, process-owned subscriptions for exact event sampling. The same lazy
// index serves covergroups and explicit state snapshots without another gate
// in ordinary publication. Covergroups sample synchronously or retain one
// strobe bit until Postponed. Pure snapshots retain owned payloads until an
// explicit complete-publication flush commits their state transaction.
struct ExactEventFeatureState {
  std::unordered_map<uint64_t, std::unique_ptr<ExactEventRegistration>>
      registrations;
  std::unordered_map<SignalSubscriptionBucketKey,
                     std::vector<ExactEventBucketEntry>,
                     SignalSubscriptionBucketKeyHash>
      subscriptionBuckets;
  std::unordered_map<uint64_t, std::vector<ExactEventClause *>> eventBuckets;
  uint64_t pendingStrobeCount = 0;
  std::deque<EventSnapshotBatch> snapshots;
  // Installed by the optional snapshot provider. Ordinary runtime objects
  // need no strong reference that would extract its archive member.
  decltype(&talos_rt_v1_event_snapshot_flush) snapshotFlush = nullptr;
  uint64_t snapshotOwnerCount = 0;
  uint64_t snapshotMask = 0;
  uint64_t groupedExactSequence = 0;
  bool samplingSnapshot = false;
  bool flushingSnapshots = false;
  uint32_t dispatchDepth = 0;
  bool collectingSnapshotNotifications = false;
  std::vector<EventSnapshotOccurrence> snapshotOccurrences;
};

using ReplaceableEventCalendar =
    std::map<std::pair<uint64_t, uint64_t>, ScheduledDesignEvent>;

struct ReplaceableEventPending {
  uint64_t ownerToken = 0;
  uint64_t generation = 0;
  bool scheduled = false;
  ReplaceableEventCalendar::iterator event;
};

struct ReplaceableEventFeatureState {
  ReplaceableEventCalendar calendar;
  // One fixed record per compiler-private static timer retains the monotonic
  // generation after cancel/maturity. This bounded inventory is released with
  // the owning clock-occurrence feature during process teardown.
  std::unordered_map<uint64_t, ReplaceableEventPending> pending;
  // Per-owner inventory makes coordinator teardown proportional only to that
  // coordinator's fixed static timer count. Calendar removal remains O(log N)
  // and another coordinator's pending deadline is never inspected or erased.
  std::unordered_map<uint64_t, std::vector<uint64_t>> ownedTimers;
};

struct NoChangeDataOccurrence {
  uint64_t time = 0;
  uint64_t count = 0;
};

struct NoChangeClosedWindow {
  __int128 begin = 0;
  __int128 end = 0;
  uint64_t multiplicity = 0;
};

struct NoChangeCheckState {
  int64_t startOffset = 0;
  int64_t endOffset = 0;
  bool initialized = false;
  bool open = false;
  __int128 openBegin = 0;
  size_t openDataBegin = 0;
  uint64_t pendingReports = 0;
  std::vector<NoChangeDataOccurrence> data;
  size_t dataBegin = 0;
  std::vector<NoChangeClosedWindow> windows;
};

struct NoChangeCheckKey {
  uint64_t logicalToken = 0;
  uint64_t occurrenceSite = 0;

  bool operator==(const NoChangeCheckKey &other) const {
    return logicalToken == other.logicalToken &&
           occurrenceSite == other.occurrenceSite;
  }
};

struct NoChangeCheckKeyHash {
  size_t operator()(const NoChangeCheckKey &key) const {
    size_t first = std::hash<uint64_t>{}(key.logicalToken);
    size_t second = std::hash<uint64_t>{}(key.occurrenceSite);
    return first ^ (second + size_t{0x9e3779b9} + (first << 6) + (first >> 2));
  }
};

struct NoChangeFeatureState {
  std::unordered_map<NoChangeCheckKey, NoChangeCheckState, NoChangeCheckKeyHash>
      checks;
};

struct ClockOccurrenceFeatureState {
  std::unordered_map<uint64_t, ClockOccurrenceWaitState> waits;
  std::unordered_map<SignalSubscriptionBucketKey,
                     std::vector<ClockOccurrenceBucketEntry>,
                     SignalSubscriptionBucketKeyHash>
      subscriptionBuckets;
  std::unordered_map<uint64_t,
                     std::vector<std::unique_ptr<ClockOccurrenceSubscription>>>
      subscriptions;
  std::unordered_map<ClockingOutputOccurrenceKey, ClockOccurrenceSubscription *,
                     ClockingOutputOccurrenceKeyHash>
      clockingOutputs;
  uint64_t conditionalWaitCount = 0;
  // Timer-mode Clause 31.4.2/.3 checks are the only users of replaceable
  // named-event deadlines. Keep their indexed calendar behind the already
  // cold clock-occurrence feature and one further null pointer so ordinary
  // waits, named events, and event-based timing checks construct no map.
  std::unique_ptr<ReplaceableEventFeatureState> replaceableEvents;
};

static_assert(
    sizeof(ClockOccurrenceFeatureState) ==
        ((sizeof(decltype(ClockOccurrenceFeatureState::waits)) +
          sizeof(decltype(ClockOccurrenceFeatureState::subscriptionBuckets)) +
          sizeof(decltype(ClockOccurrenceFeatureState::subscriptions)) +
          sizeof(decltype(ClockOccurrenceFeatureState::clockingOutputs)) +
          sizeof(uint64_t) +
          sizeof(decltype(ClockOccurrenceFeatureState::replaceableEvents)) +
          alignof(ClockOccurrenceFeatureState) - 1) /
         alignof(ClockOccurrenceFeatureState)) *
            alignof(ClockOccurrenceFeatureState),
    "$nochange must not add storage to the ordinary clock feature");

constexpr uint64_t kRecursiveWatchGroupBit = UINT64_C(1) << 63;
constexpr uint64_t kClassWatchGroupBit = UINT64_C(1) << 62;
using RecursiveWatchGroupVisit = bool (*)(void *, uint64_t);

// Feature-owned state for compact recursive managed-watch groups. The cold
// bit-stream service supplies the concrete storage and destructor; ordinary
// designs retain only this null tail pointer.
struct RecursiveWatchGroupState {
  void (*destroy)(RecursiveWatchGroupState *) noexcept = nullptr;
};

// Opaque cold state owned by the class bit-stream feature object. Keeping only
// a destroy callback in the common runtime avoids a dependency on its parser
// or execution engine when the feature anchor is absent.
struct ClassBitstreamState {
  void (*destroy)(ClassBitstreamState *) noexcept = nullptr;
  void (*notifyRange)(ClassBitstreamState *, talos_rt_context *, uint64_t,
                      uint64_t, uint64_t) noexcept = nullptr;
};

struct SignalSubscriptionDiagnostics {
  uint64_t reusedNBACuts = 0;
  uint64_t publications = 0;
  uint64_t subscriptionsCurrent = 0;
  uint64_t subscriptionsHighWater = 0;
  uint64_t subscribersExamined = 0;
  uint64_t readinessCalls = 0;
  uint64_t candidateScans = 0;
  uint64_t candidateInventoryVisits = 0;
  uint64_t schedulerIterations = 0;
  uint64_t fallbackRescans = 0;
  uint64_t aotNodeExecutions = 0;
  uint64_t evalDispatches = 0;
  uint64_t periodicPreparations = 0;
  uint64_t periodicSlotDrains = 0;
  uint64_t periodicClocksHighWater = 0;
  // Bytecode visits of drives of VPI-writable gates without delays (the
  // marked stores of unwritten sites): zero while every such gate runs native.
  uint64_t vpiGateUnwrittenBytecodeStores = 0;
  uint64_t aotActorExecutions[64] = {};
  uint64_t aotRegionPasses = 0;
  uint64_t aotFanoutEntries = 0;
  // Fanout rows visited for changes that generated code did not publish.
  uint64_t runtimeFanoutRows = 0;
  uint64_t aotNBAStages = 0;
  uint64_t aotNBACommits = 0;
  uint64_t aotNBABatches = 0;
  uint64_t frameStoresShared = 0;
  uint64_t frameStoreFallbacks = 0;
  uint64_t aotNBAPrivateCommits = 0;
  uint64_t aotNBABarrierCommits = 0;
  uint64_t aotStateFastPaths = 0;
  uint64_t aotStateSlowPaths = 0;
  uint64_t aotDeadlineHighWater = 0;
  uint64_t aotFallbacks = 0;
  uint64_t aotCheckpoints = 0;
  uint64_t aotTerminalCheckpoints = 0;
  // Count actual insertions into the general NBA event queue. Generated
  // accumulators and eval's ordered captures do not use this queue.
  uint64_t nbaQueueEnqueues = 0;
  uint64_t observedBatchActivations = 0;
};

// Packed transition planes with allocation-free storage for common signals up
// to 256 bits. Keeping edge identity per bit lets range publication batch map
// lookups without conflating a posedge on one bit with a negedge on another.
class PackedSignalTransitionBuffer {
public:
  explicit PackedSignalTransitionBuffer(uint64_t bitWidth)
      : byteCount((bitWidth + 7) / 8) {
    if (bitWidth > UINT64_MAX - 7 ||
        byteCount > std::numeric_limits<size_t>::max() / uint64_t{4})
      talos_rt_out_of_memory();
    if (byteCount > kInlineBytes)
      overflow.assign(static_cast<size_t>(byteCount * 4), 0);
  }

  void record(uint64_t bit, uint32_t edges, bool converted = false) {
    if (converted)
      set(bitsChanged(), bit);
    set(changed(), bit);
    if ((edges & TALOS_RT_SIGNAL_POSEDGE) != 0)
      set(posedge(), bit);
    if ((edges & TALOS_RT_SIGNAL_NEGEDGE) != 0)
      set(negedge(), bit);
  }

  uint8_t *changed() { return storage(); }
  uint8_t *posedge() { return storage() + byteCount; }
  uint8_t *negedge() { return storage() + byteCount * 2; }
  uint8_t *bitsChanged() { return storage() + byteCount * 3; }

private:
  static constexpr uint64_t kInlineBytes = 32;

  static void set(uint8_t *plane, uint64_t bit) {
    plane[bit / 8] |= static_cast<uint8_t>(1u << (bit % 8));
  }
  uint8_t *storage() {
    return byteCount <= kInlineBytes ? inlineStorage.data() : overflow.data();
  }

  uint64_t byteCount;
  std::array<uint8_t, kInlineBytes * 4> inlineStorage{};
  std::vector<uint8_t> overflow;
};

struct ImportBinding {
  talos_rt_import_callback_v1 callback = nullptr;
  void *userData = nullptr;
  uint64_t abiSignature = 0;
};

struct ControlActivation {
  uint64_t target = 0;
  uint64_t memberships = 0;
  uint64_t owner = 0;
  uint32_t continuation = 0;
  // Recorded before the corresponding procedural scope frame is entered.
  uint64_t vpiFrameDepth = 0;
  uint64_t proceduralAssertionEpoch = 0;
  // Recorded at control_boundary so a disable resuming at continuation
  // releases automatic states allocated inside the disabled block (9.6.2).
  uint32_t automaticWatermark = UINT32_MAX;
};

struct DpiScopeHandle {
  talos_rt_context *context = nullptr;
  uint64_t id = 0;
  uint64_t parentID = UINT64_MAX;
  std::string name;
  int32_t timeUnit = 0;
  int32_t timePrecision = 0;
  std::unordered_map<void *, void *> userData;
};

// Dynamic DPI call state is shared with the cold export service. Keeping the
// export implementation in a separate archive member lets import-only and
// no-DPI executables avoid linking it.
struct ActiveDpiCall {
  talos_rt_context *context = nullptr;
  DpiScopeHandle *scope = nullptr;
  std::string callerFile;
  uint32_t callerLine = 0;
  talos_rt_status exportStatus = TALOS_RT_OK;
  uint32_t importFlags = 0;
  bool disabledState = false;
  bool disableAcknowledged = false;
  bool executingExport = false;
  ActiveDpiCall *previous = nullptr;
};

extern thread_local ActiveDpiCall *activeDpiCall;

// The bytecode interpreter is always linked, while DPI aggregate marshalling
// is pay-for-play. A DPI bytecode feature anchor installs these pointers;
// ordinary designs retain null pointers and no undefined DPI symbols.
extern decltype(&talos_rt_v1_dpi_open_array_aggregate_pack)
    designBytecodeDpiOpenAggregatePack;
extern decltype(&talos_rt_v1_dpi_open_array_aggregate_unpack)
    designBytecodeDpiOpenAggregateUnpack;
extern decltype(&talos_rt_v1_dpi_aggregate_pack) designBytecodeDpiAggregatePack;
extern decltype(&talos_rt_v1_dpi_aggregate_unpack)
    designBytecodeDpiAggregateUnpack;
extern decltype(&talos_rt_v1_dpi_open_array_aggregate_roots_push)
    designBytecodeDpiOpenAggregateRootsPush;
extern decltype(&talos_rt_v1_dpi_aggregate_roots_pop)
    designBytecodeDpiAggregateRootsPop;
extern decltype(&talos_rt_v1_dpi_aggregate_state_alloc)
    designBytecodeDpiAggregateStateAlloc;

class ManagedHeap;
struct ManagedClassValidationCache;

// Topology proof for an interpreted store, local to this alias cache.
enum class DirectWire : uint8_t { Unchecked, General, TwoState, FourState };
// Word-wise resolution plan state for a driver range (64-bit chunks).
enum class WordPlanState : uint8_t { Unchecked, Fallback, Ready };
struct DriverWordPlan;

struct NetAliasRange {
  uint64_t valueOffset = 0;
  uint64_t targetOffset = 0;
  uint64_t width = 0;
  bool fourState = false;
  std::vector<std::optional<std::array<uint64_t, 3>>> propagationDelays{};
  bool userDefined = false;
  // A driver range with TALOS_RT_DB_DRIVER_MIRRORS_NET: its contribution is
  // the net bits at `targetOffset`, and native drives leave the slot stale.
  bool mirrorsNet = false;
  bool isStrengthPairHighBank = false;
  uint64_t pairedLowOffset = UINT64_MAX;
  DirectWire directWire = DirectWire::Unchecked;
  WordPlanState wordPlanState = WordPlanState::Unchecked;
  bool hasFullResolvedOnce = false;
  std::shared_ptr<const DriverWordPlan> wordPlan = nullptr;
};

struct NetDriverBit {
  uint64_t valueOffset = 0;
  // The net bit this driver bit drives; with `mirrorsNet`
  // (TALOS_RT_DB_DRIVER_MIRRORS_NET), queries read the contribution there
  // instead of at `valueOffset`.
  uint64_t netOffset = 0;
  uint8_t strength0 = 6;
  uint8_t strength1 = 6;
  bool mirrorsNet = false;
};

struct NetStrengthDriverPairRange {
  uint64_t lowOffset = 0;
  uint64_t highOffset = 0;
  uint64_t width = 0;
  uint8_t lowStrength0 = 6;
  uint8_t lowStrength1 = 6;
  uint8_t highStrength0 = 6;
  uint8_t highStrength1 = 6;
};

struct NetPassNeighbor {
  uint64_t root = 0;
  uint32_t passSwitchId = 0;
  bool resistive = false;
  bool controlled = false;
  // A directed MOS edge is retained in both adjacency lists for component
  // discovery, but contributes only where `receives` is true.
  bool directed = false;
  bool receives = true;
  // The net bits of the terminal here and of the one at `root`.
  uint64_t bit = 0;
  uint64_t farBit = 0;
};

struct NetControlledPassEdge {
  uint64_t component = 0;
  uint32_t lhs = 0;
  uint32_t rhs = 0;
  bool resistive = false;
  bool directed = false;
};

struct NetDelayedMosEdge {
  uint64_t key = UINT64_MAX;
  uint32_t control = 0;
  uint64_t sourceRoot = 0;
  uint64_t destinationRoot = 0;
  bool resistive = false;
  uint64_t destinationBit = 0;
  uint64_t sourceBit = 0;
  // If a module has its input at an output with a path: the stage of
  // NetPathRoot, or the node of the PathSwitchNetwork of the source.
  uint32_t sourceInside = UINT32_MAX;
};

struct NetPassComponent {
  struct ReachableSource {
    uint32_t index = 0;
    uint8_t definiteReduction = 5;
    uint8_t possibleReduction = 5;
    bool directed = false;
  };
  std::vector<uint64_t> roots;
  // Direct-edge reference counts make one controlled switch update O(1) per
  // scalar edge even in the presence of parallel devices. Resolution reads
  // only the two precomputed closures below.
  std::vector<uint32_t> definiteNonresistive;
  std::vector<uint32_t> definiteResistive;
  std::vector<uint32_t> possibleNonresistive;
  std::vector<uint32_t> possibleResistive;
  std::vector<uint8_t> reductions;
  std::vector<uint8_t> possibleReductions;
  // Sparse rows keep resolution proportional to electrically reachable
  // sources. This matters for a common MOS fanout: N one-way outputs share a
  // source, but each output has only two contributing roots rather than N.
  std::vector<std::vector<ReachableSource>> reachableSources;
  // The devices that conduct into each root, and whether every root has to be
  // resolved before its value passes on even without a supply drive.
  std::vector<std::vector<ReachableSource>> incoming;
  // For each source, whether it can currently reach a different net.
  std::vector<uint8_t> conductsOut;
  bool resolvesPerNet = false;
  // By root, if a net with a delay is among them: whether it has one, and its
  // loop of switches, also through devices that are off. Loops are numbered in
  // the direction of the devices; a net on none has a number of its own.
  std::vector<uint8_t> delayed;
  std::vector<uint32_t> loops;
  // Whether a net with a delay lies on a loop with another net. If not, each
  // one ends the closures above: what is behind it reaches the others only as
  // the strengths that it passes on (talos_rt_context::deliveredNetStrengths).
  bool hasDelayedLoop = false;
  // A single drive on the only delayed net needs no origin records, even
  // on a loop. A force can introduce another drive.
  std::optional<uint32_t> singleDelayedSource;
  // A single delayed net with its own driver can hold one strength as
  // long as no drive returning through a conducting switch affects it.
  std::optional<uint32_t> drivenBoundary;
  // Replaces the closures above for resolution.
  std::unique_ptr<PathSwitchNetwork> paths;
  bool needsDriveRecords() const {
    return hasDelayedLoop && !singleDelayedSource && !drivenBoundary;
  }
  bool endsClosure(size_t index) const {
    return !delayed.empty() && !needsDriveRecords() && delayed[index];
  }
};

struct DynamicNetDelays {
  std::unordered_set<uint64_t> dominatedBits;
  std::unordered_map<uint64_t, const talos_rt_observer_descriptor_v1 *>
      evaluatorsByRoot;
  const talos_rt_observer_descriptor_v1 *forRoot(uint64_t root) const {
    auto found = evaluatorsByRoot.find(root);
    return found == evaluatorsByRoot.end() ? nullptr : found->second;
  }
};

struct NetAliasCache {
  const talos_rt_execution_descriptor_v1 *execution = nullptr;
  // Dense net-bit indices over `nets` and each bit's component root.
  std::shared_ptr<const NetComponentIndex> components;
  NetRootByBit rootByBit;
  NetComponentMembers members;
  // Each component's drivers, keyed by root, in driver-record then bit order.
  NetRootLists<NetDriverBit> driverBits;
  std::unordered_map<uint64_t, std::vector<NetPassNeighbor>> passNeighbors;
  std::unordered_map<uint64_t, uint64_t> passComponentByRoot;
  std::unordered_map<uint64_t, NetPassComponent> passComponents;
  std::unordered_map<uint32_t, std::vector<NetControlledPassEdge>>
      controlledPassEdges;
  std::unordered_map<uint32_t, uint8_t> controlledPassStates;
  std::unordered_map<uint64_t, NetDelayedMosEdge> delayedMosEdges;
  std::unordered_map<uint32_t, std::vector<uint64_t>> delayedMosByControl;
  std::unordered_map<uint64_t, std::vector<uint64_t>> delayedMosBySource;
  std::unordered_map<uint64_t, std::vector<uint64_t>> delayedMosByDestination;
  // The roots with a net delay whose strengths a switch passes on (IEEE
  // 1800-2023 28.8, 28.16).
  std::unordered_set<uint64_t> delayedSwitchRoots;
  // Dense ids 0..D-1 of all non-user-defined roots with a net delay, indexed
  // by components->rootIndex(root); empty when the design has no delayed nets.
  std::vector<uint32_t> delayedRootIds;
  std::vector<uint64_t> delayedRootsList;
  uint32_t delayedRootId(uint64_t root) const {
    if (delayedRootIds.empty() || !components)
      return UINT32_MAX;
    uint64_t at = components->rootIndex(root);
    return at != UINT64_MAX ? delayedRootIds[at] : UINT32_MAX;
  }
  bool isDelayedRoot(uint64_t root) const {
    return delayedRootId(root) != UINT32_MAX;
  }
  // Whether some NetPassComponent needs drive records.
  bool hasDelayedLoops = false;
  NetResolutionByRoot resolutionByRoot;
  std::unordered_map<uint64_t, uint8_t> chargeStrengthByBit;
  // The `default_trireg_strength of each trireg bit that has one (IEEE 1800-2023
  // E.3).
  std::unordered_map<uint64_t, uint8_t> chargeCapacityByBit;
  // Created by the root initializer only for variable net delays.
  std::unique_ptr<DynamicNetDelays> dynamicDelays;
  std::vector<NetAliasRange> nets;
  std::vector<NetAliasRange> drivers;
  // Whether any driver range has TALOS_RT_DB_DRIVER_MIRRORS_NET.
  bool hasMirrorDrivers = false;
  std::vector<NetStrengthDriverPairRange> strengthDriverPairs;

  /// The net holding state bit `bit`, or null.
  const NetAliasRange *netContaining(uint64_t bit) const {
    size_t at = components ? components->bits.range(bit) : SIZE_MAX;
    return at == SIZE_MAX ? nullptr : &nets[at];
  }
};

// Decoded view of the immutable reflection image. Context creation validates
// the complete image before publishing this cache; context-owned consumers can
// therefore perform constant-time structural checks without re-checksumming or
// re-walking the design on every query.
// Waveform dump state. Defined in VCD.cpp; the context only owns the pointer.
struct VCDTraceState;
struct EVCDTraceState;

struct DesignDatabaseCache {
  const uint8_t *data = nullptr;
  uint64_t size = 0;
  uint32_t profile = 0;
  uint64_t root = 0;
  uint64_t scopes = 0;
  uint64_t scopeCount = 0;
  uint64_t objects = 0;
  uint64_t objectCount = 0;
  uint64_t types = 0;
  uint64_t typeCount = 0;
  uint64_t strings = 0;
  uint64_t stringSize = 0;
  uint64_t index = 0;
  uint64_t indexCount = 0;
  uint64_t statements = 0;
  uint64_t statementCount = 0;
  uint64_t statementSites = 0;
  uint64_t statementSiteCount = 0;
  uint64_t relations = 0;
  uint64_t relationCount = 0;
  uint64_t semanticTypes = 0;
  uint64_t semanticTypeCount = 0;
  uint64_t semanticTypeEdges = 0;
  uint64_t semanticTypeEdgeCount = 0;
  uint64_t semanticRootBindings = 0;
  uint64_t semanticRootBindingCount = 0;
  uint64_t classTypeBindings = 0;
  uint64_t classTypeBindingCount = 0;
  uint64_t semanticClassBindings = 0;
  uint64_t semanticClassBindingCount = 0;
  uint64_t classMemberBindings = 0;
  uint64_t classMemberBindingCount = 0;
  uint64_t modportBindings = 0;
  uint64_t modportBindingCount = 0;
  uint64_t mailboxElementBindings = 0;
  uint64_t mailboxElementBindingCount = 0;
  uint64_t boxTypeBindings = 0;
  uint64_t boxTypeBindingCount = 0;
  uint64_t valueElementBindings = 0;
  uint64_t valueElementBindingCount = 0;
  uint64_t eventBindings = 0;
  uint64_t eventBindingCount = 0;
  uint64_t eventArrayStorageBindings = 0;
  uint64_t eventArrayStorageBindingCount = 0;
  uint64_t threadOriginBindings = 0;
  uint64_t threadOriginBindingCount = 0;
  uint64_t callSiteBindings = 0;
  uint64_t callSiteBindingCount = 0;
  uint64_t frameLocalBindings = 0;
  uint64_t frameLocalBindingCount = 0;
  uint64_t callDispatchBindings = 0;
  uint64_t callDispatchBindingCount = 0;
  uint64_t classDispatchMethodBindings = 0;
  uint64_t classDispatchMethodBindingCount = 0;
  uint64_t classDispatchParentBindings = 0;
  uint64_t classDispatchParentBindingCount = 0;
  uint64_t interfaceCallables = 0;
  uint64_t interfaceCallableCount = 0;
  uint64_t interfaceInstances = 0;
  uint64_t interfaceInstanceCount = 0;
  uint64_t interfaceCallableBindings = 0;
  uint64_t interfaceCallableBindingCount = 0;
  uint64_t interfaceCallBindings = 0;
  uint64_t interfaceCallBindingCount = 0;
  uint64_t callableSignatureBindings = 0;
  uint64_t callableSignatureBindingCount = 0;
  uint64_t codeUnitScopeBindings = 0;
  uint64_t codeUnitScopeBindingCount = 0;
  uint64_t initializerBindings = 0;
  uint64_t initializerBindingCount = 0;
  uint64_t expressionRootBindings = 0;
  uint64_t expressionRootBindingCount = 0;
  uint64_t expressionTemplates = 0;
  uint64_t expressionTemplateCount = 0;
  uint64_t expressionNodes = 0;
  uint64_t expressionNodeCount = 0;
  uint64_t expressionOperands = 0;
  uint64_t expressionOperandCount = 0;
  uint64_t expressionLeaves = 0;
  uint64_t expressionLeafCount = 0;
  uint64_t expressionBoundMembers = 0;
  uint64_t expressionBoundMemberCount = 0;
  uint64_t expressionLeafShapes = 0;
  uint64_t expressionLeafShapeCount = 0;
  uint64_t terminalDriverBindings = 0;
  uint64_t terminalDriverBindingCount = 0;

  uint64_t relationIndices = 0;
  uint64_t relationIndexCount = 0;
  uint64_t relationIndexDimensions = 0;
  uint64_t relationIndexDimensionCount = 0;
  uint64_t relationIndexKeys = 0;
  uint64_t relationIndexKeyCount = 0;
  uint64_t relationIndexMembers = 0;
  uint64_t relationIndexMemberCount = 0;
  uint64_t fixedProperties = 0;
  uint64_t fixedPropertyCount = 0;
  uint64_t resolvedNetRuns = 0;
  uint64_t resolvedNetRunCount = 0;
  uint64_t netDelayRuns = 0;
  uint64_t netDelayRunCount = 0;
  uint64_t staticObjects = 0;
  uint64_t staticObjectCount = 0;
  uint64_t definitions = 0;
  uint64_t definitionCount = 0;
  uint64_t definitionBindings = 0;
  uint64_t definitionBindingCount = 0;
  uint64_t definitionMembers = 0;
  uint64_t definitionMemberCount = 0;
  uint64_t definitionMemberRelations = 0;
  uint64_t definitionMemberRelationCount = 0;
  uint64_t definitionMemberRelationTargets = 0;
  uint64_t definitionMemberRelationTargetCount = 0;
  uint64_t definitionSpecializations = 0;
  uint64_t definitionSpecializationCount = 0;
  uint64_t definitionSpecializationBindings = 0;
  uint64_t definitionSpecializationBindingCount = 0;
  uint64_t definitionParameterValues = 0;
  uint64_t definitionParameterValueCount = 0;
  uint64_t definitionMemberEndpoints = 0;
  uint64_t definitionMemberEndpointCount = 0;
  uint64_t definitionMemberInstanceRelations = 0;
  uint64_t definitionMemberInstanceRelationCount = 0;
  uint64_t definitionMemberInstanceRelationTargets = 0;
  uint64_t definitionMemberInstanceRelationTargetCount = 0;
  uint64_t definitionMemberInstanceRelationInverses = 0;
  uint64_t definitionMemberInstanceRelationInverseCount = 0;
  uint64_t frozenValues = 0;
  uint64_t frozenValueCount = 0;
  uint64_t frozenValueBindings = 0;
  uint64_t frozenValueBindingCount = 0;
  uint64_t frozenValuePayload = 0;
  uint64_t frozenValuePayloadSize = 0;
  uint64_t stateBitCount = 0;
  uint64_t expressionAttributes = 0;
  uint64_t expressionAttributeCount = 0;
  uint64_t expressionAttributeReverse = 0;
  bool validated = false;
};

// A validated half-open range in the immutable design relation table. These
// views are created only by explicit VPI queries; keeping them as table
// indices avoids materializing per-iterator cursor vectors.
struct VPIRelationRange {
  uint64_t first = 0;
  uint64_t count = 0;
};

// Immutable declaration metadata. The VPI handle supplies a live receiver for
// instance members; static members refer to independent design storage/events.
struct VPIClassMemberBinding {
  uint64_t classID = 0;
  uint64_t byteOffset = UINT64_MAX;
  // Preserve the lexical ClassDefn or canonical specialization that owns this
  // declaration separately from the runtime class's canonical specialization.
  talos_rt_design_cursor_v1 ownerScope{};
  talos_rt_design_cursor_v1 ownerTypespec{};
  talos_rt_design_cursor_v1 backingStorage{};
  uint64_t staticEventID = UINT64_MAX;
  bool isStatic = false;
  bool isMethod = false;
  const uint8_t *name = nullptr;
  uint64_t nameSize = 0;
};

// Exact source identity for a modport within one physical interface instance.
struct VPIModportBinding {
  talos_rt_design_cursor_v1 scope{};
  const uint8_t *name = nullptr;
  uint64_t nameSize = 0;
};

struct FunctionalCoverageValue {
  uint64_t id = 0;
  uint64_t bitWidth = 0;
  uint64_t valueSize = 0;
  uint32_t kind = 0;
  uint32_t argumentRefKind = 0;
  talos::coverage::FunctionalExpressionResultKind resultKind =
      talos::coverage::FunctionalExpressionResultKind::Integral;
  std::vector<uint8_t> value;
  std::vector<uint8_t> unknown;
  talos_rt_object_v1 *owner = nullptr;
  uint64_t payload = 0;
};

struct VPIFixedPropertyValue {
  uint8_t kind = 0;
  uint64_t payload = 0;
  const uint8_t *stringData = nullptr;
  uint64_t stringSize = 0;
};

struct VPITypeDefaultInfo {
  talos_rt_design_cursor_v1 semantic{};
  const uint8_t *file = nullptr;
  uint64_t fileSize = 0;
  uint32_t line = 0;
};
talos_rt_status talos_rt_cached_vpi_type_default(const talos_rt_context *,
                                                 talos_rt_design_cursor_v1,
                                                 VPITypeDefaultInfo *) noexcept;

struct VPIExpressionInfo {
  uint32_t kind = 0, code = 0, operandCount = 0, sourceFlags = 0;
  uint64_t bitWidth = 0;
  talos_rt_design_cursor_v1 semantic{};
  bool constantSelect = false;
  bool sourceOnly = false;
};
talos_rt_status talos_rt_cached_vpi_expression(const talos_rt_context *,
                                               talos_rt_design_cursor_v1,
                                               VPIExpressionInfo *) noexcept;
talos_rt_status talos_rt_cached_vpi_matched_subject(
    const talos_rt_context *, talos_rt_design_cursor_v1,
    talos_rt_design_cursor_v1 *) noexcept;
talos_rt_status talos_rt_cached_vpi_expression_operand(
    const talos_rt_context *, talos_rt_design_cursor_v1, uint32_t,
    talos_rt_design_cursor_v1 *, uint32_t *) noexcept;
talos_rt_status talos_rt_cached_vpi_expression_operand_identifier(
    const talos_rt_context *, talos_rt_design_cursor_v1, uint32_t,
    const uint8_t **, uint64_t *) noexcept;
// Merge retained physical Uses with exact statement/port/terminal Uses derived
// from recipe leaf bindings. No reverse records are duplicated per instance.
talos_rt_status talos_rt_cached_vpi_expression_use_ranges(
    const talos_rt_context *, talos_rt_design_cursor_v1,
    std::vector<VPIRelationRange> &) noexcept;

// A zero selection denotes a whole-declaration use. Nonzero cursors retain
// exact source selection syntax; the VPI layer filters their current spans.
struct VPISelectedUseCandidate {
  VPIRelationRange owners;
  talos_rt_design_cursor_v1 selection;
};
talos_rt_status talos_rt_cached_vpi_selected_use_candidates(
    const talos_rt_context *, talos_rt_design_cursor_v1, uint32_t selectedKind,
    std::vector<VPISelectedUseCandidate> &) noexcept;

// Existing source connections, enumerated only for cold Driver/Load queries.
// The role expression may be a shared recipe or an ordinary declaration. Peer
// is the opposite assignment side, used only for independently proved bit maps.
struct VPINetConnectionCandidate {
  talos_rt_design_cursor_v1 owner{}, expression{}, peer{}, module{};
  uint32_t ownerKind = 0, expressionKind = 0, peerKind = 0;
  bool addressOnly = false;
};
talos_rt_status talos_rt_cached_vpi_net_connection_candidates(
    const talos_rt_context *, bool drivers,
    std::vector<VPINetConnectionCandidate> &) noexcept;

struct VPIFrozenValue {
  uint32_t kindAndFlags = 0;
  uint64_t bitWidth = 0;
  const uint8_t *payload = nullptr;
  uint64_t payloadSize = 0;
  const char *literalSpelling = nullptr;
  uint64_t literalSpellingSize = 0;
};

struct VPINetDelayValue {
  int64_t rise = 0;
  int64_t fall = 0;
  int64_t third = 0;
};

struct VPIRelationIndexInfo {
  uint32_t firstDimension = UINT32_MAX;
  uint32_t firstKey = UINT32_MAX;
  uint32_t firstOrdinalKey = UINT32_MAX;
  uint32_t elementCount = 0;
  uint16_t dimensionCount = 0;
  bool sparse = false;
};

struct VPIArrayMemberInfo {
  talos_rt_design_cursor_v1 array{};
  VPIRelationIndexInfo index{};
  uint32_t arrayType = 0;
  uint32_t ordinal = 0;
};

struct FunctionalCoverageBinState {
  uint64_t id = 0;
  uint64_t templateBin = 0;
  uint64_t item = 0;
  uint64_t valueSet = 0;
  uint64_t atLeast = 1;
  talos::coverage::FunctionalBinKind kind =
      talos::coverage::FunctionalBinKind::State;
  uint32_t flags = 0;
  uint64_t count = 0;
  bool overflow = false;
  bool excluded = false;
};

struct FunctionalCoverageCrossSelection;

struct FunctionalCoverageCrossState {
  struct TargetConstraint {
    uint32_t targetOrdinal = 0;
    std::vector<uint64_t> selectedTargetBins;
  };

  struct Rectangle {
    std::vector<TargetConstraint> constraints;
  };

  struct ExplicitBin {
    uint64_t bin = 0;
    std::vector<Rectangle> alternatives;
    std::shared_ptr<const FunctionalCoverageCrossSelection> selection;
    uint64_t selectionRoot = 0;
  };

  uint64_t id = 0;
  uint64_t templateItem = 0;
  uint64_t atLeast = 1;
  std::vector<uint64_t> targets;
  std::vector<uint64_t> automaticBinCount;
  uint64_t automaticRoot = 0;
  std::vector<ExplicitBin> explicitBins;
  bool excluded = false;
};

struct FunctionalCoverageCrossTupleState {
  uint64_t count = 0;
  bool overflow = false;
};

using FunctionalCoverageCrossTupleCounters =
    talos::coverage::detail::IndexMap<std::vector<uint64_t>,
                                      FunctionalCoverageCrossTupleState>;

struct FunctionalCoverageQueryMetadata;

struct FunctionalCoverageTypeState {
  talos::coverage::Digest configuration{};
  /// Immutable constructor-resolved metadata for this configuration. Sampling
  /// and binding must not scan configurations constructed earlier.
  std::shared_ptr<const talos::coverage::Database> configurationSchema;
  /// Immutable item/bin indexes shared by full and projected method queries.
  std::shared_ptr<const FunctionalCoverageQueryMetadata> queryMetadata;
  uint32_t instanceGoal = 100;
  uint32_t instanceWeight = 1;
  uint32_t typeGoal = 100;
  uint32_t typeWeight = 1;
  bool mergeInstances = false;
  bool getInstCoverage = false;
  bool strobe = false;
  /// Bin-construction policy frozen when this configuration was resolved.
  bool distributeFirst = false;
  uint64_t groupCrossNumPrintMissing = 0;
  talos::coverage::detail::IndexMap<uint64_t, uint64_t> crossNumPrintMissing;
  talos::coverage::detail::IndexSet<uint64_t> explicitCrossNumPrintMissingItems;
  std::vector<uint64_t> items;
  std::vector<uint8_t> itemAggregating;
  std::vector<uint32_t> itemGoals;
  std::vector<uint32_t> itemWeights;
  std::vector<uint64_t> itemAtLeast;
  std::vector<uint32_t> typeItemGoals;
  std::vector<uint32_t> typeItemWeights;
  /// Original instance-profile index when this is a one-item projection used
  /// to implement a coverpoint or cross method query.
  size_t projectedItemIndex = SIZE_MAX;
  std::vector<FunctionalCoverageBinState> bins;
  std::vector<FunctionalCoverageCrossState> crosses;
  std::vector<uint64_t> instances;
  /// Resolved ordinary transition alternatives removed by bounded transition
  /// ignore/illegal words. This is derived from the schema and therefore
  /// is an implementation detail rather than a serialized identity.
  std::unordered_set<uint64_t> suppressedTransitionAlternatives;
};

struct FunctionalCoverageTypeKey {
  uint64_t typeID = 0;
  talos::coverage::Digest configuration{};

  bool operator<(const FunctionalCoverageTypeKey &other) const {
    return std::tie(typeID, configuration) <
           std::tie(other.typeID, other.configuration);
  }
};

namespace talos::coverage::detail {
template <> struct IndexKey<::FunctionalCoverageTypeKey> {
  template <typename Bytes>
  static void append(Bytes &bytes, const ::FunctionalCoverageTypeKey &key) {
    IndexKey<uint64_t>::append(bytes, key.typeID);
    IndexKey<Digest>::append(bytes, key.configuration);
  }
};
} // namespace talos::coverage::detail

/// Mutable type-option state is context-wide and keyed only by stable schema
/// identities. It is deliberately separate from resolved configurations so a
/// procedural assignment affects subsequent queries or, for distribute_first,
/// subsequent constructors without rewriting already constructed bins.
struct FunctionalCoverageTypeOptions {
  std::optional<uint32_t> goal;
  std::optional<uint32_t> weight;
  std::optional<bool> mergeInstances;
  std::optional<bool> distributeFirst;
  talos::coverage::detail::IndexMap<uint64_t, uint32_t> itemGoals;
  talos::coverage::detail::IndexMap<uint64_t, uint32_t> itemWeights;
  /// Zero names the group; positive keys name template FunctionalItems.
  talos::coverage::detail::IndexMap<uint64_t, std::string> comments;
};

struct FunctionalCoverageTransitionState {
  uint32_t ordinal = 0;
  uint32_t gapForbiddenOrdinal = UINT32_MAX;
  uint64_t repetitionsConsumed = 0;
  bool excluded = false;
  /// Sampled prefix length, capped at the longest finite exclusion word.
  /// Lengths beyond that cap are equivalent for exclusion containment, so
  /// unbounded gaps cannot accumulate one state per historical sample age.
  /// Zero when no transition exclusion needs this history.
  uint64_t samplesConsumed = 0;
};

namespace talos::coverage::detail {
template <> struct IndexKey<::FunctionalCoverageTransitionState> {
  template <typename Bytes>
  static void append(Bytes &bytes,
                     const ::FunctionalCoverageTransitionState &key) {
    IndexKey<uint32_t>::append(bytes, key.ordinal);
    IndexKey<uint32_t>::append(bytes, key.gapForbiddenOrdinal);
    IndexKey<uint64_t>::append(bytes, key.repetitionsConsumed);
    IndexKey<uint8_t>::append(bytes, key.excluded);
    IndexKey<uint64_t>::append(bytes, key.samplesConsumed);
  }
};
} // namespace talos::coverage::detail

struct FunctionalCoverageQueryResult {
  double percentage = 0.0;
  uint64_t covered = 0;
  uint64_t total = 0;
  bool contributes = false;
};

struct FunctionalCoverageInstanceState {
  using TransitionActiveState = FunctionalCoverageTransitionState;
  using TransitionStates =
      talos::coverage::detail::IndexSet<TransitionActiveState>;

  uint64_t typeID = 0;
  talos::coverage::Digest configuration{};
  std::string name;
  bool generatedName = false;
  bool enabled = true;
  bool strobe = false;
  uint32_t instanceGoal = 100;
  uint32_t instanceWeight = 1;
  uint64_t groupAtLeast = 1;
  uint64_t groupCrossNumPrintMissing = 0;
  std::vector<uint32_t> itemGoals;
  std::vector<uint32_t> itemWeights;
  /// Effective threshold for every resolved item, including zero-bin items.
  std::vector<uint64_t> itemAtLeast;
  talos::coverage::detail::IndexSet<uint64_t> explicitAtLeastItems;
  talos::coverage::detail::IndexMap<uint64_t, uint64_t> crossAtLeast;
  /// Cross print limits use template IDs because procedural selectors and
  /// persisted instance-option owners are stable across resolved schemas.
  talos::coverage::detail::IndexMap<uint64_t, uint64_t> crossNumPrintMissing;
  talos::coverage::detail::IndexSet<uint64_t> explicitCrossNumPrintMissingItems;
  /// Mutable comments keyed by zero for the group or by template item ID.
  talos::coverage::detail::IndexMap<uint64_t, std::string> comments;
  std::unordered_set<uint64_t> disabledItems;
  talos::coverage::detail::IndexMap<uint64_t, FunctionalCoverageValue> formals;
  std::vector<FunctionalCoverageBinState> bins;
  /// Queries use the same bins and options until a sample or option write.
  /// Type and merge-instance queries still aggregate across their inputs.
  std::unordered_map<size_t, FunctionalCoverageQueryResult>
      itemCoverageQueries;
  std::optional<FunctionalCoverageQueryResult> groupCoverageQuery;

  void invalidateCoverageQueries() {
    itemCoverageQueries.clear();
    groupCoverageQuery.reset();
  }

  /// Live overlapping matches in frozen per-type alternative slots. A
  /// zero repeat count means the step has not matched yet. For a successor or
  /// terminal accepting gap of nonconsecutive repetition,
  /// gapForbiddenOrdinal identifies the repeated step whose value may not
  /// recur. The terminal accepting state uses ordinal == stepCount.
  /// Histories are immutable so staged samples share prior states without
  /// copying them. Empty alternatives have null slots and allocate no set.
  std::vector<std::shared_ptr<const TransitionStates>> transitionActive;
  std::unordered_set<uint64_t> transitionSampledItems;
  talos::coverage::detail::IndexMap<uint64_t,
                                    FunctionalCoverageCrossTupleCounters>
      crossTuples;
};

struct CoverageToggleBinding {
  uint64_t coverageBase = 0;
  uint64_t stateLow = 0;
  uint64_t bitWidth = 0;
};

// IEEE 1800-2023 40.4: bits of static state that hold part of one FSM state
// vector.
struct CoverageFSMSegment {
  uint32_t staticID = 0;
  uint64_t stateLow = 0;
  uint64_t bitWidth = 0;
  uint64_t shift = 0;
};

struct CoverageFSMMachine {
  std::vector<CoverageFSMSegment> segments;
  // Indices of this machine's states in the schema FSM state table.
  std::vector<uint32_t> states;
  uint32_t width = 0;
};

struct CovergroupBlockEventRegistration {
  uint64_t id = 0;
  uint64_t covergroupHandle = 0;
  talos_rt_object_v1 *receiver = nullptr;
  const talos_rt_execution_descriptor_v1 *execution = nullptr;
  uint64_t observerCodeUnitID = 0;
  bool native = false;
  std::vector<talos_rt_computed_capture_v1> captures;
  // Construction-time automatic captures outlive the process that invoked
  // new(). Retain them for the context-owned service lifetime; context
  // teardown destroys the complete automatic-state table after this record.
  std::vector<uint64_t> retainedAutomaticCaptures;
};

struct CovergroupBlockEventFeatureState {
  uint64_t nextRegistration = 1;
  std::unordered_map<uint64_t,
                     std::unique_ptr<CovergroupBlockEventRegistration>>
      registrations;
  std::map<std::pair<uint64_t, uint32_t>, std::vector<uint64_t>> buckets;
};

// One context-owned service backs code and functional coverage. The code
// arrays are finalized before worker execution; relaxed atomic line hits then
// avoid the context mutex. Toggle publication already serializes committed
// state transitions and uses the same context lock as the shadow planes.
struct FunctionalCoverageConstructionSchemas;
struct FunctionalCoveragePreparedConstruction;
struct FunctionalCoverageConfigurationSchemas;
struct FunctionalCoverageLoadedData;
struct FunctionalCoverageDiagnosticIndex;

void talos_rt_saif_event_issued_unlocked(talos_rt_context *, ScheduledNBA &);
void talos_rt_saif_reject_pulse_unlocked(talos_rt_context *,
                                         const ScheduledNBA &,
                                         uint64_t destination, uint64_t width,
                                         const uint8_t *value,
                                         const uint8_t *unknown);
void talos_rt_saif_reject_pair_unlocked(
    talos_rt_context *, const ScheduledNBA &low, const ScheduledNBA &high,
    uint64_t lowDestination, uint64_t highDestination, uint64_t width,
    const uint8_t *lowValue, const uint8_t *lowUnknown,
    const uint8_t *highValue, const uint8_t *highUnknown);
std::shared_ptr<const SAIFCause>
talos_rt_saif_current_cause_unlocked(talos_rt_context *);
std::shared_ptr<const SAIFCause>
talos_rt_saif_capture_cause_unlocked(talos_rt_context *);
void talos_rt_saif_wake_unlocked(talos_rt_context *, uint64_t logical);
void talos_rt_saif_wake_actor_unlocked(talos_rt_context *, uint32_t slot);
void talos_rt_saif_direct_enter_unlocked(talos_rt_context *, uint64_t logical);
void talos_rt_saif_direct_leave_unlocked(talos_rt_context *);
void talos_rt_saif_complete_unlocked(talos_rt_context *, uint64_t logical);
void talos_rt_saif_clone_process_unlocked(
    talos_rt_context *, uint64_t logical,
    const talos_rt_process_spawn_plan_v1 &, const void *captures);
void talos_rt_saif_clone_task_unlocked(talos_rt_context *,
                                       const ScheduledDesignTask &);
void talos_rt_saif_enter_logical_unlocked(talos_rt_context *, uint64_t logical);
void talos_rt_saif_enter_cause_unlocked(
    talos_rt_context *, const std::shared_ptr<const SAIFCause> &,
    bool inheritCurrent);
void talos_rt_saif_leave_unlocked(talos_rt_context *,
                                  const talos_rt_fragment_action_v1 *result);
/// The causal SAIF frame of one execution step. Without collection this is a
/// single inline branch; the saved outer frame lives on a thread-local stack
/// in SAIFEvents.cpp. Defined after talos_rt_context.
class SAIFExecutionScope {
public:
  enum CauseFallback : bool { FreshCause = false, CurrentCause = true };
  inline SAIFExecutionScope(
      talos_rt_context *, uint64_t logical,
      const talos_rt_fragment_action_v1 *result = nullptr);
  /// A null cause starts a fresh one, or inherits the active cause.
  inline SAIFExecutionScope(talos_rt_context *,
                            const std::shared_ptr<const SAIFCause> &cause,
                            CauseFallback fallback = FreshCause);
  inline ~SAIFExecutionScope();
  SAIFExecutionScope(const SAIFExecutionScope &) = delete;
  SAIFExecutionScope &operator=(const SAIFExecutionScope &) = delete;

private:
  talos_rt_context *context = nullptr;
  const talos_rt_fragment_action_v1 *result = nullptr;
};
struct SAIFState;
struct SAIFCause;
void talos_rt_saif_contention_unlocked(talos_rt_context *context,
                                       uint64_t absoluteBit, bool contention);

void talos_rt_saif_record_transition_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    const uint8_t *changed, const uint8_t *newValue, const uint8_t *newUnknown);
bool talos_rt_saif_tracks_static_state_unlocked(const talos_rt_context *context,
                                                uint32_t staticID);

struct CoverageState {
  std::unique_ptr<talos::coverage::Database> schema;
  std::shared_ptr<const FunctionalCoverageConstructionSchemas>
      constructionSchemas;
  std::vector<std::shared_ptr<FunctionalCoveragePreparedConstruction>>
      preparations;
  std::vector<uint32_t> freePreparations;
  std::shared_ptr<const FunctionalCoverageConfigurationSchemas>
      loadedConfigurationSchemas;
  mutable std::shared_ptr<const FunctionalCoverageLoadedData> loadedData;
  std::shared_ptr<FunctionalCoverageDiagnosticIndex> diagnosticIndex;
  talos::coverage::detail::IndexMap<uint64_t,
                                    std::vector<talos::coverage::Digest>>
      configurationsByType;
  const talos::coverage::Database *configurationIndexSchema = nullptr;
  talos::coverage::detail::IndexSet<FunctionalCoverageTypeKey>
      configurationKeys;
  size_t indexedConfigurations = 0;
  /// Empty expression batches have only three possible mutable construction
  /// states: no override, false, or true. Cache their exact configuration keys
  /// rather than resolving bins or scanning prior configurations at every new.
  talos::coverage::detail::IndexMap<std::pair<uint64_t, uint32_t>,
                                    talos::coverage::Digest>
      payloadlessConfigurations;
  uint64_t nextInstance = 1;
  talos::coverage::detail::IndexMap<FunctionalCoverageTypeKey,
                                    FunctionalCoverageTypeState>
      types;
  talos::coverage::detail::IndexMap<uint64_t, FunctionalCoverageTypeOptions>
      typeOptions;
  std::unordered_map<uint64_t, FunctionalCoverageInstanceState> instances;
  std::unique_ptr<std::atomic<uint64_t>[]> lineCounters;
  std::unique_ptr<std::atomic<uint8_t>[]> lineOverflow;
  std::unique_ptr<std::atomic<uint8_t>[]> lineEnabled;
  std::vector<uint8_t> lineExcluded;
  uint64_t lineCount = 0;
  // Assertion success counters follow the line points in the dense point
  // index space of talos_rt_v1_coverage_point_hit.
  std::unique_ptr<std::atomic<uint64_t>[]> assertionCounters;
  std::unique_ptr<std::atomic<uint8_t>[]> assertionOverflow;
  std::unique_ptr<std::atomic<uint8_t>[]> assertionEnabled;
  std::vector<uint8_t> assertionExcluded;
  uint64_t assertionCount = 0;
  // One counter per schema FSM state, and each machine's bound state vector.
  std::vector<uint64_t> fsmCounters;
  std::vector<uint8_t> fsmOverflow;
  std::vector<uint8_t> fsmEnabled;
  std::vector<uint8_t> fsmExcluded;
  std::unordered_map<uint64_t, CoverageFSMMachine> fsmMachines;
  // Static state -> machines whose state vector it holds.
  std::unordered_map<uint32_t, std::vector<uint64_t>> fsmWatches;
  std::vector<uint64_t> toggleCounters;
  std::vector<uint8_t> toggleOverflow;
  std::vector<uint8_t> toggleEnabled;
  std::vector<uint8_t> toggleValue;
  std::vector<uint8_t> toggleUnknown;
  std::vector<uint8_t> toggleExcluded;
  std::vector<uint8_t> toggleBound;
  std::unordered_map<uint32_t, std::vector<CoverageToggleBinding>>
      toggleBindings;
  std::unordered_map<uint64_t, uint64_t> scopeParents;
  std::unordered_map<std::string, std::vector<uint64_t>> definitionScopes;
  std::unique_ptr<CovergroupBlockEventFeatureState> blockEvents;
  uint64_t toggleBitCount = 0;
  bool finalized = false;
  bool toggleBindingsSealed = false;
  std::string outputPath = "coverage.obcov";
  std::string testName;
  std::vector<std::pair<std::string, std::string>> tags;
  std::vector<std::string> loadPaths;
  uint64_t persistedRunFlags = 0;
  bool dumpSuppressed = false;
  bool outputExplicit = false;
  talos::coverage::UUID runUUID{};
};

// The Clause 40 coverage scope of the elaborated instance named `path`.
talos_rt_status talos_rt_coverage_scope_for_path(talos_rt_context *context,
                                                 std::string_view path,
                                                 uint64_t &scopeID);

std::optional<int32_t>
talos_rt_coverage_fsm_instance_count(talos_rt_context *context,
                                     uint64_t coverageScopeID);

// Query immutable resolved covergroup type policy while the context mutex is
// held. This is internal runtime state, not a second public ABI surface.
talos_rt_status talos_rt_covergroup_strobe_unlocked(talos_rt_context *context,
                                                    uint64_t handle,
                                                    bool &strobe);

// Validate immutable ownership and the procedural mutability of an option
// before capturing a deferred write. Exactly one of handle/typeID is nonzero.
talos_rt_status
talos_rt_covergroup_validate_option_reference(talos_rt_context *context,
                                              uint64_t handle, uint64_t typeID,
                                              uint64_t itemID, uint32_t option);

/// Record a committed canonical state transition. The caller owns the context
/// mutex. Covered aliases are intentionally represented by separate bindings.
void talos_rt_coverage_record_transition_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    const uint8_t *changed, const uint8_t *newValue, const uint8_t *newUnknown);

/// Return whether a registered static state contributes any toggle
/// obligations. The caller owns the context mutex.
bool talos_rt_coverage_tracks_static_state_unlocked(
    const talos_rt_context *context, uint32_t staticID);

struct SampledHistoryState {
  uint64_t bitWidth = 0;
  uint64_t depth = 0;
  uint64_t count = 0;
  uint64_t next = 0;
  // The time of the last sample, which holds if there is one.
  uint64_t updateTime = 0;
  std::vector<uint8_t> value;
  std::vector<uint8_t> unknown;
};

struct StochasticQueueEntry {
  uint32_t jobValue = 0;
  uint32_t jobUnknown = 0;
  uint32_t informValue = 0;
  uint32_t informUnknown = 0;
  uint64_t addTime = 0;
};

// Explicit alignment keeps MSVC STL pair/node packing from under-aligning the
// 128-bit accumulator when this state is stored in an unordered_map.
struct alignas(16) StochasticQueueState {
  uint32_t type = 0;
  uint64_t maximumLength = 0;
  uint64_t head = 0;
  uint64_t count = 0;
  uint64_t maximumCount = 0;
  uint64_t numberOfAdds = 0;
  uint64_t firstAddTime = 0;
  uint64_t latestAddTime = 0;
  uint64_t shortestWait = UINT64_MAX;
  bool haveShortestWait = false;
  unsigned __int128 completedWait = 0;
  std::vector<StochasticQueueEntry> entries;
};

// Compact prefix trie for Clause 21.6 plusargs. Nodes and edges live in two
// contiguous vectors so startup performs no allocation per character. Every
// node records the earliest argv entry reaching that prefix, which makes both
// plusarg queries O(prefix length) without losing command-line order.
struct PlusargIndexNode {
  uint32_t firstArgument = UINT32_MAX;
  uint32_t firstEdge = UINT32_MAX;
};

struct PlusargIndexEdge {
  uint32_t nextNode = UINT32_MAX;
  uint32_t nextEdge = UINT32_MAX;
  uint8_t character = 0;
};

struct NativeObservedWriters {
  struct NetWriter {
    uint32_t users = 0;
    uint64_t token = 0;
    std::vector<uint32_t> originalContinuations;
  };
  std::unordered_map<uint32_t, uint32_t> rootUsers;
  std::vector<uint32_t> actorUsers;
  std::unordered_map<uint32_t, NetWriter> netWriters;
  // Distinct subscribed writers. XOR recovers the sole slot after an alias
  // or another subscription is removed, without rescanning the actor table.
  uint32_t activeActorCount = 0;
  uint32_t activeActorXor = 0;
  // The epoch belongs to the generated executable. Zero is never issued;
  // after saturation every read falls through to the exact writer guard.
  uint64_t *modelGuardEpoch = nullptr;
  void revokeOwnerGuard() {
    if (modelGuardEpoch && *modelGuardEpoch != UINT64_MAX)
      ++*modelGuardEpoch;
    modelGuardEpoch = nullptr;
  }
  ~NativeObservedWriters() { revokeOwnerGuard(); }
  bool clockHandoff = false;
  uint64_t nativeOwnerChecks = 0;
  // Whether the generated planes hold the last published value of every
  // watched object. Set with the first watch (VPICallbacks.cpp).
  bool (*planesHoldPublished)(talos_rt_context *) = nullptr;
};

struct NativeScopedWriteState {
  std::unordered_map<uint32_t, std::vector<uint32_t>> rootDependentActors;
  std::vector<uint32_t> unscopedActors;
  bool unscopedWritePending = false;
  bool readAliasLease = false;
  bool sourceClockPublishing = false;
  bool aliasReprepare = false;
  bool triedSettledClockViews = false;
  uint64_t recheckClockViewsAfter = UINT64_MAX;
  const talos_rt_native_periodic_alias_v1 *indexedClockViews = nullptr;
  uint32_t indexedViewCount = 0;
  bool reportedViewSelection = false;
  const talos_rt_native_periodic_clock_v2 *clocks = nullptr;
  uint32_t clockCount = 0;
  const talos_rt_native_periodic_alias_v1 *aliases = nullptr;
  uint32_t aliasCount = 0;
};

// Bound owner revocation table of a write-capable eval plan (see
// OwnerRevocation.cpp). The reverse index lists, for each static root, the
// owners with a row on it; holds count the reasons that keep an owner on its
// source route, and units the revoked owners each dispatch unit consults.
struct NativeOwnerRevocationState {
  const talos_rt_native_owner_revocation *table = nullptr;
  std::vector<uint32_t> rootOwnerStarts;
  std::vector<uint32_t> rootOwners;
  std::vector<uint32_t> unscopedOwners;
  std::vector<uint8_t> rootHeld;
  // Each owner maps to its NBA group's representative. The linked lists
  // start at the representative and list every owner in that group.
  std::vector<uint32_t> ownerGroup;
  std::vector<uint32_t> nextGroupMember;
  std::vector<uint32_t> ownerHolds;
  std::unordered_map<uint32_t, uint32_t> nbaRootGroup;
  std::vector<uint8_t> groupHasStaging;
  std::vector<uint8_t> groupWritesNBA;
  std::vector<uint32_t> groupsWithStaging;
  std::vector<uint32_t> unitHolds;
  // Owners with a nonzero hold.
  uint32_t transferredOwners = 0;
  bool unscopedHeld = false;
  bool allHeld = false;
  uint64_t transfers = 0;
  uint64_t rejoins = 0;
};

// VPI-writable gates without delays (IEEE 1800-2023 28.16, 38.32), from the
// first vpi_put_delays to one (VPIGateDelays.cpp): the rise, fall and
// turn-off delays VPI gave each gate, by actor code unit; the sites of those
// gates; the bytecode functions whose processes now run on bytecode, sorted;
// the roots the moved AOT actors write, which keep the owners that run those
// actors on their source route, and whether a moved actor's footprint is
// unknown; and the low polarity bank (28.6) of a conditional gate's output
// while its bytecode reaches the high bank, which schedules both as one
// strength pair.
struct VPIGateDelayState {
  std::unordered_map<uint64_t, std::array<uint64_t, 3>> delays;
  // By site index: whether the site is an output of a gate VPI gave delays.
  // Stores to every other gate's sites stay plain.
  std::vector<uint8_t> writtenSites;
  // Whether generated plan code drives a gate VPI gave delays
  // (TALOS_RT_VPI_GATE_SITE_PLAN_CODE).
  bool planCode = false;
  // The sorted bytecode functions the runtime moved to bytecode: those that
  // drive a gate VPI gave delays, and those that publish watched state before
  // a site drive (talos_rt_vpi_gate_watch_unlocked).
  std::vector<uint32_t> bytecodeFunctions;
  // For diagnostics: the tokens of the processes moved to bytecode, the
  // routes the delay writes took when they were applied (VPIGateRoute bits),
  // and the visits of written sites' drives that took the inertial path
  // (each bank of a strength pair is one visit, and a visit whose target
  // equals the pending one counts though it schedules nothing new).
  std::unordered_set<uint64_t> movedProcesses;
  uint8_t routes = 0;
  uint64_t siteStores = 0;
  std::unordered_set<uint32_t> writtenRoots;
  bool unscopedWriter = false;
  struct LowBank {
    bool pending = false;
    uint64_t codeUnit = 0;
    uint32_t component = 0;
    std::array<uint8_t, 32> handle{};
    uint64_t width = 0;
    bool fourState = false;
    std::vector<uint64_t> value, unknown;
  } lowBank;
};

// schedulerFinishRequested after the Final phase consumed a pending request.
inline constexpr uint32_t kSchedulerFinishConsumedByFinals = 2;

/// Tool invocation options as vpi_get_vlog_info reports them (IEEE 1800-2023
/// 38.17): the argument strings, entry zero the tool's name, and the argv
/// array that points at them.
struct InvocationArguments {
  std::vector<std::string> strings;
  std::vector<char *> pointers;
};

/// The arguments of the first context the process configured with an argument
/// vector, or null before one. The record is kept, unchanged and never freed,
/// for the rest of the process.
InvocationArguments *talos_rt_process_invocation_arguments() noexcept;

struct talos_rt_context {
  // Mutable state is guarded separately from logical execution. Evaluator
  // callbacks release `mutex` while arbitrary user code runs, but retain the
  // recursive transaction lock so another thread cannot interleave a state or
  // scheduler mutation. Nested calls on the evaluator thread re-enter both.
  TalosContextMutex mutex;
  TalosContextMutex transactionMutex;
  std::thread::id transactionOwner;
  uint32_t transactionDepth = 0;
  bool destroyPending = false;
  std::array<FileEntry, 31> mcd;
  // 0x80000000, 0x80000001, and 0x80000002 are the IEEE predefined stdin,
  // stdout, and stderr descriptors. Dynamic descriptors begin at index 3.
  std::vector<FileEntry> files;
  std::vector<uint32_t> freeFiles;
  std::vector<uint32_t> freeMCDs;
  std::unique_ptr<std::unordered_set<std::string>> sdfAnnotationLogs;
  // Command-line arguments introduced by '+', stored without that prefix in
  // the order they were given. $test$plusargs and $value$plusargs match
  // against these.
  std::vector<std::string> plusargs;
  // Full invocation arguments are retained only for a VPI-readable design.
  // They are never consulted by execution or the scheduler; vpi_get_vlog_info
  // snapshots them on explicit request. Without an active VPI context it
  // reports talos_rt_process_invocation_arguments() instead.
  std::vector<std::string> vpiArguments;
  std::vector<PlusargIndexNode> plusargIndexNodes;
  std::vector<PlusargIndexEdge> plusargIndexEdges;
  bool plusargIndexBuilt = false;
  // $timeformat override for %t. Until one is executed the format env's own
  // width, multiplier, and suffix govern, which is the design-precision
  // integer form IEEE specifies as the default.
  struct TimeFormatState {
    bool active = false;
    // Decimal exponent, in seconds, of the unit %t reports in.
    int32_t units = 0;
    uint32_t fractionDigits = 0;
    uint32_t width = 20;
    std::string suffix;
  } timeFormat;
  // Clause 20.16 queues are design-global and keyed by their explicit q_id.
  // Ordinary designs pay only for the empty map; successful initialization
  // allocates the fixed-capacity ring once, so add/remove remain O(1).
  std::unordered_map<int32_t, StochasticQueueState> stochasticQueues;
  std::shared_ptr<const uint8_t> errorLifetime;
  std::vector<ScheduledProcess> scheduledProcesses;
  const talos_rt_native_schedule_plan *nativeSchedulePlan = nullptr;
  // Some merged fragment of the installed plan is executable. The fragment
  // table is immutable, so installation classifies it once.
  bool nativeScheduleExecutableFragments = false;
  // The bits of the plan's Active activations in each of its ready sets. Only
  // for a plan whose coordinator asks the runtime for its Active and Inactive
  // work before an NBA commit; empty otherwise.
  std::vector<GeneratedActiveSet> nativeScheduleActiveSets;
  uint8_t nativeScheduleIngressMask = TALOS_RT_FANOUT_ROUTE_MASK;
  std::vector<talos::runtime::EvalNBAQueue *> nativeEvalNBAQueues;
  bool nativeStateInitialized = false;
  bool nativeStateSharingAllowed = false;
  bool nativeStateSharingRevokedByVPI = false;
  uint8_t *nativeStateValue = nullptr;
  uint8_t *nativeStateUnknown = nullptr;
  uint64_t nativeStateBitCount = 0;
  std::unique_ptr<NativeUnknownSummary> nativeUnknownSummary;
  // Addressing permission for native fragments in either scheduler.
  // This does not authorize static fanout, NBA elision, or two-state execution.
  uint32_t *nativeStateSpecializationFast = nullptr;
  // The generated slow-root bitset (talos_rt_v1_native_state_bind_slow_roots):
  // a clear bit answers the per-root addressing guard without a call.
  uint64_t *nativeStateSlowRoots = nullptr;
  uint32_t nativeStateSlowRootWords = 0;
  const talos_rt_static_nba_root *nativeScheduleNBARoots = nullptr;
  uint32_t nativeScheduleNBARootCount = 0;
  const talos_rt_static_nba_site *nativeScheduleNBASites = nullptr;
  uint64_t nativeScheduleNBASiteCount = 0;
  const talos_rt_static_fanout_entry *nativeScheduleFanoutEntries = nullptr;
  uint64_t nativeScheduleFanoutEntryCount = 0;
  const talos_rt_static_actor_root *nativeScheduleActorRoots = nullptr;
  uint64_t nativeScheduleActorRootCount = 0;
  std::vector<std::pair<uint64_t, uint64_t>> nativeScheduleActorRootRanges;
  std::vector<uint32_t> nativeScheduleNBASiteIndex;
  std::vector<uint32_t> nativeScheduleNBARootIndex;
  std::vector<talos_rt_process_instance_v1 *> nativeScheduleActors;
  std::vector<uint64_t> nativeScheduleActorTokens;
  std::vector<size_t> nativeScheduleActorIndices;
  // Actors created at their wait (TALOS_RT_SPAWN_STARTED) that the root
  // initializer's completion has not armed yet.
  std::vector<std::pair<uint32_t, const talos_rt_process_start_v1 *>>
      nativeScheduleStartedPending;
  // The plan's merged fragments grouped by actor slot (CSR: fragment indices
  // of slot s are [starts[s], starts[s + 1]) in plan order), built on the
  // first time-zero arming of the plan it names.
  const talos_rt_native_merged_fragment *nativeScheduleMergedByActorSource =
      nullptr;
  std::vector<uint64_t> nativeScheduleMergedByActorStarts;
  std::vector<uint64_t> nativeScheduleMergedByActor;
  // The coordinator stopped at a cut for runtime work (runtime_yield): the
  // scheduler loop owes it a call once the runtime has nothing below the
  // cut's region (Inactive: deferred owners; Observed: staging), or earlier for
  // new ingress. Progress is schedulerSlotProgress at the yield.
  bool nativeScheduleCoordinatorYielded = false;
  // Set while the scheduler loop's call of the coordinator runs.
  bool nativeScheduleCoordinatorRunning = false;
  uint32_t nativeScheduleCoordinatorYieldRegion = 0;
  uint64_t nativeScheduleCoordinatorYieldProgress = 0;
  std::vector<talos_rt_native_schedule_node> nativeScheduleNodes;
  const talos_rt_native_schedule_node *nativeScheduleNodeSource = nullptr;
  std::vector<std::vector<std::pair<uint32_t, uint32_t>>>
      nativeScheduleActorNodes;
  talos::runtime::CursorReadySet nativeScheduleReadyNodes;
  std::vector<uint32_t> nativeScheduleFanoutNodes;
  std::vector<std::pair<uint64_t, uint64_t>> nativeScheduleFanoutRanges;
  // The waits that static fanout owns while the plan is installed: the sorted
  // continuations of actor slot s are [starts[s], starts[s + 1]).
  std::vector<uint32_t> nativeScheduleOwnedWaitStarts;
  std::vector<uint32_t> nativeScheduleOwnedWaits;
  // Indices of the immutable fanout entries routed to the runtime. Periodic
  // handoff validation inspects only these instead of the whole table.
  std::vector<uint64_t> nativeScheduleRuntimeFanoutIndices;
  // The other entries, sorted by root, actor and continuation. An exclusive
  // clock loop looks up the owner of each live clock wait as it is entered.
  std::vector<uint64_t> nativePeriodicFanoutByActor;
  // The entries routed to the runtime whose waits static fanout owns, and
  // their range for each root. The others only describe a wait that has a
  // subscription.
  std::vector<uint64_t> nativePeriodicOwnedFanoutIndices;
  std::vector<std::pair<uint64_t, uint64_t>> nativePeriodicRuntimeFanoutRanges;
  uint32_t nativeScheduleMinimumActivatedNode = UINT32_MAX;
  bool nativeScheduleClockIngressPending = false;
  uint32_t nativeScheduleDirectActorSlot = UINT32_MAX;
  uint32_t nativeScheduleCheckpointActorSlot = UINT32_MAX;
  uint32_t nativeScheduleCheckpointContinuation = 0;
  talos_rt_native_checkpoint_callback nativeScheduleCheckpointCallback =
      nullptr;
  std::vector<uint64_t> nativeScheduleDeadlines;
  std::vector<uint32_t> nativeScheduleDeadlineHeap;
  std::vector<uint32_t> nativeScheduleDeadlinePositions;
  std::vector<talos_rt_aot_deopt_actor> nativeScheduleSnapshotActors;
  std::vector<talos_rt_aot_deopt_nba> nativeScheduleSnapshotNBAs;
  bool nativeScheduleRunning = false;
  uint8_t prioritySignalPending = 0;
  // Generated clock-occurrence waits can be armed without a subscription.
  // Once a slot-final wait is armed, include it in native region arbitration.
  bool nativeSlotFinalWaitArmed = false;
  bool nativeScheduleDeoptimized = false;
  bool nativeScheduleExternalWritePending = false;
  // A generated eval cut returned its continuation to the plan entry so the
  // runtime runs foreign or Pre-NBA work first, or a body that a checkpoint ran
  // stopped at an Active handoff; run_aot hands off, not deopts.
  bool nativeScheduleEvalCutHandoff = false;
  std::unordered_set<uint32_t> nativeScheduleTransientDirtyRoots;
  std::unordered_set<uint32_t> nativeSchedulePersistentDirtyRoots;
  std::vector<uint64_t> nativeScheduleTransientDirtyMask;
  std::vector<uint64_t> nativeSchedulePersistentDirtyMask;
  std::vector<uint64_t> nativeScheduleTransientDirtySummary;
  std::vector<uint64_t> nativeSchedulePersistentDirtySummary;
  bool nativeScheduleDirtyRootsPresent = false;
  bool nativeScheduleAVX2 = false;
  bool nativeScheduleGuardedFanoutActive = false;
  uint32_t nativeScheduleForcedSlot = UINT32_MAX;
  bool nativeScheduleSingleStep = false;
  bool nativeScheduleForcedExecuted = false;
  bool nativeScheduleControlOnly = false;
  bool nativeScheduleProcessFilterActive = false;
  uint64_t nativeScheduleForcedProcessToken = 0;
  bool nativeScheduleStopAtCleanBoundary = false;
  bool nativeScheduleCleanBoundaryReached = false;
  // Set only while a live VPI registration can observe running design state.
  // Static startup inspection leaves this false, so loading an otherwise
  // inert read-only VPI library does not perturb the Tier-1 hot path.
  bool vpiObservationDemand = false;
  // A static eval island may use exact fanout only after periodic preparation
  // has proved that no runtime Clause 31 primary is generated-writable.
  bool nativeStaticEvalIslandCertified = false;
  bool nativeScheduleDesignTaskFilterActive = false;
  // Skip cohort construction while a rejected bytecode batch drains.
  // Keep this beside the native filter booleans so
  // the hot dispatcher needs one byte test rather than re-reading the cold
  // cohort object on every arbitration.
  bool designReadyCohortExactScan = false;
  uint64_t nativeScheduleForcedDesignTask = 0;
  uint64_t processDelayEpoch = 0;
  uint64_t nativePeriodicDelayEpoch = 0;
  uint64_t nativePeriodicRuntimeDeadline = UINT64_MAX;
  // The control record the prepared periodic loop reads. Valid while the loop
  // runs (preparePeriodicClock).
  talos_rt_native_periodic_control_v1 *nativePeriodicControl = nullptr;
  std::vector<uint32_t> nativePeriodicClockActorSlots;
  // Forwarders executed by this prepared clock projection. Only the matching
  // publication may subsume their ordinary runtime activation.
  std::vector<uint32_t> nativePeriodicAliasContinuations;
  std::vector<uint32_t> nativePeriodicAliasSlots;
  uint64_t nativePeriodicPublicationHandle = 0;
  // The signal range that generated code is publishing after it has arranged
  // the wakes of every direct static reader itself, so that the runtime does
  // not wake them for the same change again.
  uint64_t nativeGeneratedWakeHandle = 0;
  // Derived solely from immutable installed-plan tables. Live subscriptions
  // and external overrides are still checked at every periodic re-entry.
  GeneratedWriteRanges nativePeriodicGeneratedWrites;
  talos::runtime::FlatU64Map<size_t> scheduledProcessIndices;
  // Active instances only: suspended task callers are reindexed on return.
  // Multiple registration retains the earliest scheduler token semantics.
  std::unordered_multimap<talos_rt_process_instance_v1 *, uint64_t>
      scheduledProcessTokens;
  talos::runtime::FlatU64Set nativePollCandidates;
  // Index hints for the small ready sets ranked at a generated NBA cut.
  // Compaction or retirement can move a token. Validate it on every hit.
  std::array<size_t, 16> nativeRankIndexHints{};
  // Final procedures become candidates on entry to the final phase (9.2.3).
  talos::runtime::FlatU64Set dormantNativeFinals;
  // A repeated cut on one edge can see exactly the same parked Observed
  // waits. Execution, publication, time or a changed candidate set expires
  // this proof; the stored tokens never refer into movable process storage.
  struct ObservedWaitsAtNBACut {
    uint64_t time = 0, progress = 0, epoch = 0, sequence = 0, generation = 0;
    std::vector<uint64_t> tokens;
  } observedWaitsAtNBACut;
  NativeReadyPublicationBatch *nativeReadyPublicationBatch = nullptr;
  uint64_t nextReadyBatchTicket = 0;
  // Lazy min-heap of (wake time, process token), or the id of a design task
  // with the top bit set. Stale entries are discarded when queried after a
  // process resumes, changes wait kind, or terminates.
  std::vector<std::pair<uint64_t, uint64_t>> scheduledProcessDelayHeap;
  bool scheduledFinalProcessPresent = false;
  std::unordered_set<uint64_t> unstartedActiveActors;
  std::unordered_set<uint64_t> unstartedFinalActors;
  // The processes that have stopped at an Active handoff. One that has gone on
  // stays here until the next query.
  std::vector<uint64_t> activeHandoffActors;
  talos::runtime::FlatU64Map<SignalValueSnapshot> signalValueSnapshots;
  using SignalSubscriptionBucketMap =
      std::unordered_map<SignalSubscriptionBucketKey,
                         std::vector<SignalSubscriptionBucketEntry>,
                         SignalSubscriptionBucketKeyHash>;
  SignalSubscriptionBucketMap signalSubscriptionBuckets;
  // The buckets of static-state objects again, by object id and sorted by
  // page (the wide page first), so a publication reaches them without hashing
  // (two-tier B2 S4). The map stays their owner; its node addresses are
  // stable. Ids from kIndexedStaticSignalObjects on use the map alone.
  struct StaticSignalBucketPage {
    int64_t page = 0;
    std::vector<SignalSubscriptionBucketEntry> *bucket = nullptr;
  };
  std::vector<std::vector<StaticSignalBucketPage>> staticSignalBucketPages;
  // Released subscriptions and emptied bucket nodes, reused by the next
  // signal wait. A process that re-arms the same wait every clock cycle then
  // allocates nothing.
  std::vector<std::unique_ptr<SignalSubscription>> signalSubscriptionPool;
  std::vector<SignalSubscriptionBucketMap::node_type> signalSubscriptionNodes;
  std::array<uint64_t, 256> signalSubscriptionObjectFilter{};
  PublicationBatch publicationBatch;
  // Dynamic native subscriptions are omitted from the frozen AOT fanout.
  // Computed waits and custom Clause 31.5 descriptors share this already-hot
  // specialization guard instead of adding a transition-path feature probe.
  uint64_t nativeDynamicSignalSubscriptions = 0;
  uint64_t nativeComputedSignalSubscriptions = 0;
  // Immutable observer descriptors are executable code inventory, not live
  // wakeups. Only a registered suspend.observe wait invalidates generated AOT
  // closure. Owner-local registration bits make this an allocation-free O(1)
  // count; synchronous timing-condition evaluators never increment it.
  uint64_t activeComputedObserverWaiterCount = 0;
  std::vector<uint64_t> pendingNativeComputedWaiters;
  std::vector<uint64_t> pendingDesignComputedWaiters;
  // Subscriptions of `iff` waits (SignalSubscription::conditional()).
  uint64_t conditionalSignalSubscriptions = 0;
  uint64_t schedulerSelectionGeneration = 1;
  bool signalDiagnosticsEnabled = false;
  // Present only under --debug-check-wakeups.
  std::unique_ptr<WakeupCheck> wakeupCheck;
  bool signalDiagnosticsReport = false;
  SignalSubscriptionDiagnostics signalDiagnostics;
  // Processes created at their wait (TALOS_RT_SPAWN_STARTED): how each was
  // armed and how its time-zero activation was routed. Reported with the
  // signal diagnostics.
  struct {
    uint64_t armed = 0;
    uint64_t staticWaits = 0;
    uint64_t subscribedWaits = 0;
    uint64_t timeZeroReadyBits = 0;
    uint64_t timeZeroNodes = 0;
    uint64_t entryReplays = 0;
    uint64_t timeZeroEntryReplays = 0;
    // Activations of those owners through their process bodies (runtime
    // nodes, checkpoint drains, fallback), all and after time zero.
    uint64_t bodyActivations = 0;
    uint64_t bodyActivationsAfterTimeZero = 0;
    // Virtual owners (TALOS_RT_SPAWN_VIRTUAL) given a frame to run outside
    // the generated coordinator.
    uint64_t virtualMaterializations = 0;
  } startedOwnerDiagnostics;
  std::vector<ScheduledNBA> scheduledNBAs;
  // Lower bound on the regions of all entries added since the queue was last
  // empty. Cancellation, clipping and compaction may leave it conservative;
  // a due entry at this bound still proves the scan has found the minimum.
  uint32_t scheduledNBARegionLowerBound = UINT32_MAX;
  // Set membership only. Actual value-changing events retain their original
  // order and payloads in scheduledNBAs.
  std::vector<uint64_t> genericPendingNBARoots;
  void indexGenericNBAEnqueue();
  void recordNBAEnqueue() {
    if (!genericPendingNBARoots.empty())
      indexGenericNBAEnqueue();
    uint32_t region = scheduledNBAs.back().execRegion;
    scheduledNBARegionLowerBound =
        scheduledNBAs.size() == 1
            ? region
            : std::min(scheduledNBARegionLowerBound, region);
    if (signalDiagnosticsEnabled)
      ++signalDiagnostics.nbaQueueEnqueues;
    if (generatedNBAsOrdered || wakeupCheck) [[unlikely]]
      indexOrderedNBA(scheduledNBAs.back());
  }
  /// Sets the bit of the update's variable in the plan's nba_queued_roots, or
  /// tells the wake-up check that the order was not asked for.
  void indexOrderedNBA(const ScheduledNBA &update);
  void enqueueNBA(ScheduledNBA &&update) {
    scheduledNBAs.push_back(std::move(update));
    recordNBAEnqueue();
  }
  // Path-delay events have one live entry per destination bit. Keeping them
  // in an ordered keyed calendar lets pulse rejection remove a superseded
  // long-delay event directly instead of leaving a tombstone in the generic
  // NBA vector for every transition.
  InertialCalendar scheduledInertialPathNBAs;
  std::unordered_map<InertialDriverSite, InertialDriverPending,
                     InertialDriverSiteHash>
      inertialDriverPending;
  std::unordered_map<uint64_t, InertialNetPending> inertialNetPending;
  // The delivered strengths of each delayed root, indexed by
  // NetAliasCache::delayedRootId(root). Zero means not yet explicitly set.
  std::vector<uint16_t> deliveredNetStrengths;
  // Current channel records and the snapshots passed on by delayed nets.
  std::unordered_map<uint64_t, std::shared_ptr<const SwitchNetRecord>>
      switchNetRecords;
  std::unordered_map<uint64_t, SwitchNetView> switchNetViews;
  uint64_t switchNetVersion = 0;
  bool schedulerApplyingNativeUpdate = false;
  std::vector<StaticNBAAccumulator> staticNBAAccumulators;
  bool staticNBAAccumulatorsPending = false;
  size_t staticNBAPendingAccumulatorCount = 0;
  // Head of the pending chain. A partial drain can leave stale links, so
  // only a complete chain of live roots proves independence.
  uint32_t lastStaticNBAAccumulator = UINT32_MAX;
  std::vector<uint8_t> staticNBASlowRoots;
  bool staticNBASlowRootsPresent = false;
  // Roots with TALOS_RT_STATIC_NBA_SEPARATE_EVENTS sites.
  std::vector<uint8_t> staticNBASeparateRoots;
  std::vector<uint8_t> staticNBARootHasFanout;
  // A clocking event that the runtime tracks reads one of these roots.
  bool clockingEventOnNBARoot = false;
  std::vector<uint8_t> nativeScheduleGeneratedNBAStageCounts;
  std::vector<uint64_t> nativeScheduleGeneratedNBAOffsets;
  bool nativeScheduleGeneratedBatchEligible = false;
  bool nativeScheduleHasGeneratedNBAAccumulators = false;
  TimedUpdateQueue<ScheduledManagedNBA> scheduledManagedNBAs;
  // Mixed barriers retain vector positions until one final compaction.
  bool schedulerDrainingNBAQueues = false;
  std::vector<ScheduledDesignNBA> scheduledDesignNBAs;
  std::vector<ScheduledDesignEvent> scheduledDesignEvents;
  ScheduledPassSwitchEvents scheduledPassSwitchEvents;
  std::unordered_map<uint32_t, DelayedPassSwitchPending>
      delayedPassSwitchPending;
  std::unordered_map<uint64_t, DelayedMosPending> delayedMosPending;
  std::unordered_map<uint32_t, DelayedMosControl> delayedMosControls;
  std::unordered_map<uint64_t, uint16_t> delayedMosContributions;
  std::vector<ScheduledDesignTask> scheduledDesignTasks;
  talos::runtime::FlatU64Map<size_t> scheduledDesignTaskIndices;
  // The tasks that may be ready. One that sleeps until a later time is in
  // scheduledProcessDelayHeap instead (talos_rt_index_design_task_unlocked),
  // one that waits for a signal in neither.
  talos::runtime::FlatU64Set designPollCandidates;
  // Logical processes that suspended for a post-Observed resumption, native
  // tokens tagged with TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG. Promotion keeps
  // the entries still waiting and drops the rest.
  std::vector<uint64_t> postObservedResumptions;
  // Whether a suspend() or resume() may have repeated an entry of
  // `postObservedResumptions` since the last promotion.
  bool postObservedMayRepeat = false;
  // Logical processes with a computed wait for whose clocking block clause the
  // clocking event occurred, while the clocking block event is still to come in
  // this time step: in the Observed region of `blockEventTime` and
  // `blockEventEpoch`, and stale after it. resume() reads them.
  talos::runtime::FlatU64Set blockEventWaiters;
  uint64_t blockEventTime = 0;
  uint64_t blockEventEpoch = 0;
  // Suspended logical processes whose whole wait resumes in or after Observed.
  // An occurrence they have latched is dropped when that region passes
  // (talos_rt_observed_region_passed_unlocked).
  talos::runtime::FlatU64Set suspendedObservedWaiters;
  ReusableByteBufferPool designTaskFrames;
  uint64_t nextSchedulerSequence = 1;
  uint64_t nextDynamicEventID = 1;
  uint64_t nextNativeProcessToken = 1;
  uint32_t nextNativeAutomaticID = 1;
  uint64_t nextDesignTaskID = 1;
  // process class objects outlive the execution represented by their tokens.
  // Keep their shared dynamic-object identities with the scheduler tombstones,
  // independently of VPI sessions and without retaining managed objects.
  std::unordered_map<uint64_t, uint64_t> processObjectIdentities;
  uint64_t nextProcessInsertionSequence = 1;
  uint64_t nextWaitSequence = 1;
  // Advances with every successful mutation of a mailbox's queue and with every
  // process that stops waiting for one, the only events that change a
  // mailbox's readiness. A mailbox wait found not ready
  // keeps the generation read before it polled (in its waitGenerations, which
  // every wait arm clears) and is not polled again until this moves
  // (two-tier B5).
  std::atomic<uint64_t> mailboxGeneration{1};
  // The processes blocked on mailboxes, in arrival order.
  std::vector<MailboxWaiter> mailboxWaiters;
  // What the last selected mailbox waiter resumed for, until its continuation
  // takes it. An untyped get that has checked the message type and found
  // another leaves it here for the next operation to drop. `mailbox` only
  // identifies the object, which a new mailbox may replace; it is not
  // dereferenced.
  struct {
    talos_rt_object_v1 *mailbox = nullptr;
    uint32_t kind = 0;
    uint64_t process = 0;
    bool checked = false;
    MailboxView view;
  } mailboxGrant;
  uint64_t activeDesignTaskID = 0;
  ScheduledDesignTask *activeDesignTask = nullptr;
  // The executing tasks one of whose statements runs another process now, as
  // $monitoron runs the monitor, innermost first. They are in neither
  // activeDesignTask nor scheduledDesignTasks.
  struct PrimingDesignTask {
    const ScheduledDesignTask *task = nullptr;
    const PrimingDesignTask *outer = nullptr;
  };
  const PrimingDesignTask *primingDesignTask = nullptr;
  uint32_t activeDesignTaskPhase = 0;
  bool activeWaitOrderFailed = false;
  uint32_t activeHomeRegion = UINT32_MAX;
  uint32_t activeExecRegion = UINT32_MAX;
  uint64_t activeLogicalProcessToken = 0;
  // A resume() can evaluate another process's wait and nest more calls to
  // resume(). These callers still have live activations (IEEE 1800-2023 9.7).
  struct ResumingProcess {
    uint64_t logical;
    uint64_t parent;
    const ResumingProcess *outer;
  };
  const ResumingProcess *resumingProcess = nullptr;
  // While a nonblocking update commits, the top-level logical process that
  // scheduled it (TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES, 9.2.2.2.1).
  uint64_t updatingLogicalProcessToken = 0;
  uint64_t activeProgramOwner = 0;
  bool controlEscapePending = false;
  // IEEE 1800-2023 35.9: the control activation whose disable the import call
  // that just returned reports. The dispatch of its caller takes it and ends
  // what the target holds of that caller (9.6.2).
  uint64_t dpiDisabledControl = 0;
  // IEEE 1800-2023 35.5.1.5, 35.8: the callers that context import calls
  // left on the host stack while the exported tasks they called run
  // (innermost last). An exported task runs on its caller's thread, so a kill
  // of that thread (9.7), a disable fork run by an ancestor of it (9.6.3) or
  // a $exit (24.7) reaches the caller too. The caller is only marked killed:
  // its activation ends itself once the import call reports the kill.
  struct DpiHostActivation {
    uint64_t logical = 0;
    uint64_t parent = 0;
    // The logical process running the exported task the call entered.
    uint64_t exportTask = 0;
    // The caller's controls, outermost first, while it is parked, and the
    // outermost of them that a disable has targeted (35.9): the exported task
    // then returns 1, and the caller leaves that control once the import
    // call returns.
    const std::vector<uint64_t> *controls = nullptr;
    uint64_t disabledControl = 0;
  };
  std::vector<DpiHostActivation> dpiHostActivations;
  // Bytecode tasks are removed from the scheduler vector while executing.
  // Preserve their logical parent so ancestor-directed process control can
  // still identify that the active activation belongs to the target tree.
  uint64_t activeLogicalProcessParent = 0;
  // The `originProcess` of the active process.
  uint64_t activeOriginProcess = 0;
  // The logical process in whose run a VPI client's callback executes. What
  // the callback changes is no write of that process (9.2.2.2.1).
  uint64_t clientCallbackProcess = 0;
  // Process tokens are never reused. Remember live logical processes known to
  // have owned a child so the overwhelmingly common childless termination can
  // skip a full native/design task scan. Natural termination erases the mark;
  // any conservative stale-live mark only causes the old exact scan.
  std::unordered_set<uint64_t> logicalProcessParentsWithChildren;
  // Terminated (finished or killed) logical processes that forked, mapped to
  // their own parents. Their surviving subprocesses keep them as parents, so
  // the chain still leads from every ancestor to them. Pruned once no live
  // process descends from an entry.
  std::unordered_map<uint64_t, uint64_t> finishedProcessParents;
  // Size at which recording another finished parent prunes the links first.
  // This bounds them between scheduler compactions and on executors without
  // compaction.
  size_t finishedProcessParentsPruneSize = 64;
  // A bytecode design task is moved out of the scheduler vector while it
  // executes, so its lane-local stream cannot be rediscovered by token.
  RandomStream *activeRandom = nullptr;
  // Static AOT actor slot bound while a generated eval activation executes
  // thread-local random operations without an active runtime process token.
  uint32_t activeRandomActorSlot = UINT32_MAX;
  uint64_t monitorLogicalProcessToken = 0;
  bool monitorEnabled = true;
  std::vector<uint64_t> activeControls;
  talos_rt_process_instance_v1 *activeNativeProcess = nullptr;
  bool designTaskExecuting = false;
  bool schedulerCompactionPending = false;
  size_t schedulerDeadProcessCount = 0;
  size_t schedulerDeadDesignTaskCount = 0;
  TerminatedTokenSet terminatedDesignTasks;
  TerminatedTokenSet terminatedNativeProcesses;
  // Logical processes whose handle process::self() returned while they ran.
  // Only these keep their random state once they end (IEEE 1800-2023 9.7).
  std::unordered_set<uint64_t> exposedProcessHandles;
  // Forced cancellation is a terminal process::KILLED state, while ordinary
  // completion remains process::FINISHED. These sets are subsets of the two
  // terminated sets above so await/join readiness stays reason-independent.
  TerminatedTokenSet killedDesignTasks;
  TerminatedTokenSet killedNativeProcesses;
  uint64_t nextControlActivation = 1;
  std::unordered_map<uint64_t, ControlActivation> controlActivations;
  std::unordered_set<uint64_t> initializedStaticSites;
  uint64_t deferredImmediateTime = UINT64_MAX;
  std::unordered_map<uint64_t, std::unordered_set<uint64_t>>
      deferredImmediateSites;
  struct DeferredImmediateReport {
    uint64_t logicalProcess = 0;
    uint64_t assertion = 0;
    // The first control that the process was in, such as its outermost block,
    // which can end before a disable of it flushes the report (16.4.4).
    uint64_t outermostTarget = 0;
  };
  uint64_t nextDeferredImmediateTicket = 1;
  // Pending reports queued by a generated activation, which runs outside any
  // runtime process. Their evaluators run in this time slot's Observed or
  // Postponed region, so a generated loop must hand the slot to the runtime
  // before it advances time (IEEE 1800-2023 4.5, 16.4.1).
  uint64_t generatedDeferredReports = 0;
  std::unordered_map<uint64_t, DeferredImmediateReport>
      deferredImmediateReports;
  std::unordered_map<uint64_t, std::unordered_set<uint64_t>>
      deferredImmediateProcessReports;
  std::unordered_map<uint64_t, std::unordered_set<uint64_t>>
      deferredImmediateAssertionReports;
  // Per-identity nondefault IEEE assertion-control bits. See Runtime.cpp for
  // the compact bit layout; absent entries have the all-enabled defaults.
  std::unordered_map<uint64_t, uint64_t> assertionControlStates;
  // Per-identity generation advanced by every effective Kill. Concurrent
  // monitors and queued reports snapshot this value so Kill can invalidate
  // live work without exposing compiler-owned state to the runtime.
  std::unordered_map<uint64_t, uint64_t> assertionKillEpochs;
  std::unordered_map<uint32_t, NativeStaticState> nativeStaticStates;
  // Lazily sorted interval index for reflection/VPI range lookups.
  mutable std::vector<NativeStaticStateRange> nativeStaticStateRanges;
  mutable bool nativeStaticStateRangesValid = false;
  // Every registered static state lies within the execution's state planes.
  // The layout only grows by registration, which clears this.
  bool nativeStaticStatesWithinPlanes = false;
  std::vector<NativeStaticState> nativeScheduleStaticStateIndex;
  std::vector<uint8_t> nativeScheduleStaticStateFanoutEdges;
  std::unordered_map<uint32_t, NativeAutomaticState> nativeAutomaticStates;
  // Ids of the automatic states each design task owns, so its termination
  // releases them without walking every automatic state (two-tier B5). An
  // entry may be stale (state released early, or a failed publication whose id
  // a later state reuses); release skips states not owned by the task.
  struct DesignTaskAutomaticStates {
    std::vector<uint32_t> ids;
    // Publication drops stale ids once the list reaches this size.
    size_t compactAt = 64;
  };
  std::unordered_map<uint64_t, DesignTaskAutomaticStates>
      designTaskAutomaticStates;
  // Holds on a state can belong to a different activation than its owner.
  using FrameReferenceHolds = std::unordered_map<uint32_t, uint64_t>;
  struct FrameReferences {
    std::unordered_map<talos_rt_process_instance_v1 *, FrameReferenceHolds>
        nativeProcesses;
    std::unordered_map<uint64_t, FrameReferenceHolds> designTasks;
  };
  std::unique_ptr<FrameReferences> frameReferences;
  std::map<uint64_t, EventState> events;
  talos::runtime::FlatU64Map<ImportBinding> imports;
  std::vector<std::unique_ptr<DpiScopeHandle>> dpiScopes;
  // The immutable names are owned by the handles in dpiScopes.
  std::unordered_map<std::string_view, DpiScopeHandle *> dpiScopesByName;
  size_t schedulerCursor = 0;
  uint64_t schedulerEpoch = 1;
  uint64_t schedulerTime = 0;
  uint64_t schedulerPreponedTime = UINT64_MAX;
  // Per-slot work at the start of a time slot, one byte so designs without any
  // test it once. The observer bit is set once a computed observer registers
  // the compiler-reserved Preponed event dependency; it stays set because
  // those detached observers are design-lifetime services. The VPI signal bit
  // is set while a cbSignal callback is registered (IEEE 1800-2023 38.36.3).
  // A generated clock loop's per-step handoff test reads the same byte
  // (kHandoffSlotHook).
  uint16_t preponedSlotHooks = 0;
  // The time step whose Postponed region changed the coverage that a process
  // waits for. The waits wake when a later step begins, whatever begins it
  // (IEEE 1800-2023 4.4.2.9, 9.4.3, 19.3). UINT64_MAX: none.
  uint64_t coverageStep = UINT64_MAX;
  // The state bit that changes as each time step begins and the handle that
  // its waits know (talos_rt_v1_time_step_notify). `timeStepPublished` is the
  // time of the last step whose waits have been woken, by the runtime or by the
  // generated loop that entered the step: a step begins once, although the
  // runtime can enter it again in the middle, at a checkpoint.
  uint64_t timeStepBit = UINT64_MAX;
  uint64_t timeStepHandle = UINT64_MAX;
  uint64_t timeStepPublished = UINT64_MAX;
  // End-of-slot (Postponed) work a generated periodic loop must hand to the
  // runtime: kDumpSlotHook while a VCD or extended VCD file is open (IEEE
  // 1800-2023 21.7). The loop reads this byte through its periodic control.
  uint8_t postponedSlotHooks = 0;
  // The dump hook closed the last dump file while a generated exclusive loop
  // still tests the byte it read on entry: that loop leaves at once and the
  // runtime re-enters it through a transient handoff (one slot), which then
  // reads zero. Cleared by that handoff.
  bool postponedHooksDisarmed = false;
  // The $monitor and $fmonitor processes (MonitorWaits.cpp), how many of them
  // do not wait now, and where findWaiter begins.
  std::vector<MonitorWaiter> monitorWaiters;
  size_t runningMonitors = 0;
  size_t monitorWaiterHint = 0;
  // The time step whose end last evaluated the monitors.
  uint64_t monitorStep = UINT64_MAX;
  // What the evaluation of the monitor `monitorReader` has reported.
  std::vector<MonitorRead> monitorReads;
  uint64_t monitorReader = UINT64_MAX;
  // The comparisons of the watched words, for the generated loop: one or two,
  // for the planes of the state, for each word. The addresses point into the
  // image at `slotWatchPlane`.
  talos_rt_slot_watches_v1 slotWatches{};
  std::vector<talos_rt_slot_watch_v1> slotWatchEntries;
  const uint8_t *slotWatchPlane = nullptr;
  uint32_t slotWatchPlanes = 0;
  // The last end-of-slot evaluation woke a monitor inside a generated loop. The
  // loop then hands the slot to the runtime once to run it.
  bool postponedObserversPending = false;
  // Observer results of evaluateNativeComputedWaiters, reused across calls;
  // a nested evaluation uses its own buffers.
  std::vector<uint64_t> observerValueScratch;
  std::vector<uint64_t> observerUnknownScratch;
  bool observerScratchInUse = false;
  uint64_t schedulerSlotProgress = 0;
  // From this many steps of a time slot on, each run of a process is looked at
  // (SlotConvergence.h).
  static constexpr uint64_t kSlotWatchStart = 256;
  uint64_t schedulerSlotWatch = kSlotWatchStart;
  uint64_t convergeLimit = 100'000'000;
  std::unique_ptr<SlotRuns> slotRuns;
  // Counts what may have changed something other than variables and nets
  // outside of a step of the scheduler, or may be seen from outside: code of
  // VPI applications, wait expressions that write, output, new processes, and
  // events that begin their triggered state (SlotConvergence.h).
  uint64_t hiddenChanges = 0;
  // The time step in which the generated coordinator does not run any more.
  uint64_t runtimeAloneTime = UINT64_MAX;
  // The planes that generated code writes, from its startup on.
  const uint8_t *generatedStateValue = nullptr;
  const uint8_t *generatedStateUnknown = nullptr;
  uint64_t generatedStateBytes = 0;
  // talos_rt_v1_context_set_process_sources.
  const uint64_t *processSourceIDs = nullptr;
  const uint32_t *processSourceNames = nullptr;
  const char *processSourceTexts = nullptr;
  uint64_t processSourceCount = 0;
  // talos_rt_v1_context_set_net_names.
  const uint64_t *netNameOffsets = nullptr;
  const uint32_t *netNames = nullptr;
  const char *netNameTexts = nullptr;
  uint64_t netNameCount = 0;
  bool schedulerRunningFinals = false;
  // IEEE 1800-2023 4.5: finish the Reactive through Re-NBA iteration
  // before returning to Active. Retain this cursor across scheduler reentry.
  bool schedulerDrainingReactive = false;
  // Counts the times the scheduler left the active region set for the
  // Observed region and those after it (IEEE 1800-2023 4.5): selecting
  // Observed work, promoting the Post-Observed resumptions, or draining the
  // reactive region set.
  uint64_t observedRegionEpoch = 0;
  // Termination polls only observe this monotonic latch; they do not publish
  // or consume other context state. Keep it atomic so polling needs neither
  // a context transaction nor the scheduler mutex. Associated finish status
  // and final-process state remain protected by the existing transaction.
  // Nonzero once termination was requested. Entering the Final phase
  // replaces a pending request (1) with kSchedulerFinishConsumedByFinals, so
  // generated polls inside final procedures only observe a $finish executed
  // there (IEEE 1800-2023 9.2.3); the scheduler still sees a nonzero latch.
  std::atomic<uint32_t> schedulerFinishRequested{0};
  // An explicit termination request made while a final procedure is active
  // suppresses every remaining final procedure (IEEE 1800-2017 9.2.3).
  bool schedulerFinalsAborted = false;
  // Program completion is event-driven: each owned logical process is
  // registered once and removed once, so ordinary scheduler selection never
  // scans for 24.7 completion.
  std::unordered_map<uint64_t, std::unordered_set<uint64_t>> programProcesses;
  // The live initial procedures of each program. When the last one ends, the
  // program terminates its remaining threads (IEEE 1800-2023 24.3): its owner
  // waits in endedPrograms for talos_rt_end_programs, which kills them once
  // the ending activation has returned, before any other process runs.
  std::unordered_map<uint64_t, std::unordered_set<uint64_t>> programRoots;
  std::vector<uint64_t> endedPrograms;
  std::atomic<bool> programsEnded{false};
  uint64_t liveProgramInstances = 0;
  bool programTrackingSeen = false;
  bool programTrackingSealed = false;
  // All programs have ended; the $finish waits for the end of the time slot.
  bool programFinishPending = false;
  // Mirrored as a full word for generated code, which keeps its address for
  // the context's lifetime: the periodic loop's control block and the eval
  // coordinator (talos_rt_v1_scheduler_termination_word) read it. Set by
  // every termination request and only re-derived, never cleared, while one
  // is pending.
  uint32_t nativePeriodicTerminationRequested = 0;
  uint32_t schedulerFinishVerbosity = 0;
  talos_rt_status schedulerFinishStatus = TALOS_RT_OK;
  talos_rt_status schedulerStatus = TALOS_RT_OK;
  uint32_t observerDepth = 0;
  // The control-stack size of the waiter whose observer runs at depth
  // observerControlBaseDepth: the controls above it are those the observer's
  // subroutines entered.
  size_t observerControlBase = 0;
  uint32_t observerControlBaseDepth = 0;
  // The computed-wait clauses being evaluated, innermost last, and the number
  // of stale marks their writes ever made (ComputedWaits.h).
  std::vector<EvaluatingComputedWait> evaluatingComputedWaits;
  uint64_t computedStaleMarks = 0;
  // An observer runs, and the changes it made so far, which reach the other
  // computed waiters after it (ObserverPublications).
  bool observerRunning = false;
  std::vector<ObserverPublication> observerPublications;
  bool observerForcesCanonicalPlane = false;
  // The execution has an observer that may control a process
  // (TALOS_RT_OBSERVER_CONTROLS_PROCESSES), or a process waited in a wait
  // statement for a computed condition: the waiters evaluate it when they run
  // (ComputedWaits.h).
  bool waitersEvaluateObservers = false;
  const talos_rt_execution_descriptor_v1 *execution = nullptr;
  // Live simulation state is owned by the context.  The planes use the same
  // little-endian limb representation as bytecode values and are never stored
  // in the immutable reflection image.
  CanonicalPlane stateValue;
  CanonicalPlane stateUnknown;
  bool twoState() const {
    return execution && (execution->flags & TALOS_RT_EXECUTION_TWO_STATE);
  }
  // Canonical state captured once at entry to each time slot, before any
  // Active-region work. Sampled-value reads never consult the live planes.
  struct SampledByteCopy {
    uint64_t source, destination;
    uint8_t shift, mask;
  };
  struct SampledManagedRoot {
    uint64_t snapshotBitOffset = 0;
    uint32_t kindMask = 0;
  };
  struct SampledContainerSlot {
    uint64_t snapshotBitOffset = 0;
    uint64_t liveIdentity = 0;
    uint64_t liveEpoch = 0;
    talos_rt_object_v1 *snapshotObject = nullptr;
  };
  struct SampledCapturePlan {
    std::vector<SampledByteCopy> bytes;
    std::vector<talos_rt_sampled_range_v1> ranges;
    // Resolved snapshot offsets of managed handles in this snapshot.
    // Capture, registration and tracing use the scheduler context mutex.
    std::vector<SampledManagedRoot> managedRoots;
    // Value-semantics container slots snapshotted on change at Preponed.
    std::vector<SampledContainerSlot> containerSlots;
  };
  std::unique_ptr<SampledCapturePlan> sampledCapturePlan;
  // Snapshot-bit fills applied only when capturing the time-0 Preponed image
  // so sampled nets observe their Table 6-7 default value (1800-2023 16.5.1).
  std::vector<talos_rt_native_state_fill_v1> sampledTime0Defaults;
  // The context mutex protects Preponed plane resizing, capture and tracing.
  std::vector<uint64_t> preponedValue;
  std::vector<uint64_t> preponedUnknown;
  struct {
    const uint64_t *value = nullptr;
    const uint64_t *unknown = nullptr;
  } preponedPlanes;
  std::unordered_map<uint64_t,
                     std::unordered_map<uint64_t, SampledHistoryState>>
      sampledHistories;
  std::unordered_map<uint64_t, SampledHistoryState> clockedSampleHistories;
  // Language and VPI force state is allocated on first use. A set bit masks
  // every ordinary publication to the corresponding canonical design bit.
  std::vector<uint64_t> forceMask;
  std::vector<uint64_t> assignMask;
  CanonicalPlane assignValue;
  CanonicalPlane assignUnknown;
  // A nonzero entry identifies the detached evaluator that owns a dynamic
  // force/procedural-assign bit. Sparse ownership keeps ordinary designs free
  // of per-bit allocation and lets partially overlapping overrides retire an
  // evaluator exactly when its final bit is superseded or released.
  /// Disjoint half-open bit intervals `[begin, end)` with a nonzero owner id,
  /// sorted by `begin`. Adjacent intervals with the same owner are coalesced.
  class OverrideOwnerMap {
  public:
    struct Range {
      uint64_t begin;
      uint64_t end;
      uint64_t owner;
    };

    bool empty() const { return ranges.empty(); }
    size_t size() const { return ranges.size(); }

    uint64_t ownerAt(uint64_t bit) const {
      if (ranges.empty())
        return 0;
      if (ranges.size() == 1) {
        const Range &r = ranges[0];
        return (bit >= r.begin && bit < r.end) ? r.owner : 0;
      }
      auto it = std::upper_bound(
          ranges.begin(), ranges.end(), bit,
          [](uint64_t value, const Range &r) { return value < r.begin; });
      if (it == ranges.begin())
        return 0;
      --it;
      return bit < it->end ? it->owner : 0;
    }

    size_t count(uint64_t bit) const { return ownerAt(bit) != 0 ? 1 : 0; }

    /// True iff every bit in `[begin, begin + width)` is owned by `owner`.
    bool ownsRange(uint64_t begin, uint64_t width, uint64_t owner) const {
      if (width == 0 || owner == 0 || ranges.empty())
        return false;
      uint64_t end = begin + width;
      if (ranges.size() == 1) {
        const Range &r = ranges[0];
        return r.owner == owner && r.begin <= begin && end <= r.end;
      }
      auto it = std::upper_bound(
          ranges.begin(), ranges.end(), begin,
          [](uint64_t value, const Range &r) { return value < r.begin; });
      if (it == ranges.begin())
        return false;
      --it;
      return it->owner == owner && it->begin <= begin && end <= it->end;
    }

    bool hasOwner(uint64_t owner) const {
      for (const Range &r : ranges)
        if (r.owner == owner)
          return true;
      return false;
    }

    void claim(uint64_t begin, uint64_t width, uint64_t owner,
               std::vector<uint64_t> &retiredOwners) {
      if (width == 0)
        return;
      uint64_t end = begin + width;
      auto first = std::lower_bound(
          ranges.begin(), ranges.end(), begin,
          [](const Range &r, uint64_t value) { return r.end <= value; });
      auto last = first;
      while (last != ranges.end() && last->begin < end)
        ++last;
      Range pieces[3];
      size_t pieceCount = 0;
      for (auto it = first; it != last; ++it)
        if (it->owner != owner)
          retiredOwners.push_back(it->owner);
      if (first != last && first->begin < begin)
        pieces[pieceCount++] = {first->begin, begin, first->owner};
      if (owner != 0)
        pieces[pieceCount++] = {begin, end, owner};
      if (first != last) {
        const Range &tail = *(last - 1);
        if (tail.end > end)
          pieces[pieceCount++] = {end, tail.end, tail.owner};
      }
      if (first != ranges.begin() && pieceCount != 0 &&
          (first - 1)->end == pieces[0].begin &&
          (first - 1)->owner == pieces[0].owner) {
        pieces[0].begin = (first - 1)->begin;
        --first;
      }
      if (last != ranges.end() && pieceCount != 0 &&
          pieces[pieceCount - 1].end == last->begin &&
          pieces[pieceCount - 1].owner == last->owner) {
        pieces[pieceCount - 1].end = last->end;
        ++last;
      }
      size_t compacted = 0;
      for (size_t i = 0; i != pieceCount; ++i) {
        if (compacted != 0 && pieces[compacted - 1].end == pieces[i].begin &&
            pieces[compacted - 1].owner == pieces[i].owner)
          pieces[compacted - 1].end = pieces[i].end;
        else
          pieces[compacted++] = pieces[i];
      }
      size_t oldCount = static_cast<size_t>(last - first);
      if (compacted == oldCount) {
        for (size_t i = 0; i != compacted; ++i)
          *(first + i) = pieces[i];
      } else if (compacted < oldCount) {
        for (size_t i = 0; i != compacted; ++i)
          *(first + i) = pieces[i];
        ranges.erase(first + compacted, last);
      } else {
        size_t index = static_cast<size_t>(first - ranges.begin());
        ranges.insert(first, compacted - oldCount, Range{0, 0, 0});
        for (size_t i = 0; i != compacted; ++i)
          ranges[index + i] = pieces[i];
      }
    }

  private:
    std::vector<Range> ranges;
  };
  OverrideOwnerMap dynamicForceOwners;
  OverrideOwnerMap dynamicAssignOwners;
  struct ManagedOverrideState {
    uint64_t planeSize = 0;
    bool fourState = false;
    bool forceActive = false;
    bool assignActive = false;
    uint64_t forceOwner = 0;
    uint64_t assignOwner = 0;
    std::vector<uint8_t> forceValue;
    std::vector<uint8_t> forceUnknown;
    std::vector<uint8_t> assignValue;
    std::vector<uint8_t> assignUnknown;
    // Shadow storage is outside the managed heap. Keep every validated
    // referent precise and live while its layer remains active, including a
    // lower-priority procedural assign hidden beneath force.
    std::vector<talos_rt_object_v1 *> forceRoots;
    std::vector<talos_rt_object_v1 *> assignRoots;
  };
  // Class-property overrides are keyed by monotonic object identity and byte
  // offset. Variable selects are not legal force targets, so one exact field
  // slot is sufficient and avoids per-bit maps on the managed heap hot path.
  std::unordered_map<uint64_t,
                     std::unordered_map<uint64_t, ManagedOverrideState>>
      managedOverrides;
  // Keeps ordinary managed-container mutation to one relaxed load until a
  // design actually executes force or procedural assign. This is sticky:
  // those statements are rare, and clearing it is not needed for correctness.
  std::atomic<bool> managedValueOverridePossible{false};
  // Latest values published by continuous assignments to variable storage.
  // Unlike procedural writes, these remain active beneath force / assign and
  // are republished as soon as the higher-priority override is released.
  CanonicalPlane continuousMask;
  CanonicalPlane continuousValue;
  CanonicalPlane continuousUnknown;
  void ensureContinuousHistory() {
    if (!continuousMask.empty())
      return;
    size_t limbs = stateValue.size();
    continuousValue.assign(limbs, 0);
    if (twoState())
      continuousUnknown.assignZero(limbs);
    else
      continuousUnknown.assign(limbs, 0);
    continuousMask.assign(limbs, 0);
  }
  // Built once from the immutable execution image and shared by net
  // resolution, force/release, deposits, and reflection connectivity checks.
  NetAliasCache netAliases;
  // Tracks the immediately preceding deferred low-bank driver store so a
  // matching unchanged high-bank store can skip redundant net resolution.
  uint64_t lastDeferredDriverBegin = UINT64_MAX;
  uint64_t lastDeferredDriverEnd = 0;
  uint64_t lastDeferredDriverEpoch = 0;
  bool lastDeferredDriverChanged = false;
  // IEEE 1800-2023 D.7: the log file that copies standard output, when one is
  // open, and whether $nolog has paused it.
  std::FILE *logFile = nullptr;
  bool logPaused = false;
  // IEEE 1800-2023 D.11: the interactive scope $scope selected. Empty means the
  // initial setting, the first top-level module.
  std::string interactiveScope;
  DesignDatabaseCache designDatabase;
  bool designDatabaseRegistered = false;
  talos::designbytecode::Image designBytecodeImage;
  bool designBytecodeImageValidated = false;
  // Instruction validation state of designBytecodeImage's functions, indexed
  // by function and checked on first execution: 0 not checked, 1 valid,
  // 2 invalid. Context creation validates only tables, metadata, layouts and
  // continuations, so unused bodies cost no instruction validation at
  // startup.
  std::vector<uint8_t> designBytecodeFunctionState;
  // Fast-path plans of designBytecodeImage's functions, indexed by function
  // and decoded on first execution (empty: not decoded yet).
  std::vector<talos::designbytecode::FastPlan> designBytecodePlans;
  // Whether a frame of each of designBytecodeImage's functions can hold
  // managed values (0 not computed, 1 no, 2 yes): activations push frame
  // roots only then, without rescanning the register layouts each time.
  std::vector<uint8_t> designBytecodeManagedFrames;
  // Decoded register layouts of designBytecodeImage's functions for the
  // interpreter's general path (a layout record is a shape index and an
  // offset), decoded with the function's fast plan.
  std::vector<std::vector<talos::designbytecode::Layout>> designBytecodeLayouts;
  // Decoded instructions of the same functions (compact code is varint
  // encoded), for the general path and the frame-root scan.
  std::vector<std::vector<talos::designbytecode::Instruction>>
      designBytecodeInstructions;
  // Block-argument copy runs of the same functions' fast jumps and branches:
  // {destination offset, source offset, size} per copy, built with the plan.
  std::vector<std::vector<uint32_t>> designBytecodeCopyRuns;
  void *vpiState = nullptr;
  // The generated --vpi=full delay-cell table
  // (talos_rt_v1_vpi_bind_delay_cells), owned by the generated module: the
  // state bit offset of each cell, and the sorted owner records through which
  // vpi_put_delays finds a writable object's cells.
  const uint64_t *vpiDelayCellBits = nullptr;
  uint64_t vpiDelayCellCount = 0;
  const uint64_t *vpiDelayCellOwners = nullptr;
  uint64_t vpiDelayCellOwnerCount = 0;
  // Waveform dump plan, shadow planes, and output buffer. Allocated on the
  // first $dumpfile/$dumpvars and owned by the context.
  VCDTraceState *vcdState = nullptr;
  EVCDTraceState *evcdState = nullptr;
  std::unordered_map<uint64_t, const talos_rt_class_descriptor_v1 *>
      managedClasses;
  std::shared_ptr<ManagedClassValidationCache> managedClassValidation;
  std::unordered_map<uint64_t, const talos_rt_element_type_v1 *>
      managedElementTypes;
  std::unordered_map<uint64_t, std::unique_ptr<OwnedElementTypeDescriptor>>
      managedOwnedElementTypes;
  // Declared element defaults by stable element type ID.
  std::unordered_map<uint64_t, std::shared_ptr<const ElementDefault>>
      elementDefaults;
  // Associative-array element-key equality plans by stable key type ID.
  std::unordered_map<uint64_t, std::unique_ptr<const std::vector<uint64_t>>>
      assocKeyPlans;
  // Object identities are monotonic for the lifetime of a managed heap.
  // Each observed field/size selector therefore receives one stable scheduler
  // token without retaining the object itself.
  std::unordered_map<uint64_t, talos::runtime::FlatU64Map<uint64_t>>
      managedWatchTokens;
  uint64_t lastManagedWatchIdentity = 0;
  uint64_t lastManagedWatchKey = 0;
  uint64_t lastManagedWatchToken = 0;
  // Physical byte ranges, including unknown planes, selected by the design
  // for each concrete class (16.5.1). No instance list is needed.
  struct SampledClass {
    std::vector<talos_rt_byte_range_v1> fields;
    std::vector<uint64_t> containers;
    // One bit per byte, indexed by object offset. A single contiguous
    // range needs only its bounds.
    std::vector<uint64_t> bytes;
    // Zero when the trace layout needs the original offsets.
    uint64_t packedSize = 0;
  };
  std::unordered_map<const talos_rt_class_descriptor_v1 *, SampledClass>
      sampledClasses;
  struct SampledPropertySlot : SampledContainerSlot {
    // Weak. Check liveIdentity before removing a watch at this address.
    talos_rt_object_v1 *watched = nullptr;
    bool nested = false;
    std::atomic<bool> dirty{false};
  };
  struct SampledObject {
    talos_rt_object_v1 *owner = nullptr;
    talos_rt_object_v1 *before = nullptr;
    // A write need not have a GC lane. Hold the first saved image here
    // until a read materializes the managed object. An untraced image
    // holds just the concatenated byte ranges.
    std::vector<uint8_t> saved;
    std::vector<SampledPropertySlot> containerSlots;

    void initializeSlots(const std::vector<uint64_t> &offsets) {
      containerSlots = std::vector<SampledPropertySlot>(offsets.size());
      for (size_t i = 0; i < offsets.size(); ++i)
        containerSlots[i].snapshotBitOffset = offsets[i] * 8;
    }
  };
  std::unordered_map<uint64_t, SampledObject> sampledObjects;
  // Weak associations, by non-reused identity. The second component is
  // the index in the owner's containerSlots.
  using SampledSlotKey = std::pair<uint64_t, size_t>;
  std::unordered_multimap<uint64_t, SampledSlotKey> sampledContainerOwners;
  std::vector<SampledSlotKey> dirtySampledContainers;
  // Direct change waits index managed-watch tokens separately from packed
  // signal ranges. This keeps mutation wakeup O(number of interested waiters)
  // without inventing a colliding stable-signal handle namespace.
  std::unordered_map<uint64_t, std::unordered_set<SignalSubscription *>>
      managedWatchWaiters;
  // The managed-watch token of each named event a computed wait or continuous
  // assignment has read (talos_rt_v1_event_watch), which each trigger of the
  // event publishes, and its reverse map for direct managed subscriptions.
  std::unordered_map<uint64_t, uint64_t> eventWatchTokens;
  std::unordered_map<uint64_t, uint64_t> eventWatchTokenEvents;
  // Watched named events triggered in the current time slot whose direct
  // continuous/port waiters must reevaluate to 0 when simulation time advances
  // (IEEE 1800-2023 10.3, 15.5.3).
  std::vector<uint64_t> activeTriggeredEvents;
  // The managed-watch token of each process whose status() a computed wait
  // has read (talos_rt_v1_process_watch), with the status last published.
  // The scheduler publishes each change between two process steps.
  struct ProcessStateWatch {
    uint64_t token = 0;
    // UINT32_MAX until the process has a status.
    talos_rt_process_state state = UINT32_MAX;
  };
  std::unordered_map<uint64_t, ProcessStateWatch> processStateWatches;
  // The managed-watch token of the functional coverage of the design, or zero
  // before a computed wait reads it (talos_rt_v1_coverage_watch).
  uint64_t coverageWatchToken = 0;
  uint64_t nextManagedWatchToken = 1;
  // Number of live container-size watch tokens registered on this context.
  // Zero lets nested container writes skip parent-watch propagation.
  std::atomic<uint64_t> containerWatchCount{0};
  // The container elements that processes wait for (ElementWatches.cpp).
  std::unique_ptr<ElementWatches, ElementWatchesDeleter> elementWatches;
  std::unique_ptr<CoverageState> coverage;
  std::shared_ptr<SAIFState> saif;
  // A separate canonical interpreter context used only for SAIF's settled,
  // zero-delay functional reference. It never runs initial or sequential code.
  bool saifReferenceModel = false;
  uint64_t saifReferenceBudget = 0;
  std::vector<talos_rt_process_instance_v1 *> managedRootProcesses;
  ManagedHeap *managedHeap = nullptr;
  RandomStream random{};
  uint64_t configuredSeed = 1;
  // IEEE 1800 Annex N state for the no-argument `$random` form. Keep this
  // independent of hierarchical `$urandom` streams and initialize it to the
  // standardized algorithm's zero-seed entry point.
  int32_t legacyRandomSeed = 0;
  // Cold feature-local tail: bounded parsed plans for dynamic
  // $sscanf/$fscanf format strings. Keeping this after all preexisting fields
  // preserves their offsets; null is the complete no-feature state.
  DynamicScanState *dynamicScanState = nullptr;

  // Cold, pay-for-play exact multi-clock assertion state. Keep this pointer at
  // the tail so every preexisting context field retains its offset, and leave
  // it null for designs that never execute a clock-cohort wait.
  std::unique_ptr<ClockOccurrenceFeatureState> clockOccurrences;
  std::unique_ptr<ExactEventFeatureState> exactEvents;
  // Compiler-generated primary and iff observers are read-only. This guard
  // rejects malformed descriptors that publish while event-instant history is
  // being committed; it is cleared before user sample evaluators run.
  uint32_t exactEventEvaluationDepth = 0;
  // Scoped to synchronous computed-condition and covergroup sampler
  // evaluation. Keeping the publication view on the context allows the two
  // independent lazy features to share exact post-transition loads.
  const ClockConditionPublicationView *conditionPublication = nullptr;
  // IEEE 1800-2017 31.4.6 alone needs retroactive/deferred occurrence
  // storage. Keep the entire map pointer-lazy and outside the ordinary clock
  // feature so every other assertion/timing wait retains its exact layout.
  std::unique_ptr<NoChangeFeatureState> noChangeChecks;

  // Cold, pay-for-play acceleration for a large bytecode direct-signal ready
  // cohort. Null preserves ordinary native/generic/AOT allocation behavior;
  // tail placement preserves every preexisting context field offset.
  std::unique_ptr<DesignReadyCohortState> designReadyCohort;

  RecursiveWatchGroupState *recursiveWatchGroups = nullptr;
  ClassBitstreamState *classBitstreamState = nullptr;

  // A cached boundary deadline costs the same test with VPI off or dormant.
  // The ordered callback records remain in the lazily allocated VPI state.
  std::optional<uint64_t> nextVPITimeCallback;
  bool vpiTimeCallbackActive = false;

  // Earliest due time of a VPI synchronization callback; its region decides
  // where in that time slot it runs.
  std::optional<uint64_t> nextVPISyncCallback;

  // Allocated only for write-capable eval plans with complete source roots.
  // Tail placement retains all existing context offsets for off/read models.
  std::unique_ptr<NativeScopedWriteState> nativeScopedWrite;
  std::unique_ptr<InitializationRandomScopes> initializationRandomScopes;

  // IEEE 1801-2018 9.7.3 commit guards are opt-in. Preserve every ordinary
  // context field offset and allocate the condition map only on first use.
  std::unique_ptr<PowerNBAFeatureState> powerNBAs;

  // IEEE 1801-2018 6.50/9.7: an ordered evaluation cohort is finer than a
  // timestamp but broader than a publication or one actor invocation. Designs
  // that query cohorts enable tracking before their first activation.
  uint64_t schedulerCohort = 1;
  uint32_t schedulerCohortRegion = TALOS_RT_REGION_ACTIVE;
  bool schedulerCohortEnabled = false;

  struct NativeFanoutWindow {
    uint64_t firstBucket = 0;
    unsigned shift = 0;
    std::vector<std::pair<uint64_t, uint64_t>> bounds;
    // Only where a row spans many buckets, and so holds back the first row of
    // each: the highest end of every block of kFanoutBlock rows, then of every
    // block of these, and so on. The walk skips a block that ends below the
    // change.
    std::vector<std::vector<uint64_t>> blockEnds;
  };
  std::vector<NativeFanoutWindow> nativeFanoutWindows;
  // Full-root change waits sharing one kernel ingress word in a generic NBA
  // plan. Only the destinations are static. Their arming is checked at commit.
  std::vector<uint64_t> scalarNBAFanoutMasks;
  uint64_t scalarNBAWordPublications = 0;
  uint64_t packedFIFOReplays = 0;
  std::unique_ptr<PackedNBAChangeMap> packedNBAChanges;
  uint64_t orderedSharedPackets = 0;
  uint64_t wholeChangeBankCommits = 0, wholeChangeBankRewrites = 0;
  std::unique_ptr<NativeObservedWriters> observedWriters;
  // Immutable compiler-owned triples (destination bit, source bit, width).
  const uint64_t *vcdAliasRows = nullptr;
  uint64_t vcdAliasCount = 0;
  CanonicalPlane staticNBAStorage;
  // IEEE 1800-2023 38.34: a value put on a net with drivers or port aliases
  // holds until a driver of a written bit changes value; then all written bits
  // are resolved again. On a net with module paths each bit is a group.
  struct NetDepositGroup {
    std::vector<uint64_t> heldRoots;
    std::vector<std::pair<uint64_t, std::vector<uint8_t>>> contributions;
  };
  std::unordered_map<uint64_t, uint64_t> netDepositHolds;
  std::unordered_map<uint64_t, NetDepositGroup> netDepositGroups;
  uint64_t nextNetDepositGroup = 0;
  std::vector<uint64_t> netDepositMask;
  // How many bits of forceMask / assignMask are set. A release leaves the
  // mask allocated, so whether any override remains is read from these
  // counts, never by scanning the masks. Change the masks' bits only through
  // the methods below. Kept last so that adding them moved no hot field.
  uint64_t forceBitCount = 0;
  uint64_t assignBitCount = 0;
  void setForceBits(size_t limb, uint64_t bits) {
    forceBitCount += __builtin_popcountll(bits & ~forceMask[limb]);
    forceMask[limb] |= bits;
  }
  void clearForceBits(size_t limb, uint64_t bits) {
    forceBitCount -= __builtin_popcountll(bits & forceMask[limb]);
    forceMask[limb] &= ~bits;
  }
  // A force and the end of a net delay can change the strength of a net that a
  // monitor shows, and not its value (IEEE 1800-2023 21.2.1.4).
  void noteStrengthChange() {
    if (!monitorWaiters.empty())
      slotWatches.pending |= kMonitorPendingDue;
  }
  void setAssignBits(size_t limb, uint64_t bits) {
    assignBitCount += __builtin_popcountll(bits & ~assignMask[limb]);
    assignMask[limb] |= bits;
  }
  void clearAssignBits(size_t limb, uint64_t bits) {
    assignBitCount -= __builtin_popcountll(bits & assignMask[limb]);
    assignMask[limb] &= ~bits;
  }
  // Whether a procedural assign (`assign`) or a force overrides `bit`.
  bool isOverridden(bool assign, uint64_t bit) const {
    const std::vector<uint64_t> &mask = assign ? assignMask : forceMask;
    return bit / 64 < mask.size() && (mask[bit / 64] >> (bit % 64) & 1) != 0;
  }
  // Whether a force, procedural assign or held net put (whose put allocates
  // forceMask) can override any design bit: the override-aware store and
  // publication paths run only while this holds, and resume their fast
  // forms once the last override is released.
  bool overridesActive() const {
    return forceBitCount || assignBitCount || !netDepositHolds.empty();
  }
  // Recount after code that wrote the masks directly (unit tests).
  void recountOverrideBits() {
    auto count = [](const std::vector<uint64_t> &mask) {
      uint64_t total = 0;
      for (uint64_t word : mask)
        total += __builtin_popcountll(word);
      return total;
    };
    forceBitCount = count(forceMask);
    assignBitCount = count(assignMask);
  }
  std::unordered_map<uint64_t, std::vector<uint64_t>> netDepositWatchers;
  std::vector<uint64_t> netDepositWatchMask;
  // Bound by talos_rt_v1_scheduler_bind_owner_revocation for write-capable
  // eval plans only.
  std::unique_ptr<NativeOwnerRevocationState> nativeOwnerRevocation;
  // Range sync (NativeRangeSync.h). After the members the runtime's hot paths
  // address, so that they keep their offsets.
  // A split image tracks physical stores, or (for VPI) writer footprints.
  // With neither, an import copies both whole planes.
  std::unique_ptr<NativeRangeSync> nativeRangeSync;
  bool vpiApplicationsMayRun = false;
  // Set while the generated schedule runs (talos_rt_v1_scheduler_run_aot),
  // when a generated writer may be running beneath any runtime call.
  bool nativeScheduleRunActive = false;
  // An application could first run while the generated schedule ran: the
  // run's next step, where no generated writer runs, builds the range sync.
  bool nativeRangeSyncDeferred = false;
  // The application routines running, with what they cause, that generated
  // code called from an activation the runtime does not hold
  // (UnheldApplicationCall).
  uint32_t vpiUnheldCallers = 0;
  // Set while a root first watched mid-slot may still have NBA updates that
  // generated code staged before its writers began to publish, in time slot
  // vpiNBACaptureTime (VPIState::watchHandoffRoots). The coordinator's next
  // NBA cut then commits through its publishing barrier
  // (TALOS_RT_RUNTIME_WORK_PUBLISH). kVPINBACaptureFirstCut: the next cut is
  // the first cut of a call the runtime would have passed as FIRST_CUT.
  uint8_t vpiNBACapture = 0;
  // The generated commit precedes the queue of the runtime. Set while the place
  // of an update in that queue matters: a VPI client or a condition can see it
  // (nbaOrderVisibleUnlocked), or the runtime runs the rest of the time step.
  // What generated code captures then goes through the queue too
  // (orderGeneratedNBAsUnlocked).
  // The order belongs to the time step nbaOrderTime (dropPastNBAOrderUnlocked),
  // or to the rest of the simulation if the plan was given up for good.
  bool generatedNBAsOrdered = false;
  // The queue has had the order of all assignments since the last call of
  // clearOrderedNBAsUnlocked, the order is visible, or the wake-up check has
  // noted an update without the order. While it is clear, so are
  // generatedNBAsOrdered and nba_queued_roots.
  bool nbaOrderUsed = false;
  // takeOverGeneratedNBAsUnlocked is running.
  bool takingOverGeneratedNBAs = false;
  uint64_t nbaOrderTime = 0;
  uint64_t vpiNBACaptureTime = 0;
  // Whether a static root belongs to a root of that capture. Set by VPI when
  // it arms one, so the scheduler links no VPI code for it.
  bool (*vpiNBAHandoffRoot)(const talos_rt_context *, uint32_t) = nullptr;
  // The bits [low, high) of NBA roots for which a wait of the runtime began in
  // time slot nbaWaitTime while generated code could hold staged updates of
  // them. The commit in generated code wakes only generated readers, so that
  // these updates also select the publishing barrier: it compares the bits with
  // `before`, their value and unknown words at the NBA cut, and publishes the
  // difference (talos_rt_v1_scheduler_publish_nba_commit).
  // Merged updates of a root keep in `flipped` the bits that changed and
  // changed back. From the cut on, `low` is a multiple of 64 and the ranges are
  // sorted and disjoint.
  struct NBAWaitRange {
    uint32_t root = 0;
    uint64_t low = 0, high = 0;
    std::vector<uint64_t> before;
    std::vector<uint64_t> flipped;
  };
  std::vector<NBAWaitRange> nbaWaitRoots;
  // The first record of the generated queue not published yet.
  uint32_t nbaWaitRecord = 0;
  uint64_t nbaWaitTime = 0;
  // The generated --vpi=full gate site, function and exposure tables
  // (talos_rt_v1_vpi_bind_gate_sites), owned by the generated module, and
  // the delays VPI gave those gates and the code moved to bytecode (null
  // until the first such put or exposed watch).
  const uint64_t *vpiGateSites = nullptr;
  uint64_t vpiGateSiteCount = 0;
  const uint64_t *vpiGateFunctions = nullptr;
  uint64_t vpiGateFunctionCount = 0;
  const uint64_t *vpiGateExposures = nullptr;
  uint64_t vpiGateExposureCount = 0;
  std::unique_ptr<VPIGateDelayState> vpiGateDelays;
  // A native plan that cannot run one actor on bytecode by itself leaves for
  // the runtime scheduler at its next boundary (talos_rt_v1_scheduler_run_aot,
  // which reads it without the lock it is stored under).
  std::atomic<bool> nativeScheduleDeoptRequested{false};
  // Ids of the automatic states each native process owns, as
  // designTaskAutomaticStates does for design tasks, so releasing a process
  // visits only its own states. Entries may be stale in the same ways; release
  // skips states no longer owned by the process. Last, so adding it shifts no
  // field the scheduler reads.
  struct NativeProcessAutomaticStates {
    std::vector<uint32_t> ids;
    // Publication drops stale ids once the list reaches this size.
    size_t compactAt = 64;
  };
  std::unordered_map<talos_rt_process_instance_v1 *,
                     NativeProcessAutomaticStates>
      nativeProcessAutomaticStates;
  // Native processes parked at an await or join wait, by each logical process
  // they wait on that was still running when they parked: the native token
  // and park serial of each. An entry is stale once its waiter adopts another
  // wait or is gone.
  struct TerminationWaiters {
    std::vector<std::pair<uint64_t, uint64_t>> waiters;
    // Parking drops stale entries once the list reaches this size.
    size_t compactAt = 8;
  };
  std::unordered_map<uint64_t, TerminationWaiters> terminationWaiters;
  uint64_t nextTerminationParkSerial = 1;
  // Native observer waiters by each event and managed watch their wait depends
  // on, so a notification evaluates only those waiters.
  // An entry {token, serial} is stale once the process registers another
  // observer wait or is gone; sweeps keep the entries within twice the live
  // ones. A process that waits on something else keeps its entries, which the
  // notification skips as the scan of every process did.
  struct NativeObserverWaiters {
    using List = std::vector<std::pair<uint64_t, uint64_t>>;
    std::unordered_map<uint64_t, List> events;
    std::unordered_map<uint64_t, List> managed;
    size_t entries = 0;
    size_t sweepAt = 1024;
    uint64_t nextSerial = 1;
  };
  NativeObserverWaiters nativeObserverWaiters;
  // Keep the offsets of the scheduler's hot fields unchanged.
  std::unordered_map<InertialDriverSite, ContinuousAssignmentState,
                     InertialDriverSiteHash>
      continuousAssignments;
  // Borrowed for the duration of a process activation or observer call.
  struct PendingManagedReadCollection {
    size_t controlDepth;
    size_t tokenBegin;
  };
  struct ManagedReadFrame *readFrame = nullptr;
  std::vector<PendingManagedReadCollection> pendingReadCollections;
  std::vector<uint64_t> pendingReadTokens;

  // IEEE 1800-2023 21.3.2: the active $fmonitor processes, by logical
  // process. Each reports on its own to the channels its descriptor named at
  // the call (`epoch`); closing the last of them cancels it (21.3.1).
  struct FileMonitor {
    uint32_t descriptor = 0;
    uint64_t epoch = 0;
  };
  std::unordered_map<uint64_t, FileMonitor> fileMonitors;
  // The number of files opened and closed so far.
  uint64_t fileEpoch = 0;
  // The design tasks running now, innermost first: one runs inside another
  // that starts a fork child (talos_rt_prime_design_task) or calls an import
  // whose exported task runs the scheduler (IEEE 1800-2023 35.5.1.5). They are
  // not among scheduledDesignTasks meanwhile.
  struct RunningDesignTask {
    const ScheduledDesignTask &task;
    const RunningDesignTask *outer;
  };
  const RunningDesignTask *runningDesignTasks = nullptr;
  // The live design tasks with ScheduledDesignTask::unprovenWait.
  uint64_t unprovenDesignTasks = 0;
  // Release wakes the original evaluator. Keep an identical pending drive's
  // deadline, but allow an otherwise unchanged dormant RHS to propagate.
  void invalidateContinuousSample(InertialDriverSite site) {
    auto found = continuousAssignments.find(site);
    if (found != continuousAssignments.end() && !found->second.event)
      found->second.sample.clear();
  }
  void cancelProceduralTarget(uint64_t start, uint64_t width,
                              std::optional<uint64_t> after = std::nullopt);
  void cancelContinuousTarget(uint64_t start, uint64_t width,
                              std::optional<uint64_t> after);
  talos_rt_context();
  ~talos_rt_context();
  // The error of the latest $fopen if it failed. No descriptor names that
  // operation, so $ferror reports it for the 0 that $fopen returned.
  int openError = 0;
  // What each ready bit of the installed plan stands for, by bit. Collected at
  // the first question.
  std::vector<ReadyBit> readyBits;
  // The time step whose rest the runtime runs without the coordinator
  // (endReadyBitsUnlocked).
  uint64_t runtimeStepTime = UINT64_MAX;
  // Each armed subscription counts once, irrespective of its page count
  // or tier. A delay parks the old event control (IEEE 1800-2023 9.4.1-2).
  uint64_t liveSignalSubscriptions = 0;
  uint64_t periodicQuietEdges = 0;
  uint64_t quietReadActors = 0;
  // Refusals in a row, and the edges before the next question
  // (talos_rt_v1_periodic_quiet).
  uint32_t quietRefusals = 0;
  uint32_t quietEdgesToSkip = 0;
  bool checkQuietEdges = false;
  // Reads of different arrays can reach the same site concurrently (7.8.6).
  // Publish pages on demand and keep them until the simulation ends.
  struct AssocReadPage {
    static constexpr uint32_t size = 4096;
    uint32_t index;
    std::array<std::atomic<uint64_t>, size / 64> words{};
    AssocReadPage *next;
  };
  std::atomic<AssocReadPage *> warnedAssocReads{nullptr};
  // Cold, pay-for-play state for procedural specify paths (IEEE 1800-2023
  // 30.4.3, 30.5.3). Null whenever a design has no procedural specify paths.
  std::unique_ptr<ProceduralSpecifyPathState> proceduralSpecifyPaths;
  // Owned by the active Postponed ManagedReadFrames as LIFO slices so ordinary
  // evaluations incur no heap allocation or destruction (IEEE 1800-2023
  // 4.4.2.9).
  std::vector<uint64_t> postponedHeapObjects;
  std::vector<uint64_t> postponedCovergroups;
};

/// While it lives, random numbers come from the generator of the active
/// process. The expression that a process waits for is part of that process,
/// also when the change of another process, or its activation, has it evaluated
/// (IEEE 1800-2023 18.14.1, 18.14.2).
class ActiveProcessRandomScope {
public:
  explicit ActiveProcessRandomScope(talos_rt_context *context)
      : context(context), random(std::exchange(context->activeRandom, nullptr)),
        actorSlot(std::exchange(context->activeRandomActorSlot, UINT32_MAX)) {}
  ~ActiveProcessRandomScope() {
    context->activeRandom = random;
    context->activeRandomActorSlot = actorSlot;
  }
  ActiveProcessRandomScope(const ActiveProcessRandomScope &) = delete;
  ActiveProcessRandomScope &
  operator=(const ActiveProcessRandomScope &) = delete;

private:
  talos_rt_context *context;
  RandomStream *random;
  uint32_t actorSlot;
};

// A process collects reads only while it evaluates an expression (4.9.2,
// 9.4.2). Returning from the activation drops every unfinished collection,
// including on kill, disable, $finish or a failed read. An observer invoked
// during evaluation has its own frame, even when it runs for the same process.
// Frames share context-owned stacks sliced by [baseCollection, ...) so normal
// activations incur no heap allocation or destruction.
struct ManagedReadFrame {
  using Reads = std::vector<uint64_t>;

  // A view of one popped collection's tokens. Callers must not push nested
  // frames or new collections while iterating it.
  class TakenReads {
  public:
    TakenReads() = default;
    TakenReads(talos_rt_context *context, ManagedReadFrame *ownerFrame,
               ManagedReadFrame *syncBase, size_t collectionIndex,
               size_t tokenBegin, size_t tokenEnd)
        : context(context), ownerFrame(ownerFrame), syncBase(syncBase),
          collectionIndex(collectionIndex), tokenBegin(tokenBegin),
          tokenEnd(tokenEnd) {}
    TakenReads(const TakenReads &) = delete;
    TakenReads &operator=(const TakenReads &) = delete;
    TakenReads(TakenReads &&other) noexcept
        : context(std::exchange(other.context, nullptr)),
          ownerFrame(other.ownerFrame), syncBase(other.syncBase),
          collectionIndex(other.collectionIndex), tokenBegin(other.tokenBegin),
          tokenEnd(other.tokenEnd) {}
    TakenReads &operator=(TakenReads &&) = delete;
    ~TakenReads() { finish(); }

    const uint64_t *begin() const {
      return tokenEnd > tokenBegin
                 ? context->pendingReadTokens.data() + tokenBegin
                 : nullptr;
    }
    const uint64_t *end() const {
      return tokenEnd > tokenBegin
                 ? context->pendingReadTokens.data() + tokenEnd
                 : nullptr;
    }
    bool empty() const { return tokenBegin == tokenEnd; }
    size_t size() const { return tokenEnd - tokenBegin; }

  private:
    void finish() {
      if (!context)
        return;
      context->pendingReadCollections.resize(collectionIndex);
      context->pendingReadTokens.resize(tokenBegin);
      --ownerFrame->depth;
      if (syncBase) {
        syncBase->baseCollection = collectionIndex;
        syncBase->baseToken = tokenBegin;
      }
      context = nullptr;
    }

    talos_rt_context *context = nullptr;
    ManagedReadFrame *ownerFrame = nullptr;
    ManagedReadFrame *syncBase = nullptr;
    size_t collectionIndex = 0;
    size_t tokenBegin = 0;
    size_t tokenEnd = 0;
  };

  // The frame also delimits one Postponed evaluation (4.4.2.9). An
  // event-triggered or block-event sample has its own frame even when it runs
  // in the same time slot, while a procedural sample() call shares its
  // caller's frame (19.8). Covergroup handles and heap identities have
  // separate number spaces. Small counts share context-owned stacks; larger
  // frames spill to hash sets.
  static constexpr size_t kPostponedInlineLimit = 32;
  struct PostponedOverflow {
    std::unordered_set<uint64_t> heap, groups;
  };
  void notePostponedHeap(uint64_t id) {
    if (!hasPostponed)
      initPostponed();
    if (postponedOverflow) [[unlikely]] {
      postponedOverflow->heap.insert(id);
      return;
    }
    auto &heap = context->postponedHeapObjects;
    if (heap.size() - basePostponedHeap < kPostponedInlineLimit) [[likely]] {
      heap.push_back(id);
      return;
    }
    spillPostponed();
    postponedOverflow->heap.insert(id);
  }
  bool hasPostponedHeap(uint64_t id) const noexcept {
    if (!hasPostponed || !id)
      return false;
    if (postponedOverflow) [[unlikely]]
      return postponedOverflow->heap.count(id) != 0;
    const auto &heap = context->postponedHeapObjects;
    const uint64_t *begin = heap.data() + basePostponedHeap;
    for (const uint64_t *cursor = heap.data() + heap.size(); cursor != begin;)
      if (*--cursor == id)
        return true;
    return false;
  }
  void notePostponedGroup(uint64_t handle) {
    if (!hasPostponed)
      initPostponed();
    if (postponedOverflow) [[unlikely]] {
      postponedOverflow->groups.insert(handle);
      return;
    }
    auto &groups = context->postponedCovergroups;
    if (groups.size() - basePostponedGroups < kPostponedInlineLimit)
        [[likely]] {
      groups.push_back(handle);
      return;
    }
    spillPostponed();
    postponedOverflow->groups.insert(handle);
  }
  bool hasPostponedGroup(uint64_t handle) const noexcept {
    if (!hasPostponed || !handle)
      return false;
    if (postponedOverflow) [[unlikely]]
      return postponedOverflow->groups.count(handle) != 0;
    const auto &groups = context->postponedCovergroups;
    const uint64_t *begin = groups.data() + basePostponedGroups;
    for (const uint64_t *cursor = groups.data() + groups.size();
         cursor != begin;)
      if (*--cursor == handle)
        return true;
    return false;
  }

  explicit ManagedReadFrame(talos_rt_context *context,
                            Reads *observer = nullptr, bool priming = false)
      : context(context), previous(context->readFrame), observer(observer),
        baseCollection(context->pendingReadCollections.size()),
        baseToken(context->pendingReadTokens.size()), priming(priming) {
    context->readFrame = this;
  }
  ManagedReadFrame(const ManagedReadFrame &) = delete;
  ManagedReadFrame &operator=(const ManagedReadFrame &) = delete;
  ~ManagedReadFrame() {
    if (depth != 0) [[unlikely]] {
      context->pendingReadCollections.resize(baseCollection);
      context->pendingReadTokens.resize(baseToken);
    }
    if (hasPostponed) [[unlikely]]
      releasePostponed();
    context->readFrame = previous;
  }

  bool hasPendingCollection() const { return depth != 0; }
  bool hasObserver() const { return observer != nullptr; }

  void begin() {
    context->pendingReadCollections.push_back(
        {context->activeControls.size(), context->pendingReadTokens.size()});
    ++depth;
  }

  // A disable can skip the wait and continue in this same activation.
  // A block entered inside the function leaves the caller's reads alone.
  void unwind(size_t controlDepth) {
    auto &collections = context->pendingReadCollections;
    while (depth != 0 && collections.back().controlDepth > controlDepth) {
      context->pendingReadTokens.resize(collections.back().tokenBegin);
      collections.pop_back();
      --depth;
    }
  }

  void report(uint64_t token) {
    if (depth != 0)
      context->pendingReadTokens.push_back(token);
    else if (observer)
      observer->push_back(token);
  }

  void discard() {
    if (depth == 0)
      return;
    auto &collections = context->pendingReadCollections;
    context->pendingReadTokens.resize(collections.back().tokenBegin);
    collections.pop_back();
    --depth;
  }

  TakenReads pop() { return popFrom(*this, nullptr); }

  // The first wait of an assign or force runs synchronously inside the
  // statement that evaluated its source (10.6). Only that wait can take
  // the caller's collection. Later evaluations begin in this process.
  TakenReads take() {
    if (priming && depth == 0 && previous)
      return popFrom(*previous, this);
    return pop();
  }

private:
  static TakenReads popFrom(ManagedReadFrame &owner,
                            ManagedReadFrame *syncBase) {
    if (owner.depth == 0)
      return {};
    auto &collections = owner.context->pendingReadCollections;
    size_t index = collections.size() - 1;
    size_t tokenBegin = collections[index].tokenBegin;
    size_t tokenEnd = owner.context->pendingReadTokens.size();
    return TakenReads(owner.context, &owner, syncBase, index, tokenBegin,
                      tokenEnd);
  }

  void initPostponed() noexcept {
    basePostponedHeap = context->postponedHeapObjects.size();
    basePostponedGroups = context->postponedCovergroups.size();
    postponedOverflow = nullptr;
    hasPostponed = true;
  }
  __attribute__((cold)) void spillPostponed();
  void releasePostponed() noexcept;

  talos_rt_context *context;
  ManagedReadFrame *previous;
  Reads *observer;
  size_t baseCollection;
  size_t baseToken;
  size_t depth = 0;
  size_t basePostponedHeap = 0;
  size_t basePostponedGroups = 0;
  PostponedOverflow *postponedOverflow = nullptr;
  bool priming;
  bool hasPostponed = false;
};

/// Whether the runtime holds the activation running now: a process
/// activation it executes, in either tier, or an observer it evaluates. An
/// eval owner that the generated coordinator runs is not one.
inline bool runtimeHoldsActivation(const talos_rt_context *context) {
  return context->activeNativeProcess || context->observerDepth;
}

/// Counts, while it runs and until what it caused has been delivered, an
/// application routine (a context import, a calltf) that generated code calls
/// from an activation the runtime does not hold: the code beneath it, and
/// beneath any callback it causes, may still store without publishing.
class UnheldApplicationCall {
public:
  explicit UnheldApplicationCall(talos_rt_context *context)
      : context(context && !runtimeHoldsActivation(context) ? context
                                                            : nullptr) {
    if (this->context)
      ++this->context->vpiUnheldCallers;
  }
  UnheldApplicationCall(const UnheldApplicationCall &) = delete;
  UnheldApplicationCall &operator=(const UnheldApplicationCall &) = delete;
  ~UnheldApplicationCall() {
    if (context)
      --context->vpiUnheldCallers;
  }

private:
  talos_rt_context *context;
};

// Execute due Pre-Active foreign work; never advance time or drain actors.
talos_rt_status
talos_rt_vpi_dispatch_time_callbacks_unlocked(talos_rt_context *context);
/// VPI synchronization callback stages (IEEE 1800-2023 4.10 Table 4-1).
enum : uint32_t {
  TALOS_RT_VPI_SYNC_PRE_NBA = 0,
  TALOS_RT_VPI_SYNC_READ_ONLY = 1,
  TALOS_RT_VPI_SYNC_END_TIME = 2,
  TALOS_RT_VPI_SYNC_POST_NBA = 3,
};
/// Whether a synchronization callback of `stage` is due in this time slot.
bool talos_rt_vpi_sync_due_unlocked(talos_rt_context *context, uint32_t stage);
talos_rt_status
talos_rt_vpi_dispatch_sync_callbacks_unlocked(talos_rt_context *context,
                                              uint32_t stage);

// Whether any owner runs its source route now (OwnerRevocation.cpp). Inline:
// every clock-loop preparation asks.
inline bool
talos_rt_owner_revocation_any_transferred(const talos_rt_context *context) {
  const NativeOwnerRevocationState *state =
      context->nativeOwnerRevocation.get();
  return state && state->transferredOwners != 0;
}

inline ReplaceableEventFeatureState *
talos_rt_replaceable_events(talos_rt_context *context) {
  return context && context->clockOccurrences
             ? context->clockOccurrences->replaceableEvents.get()
             : nullptr;
}

inline const ReplaceableEventFeatureState *
talos_rt_replaceable_events(const talos_rt_context *context) {
  return context && context->clockOccurrences
             ? context->clockOccurrences->replaceableEvents.get()
             : nullptr;
}

inline void talos_rt_invalidate_design_ready_cohort(talos_rt_context *context) {
  if (!context)
    return;
  context->designReadyCohortExactScan = false;
  if (!context->designReadyCohort)
    return;
  context->designReadyCohort->valid = false;
  context->designReadyCohort->suppressed = false;
  context->designReadyCohort->requiresLivePollOrder = false;
}

// Caller holds the context lock and handles allocation failures. Record only
// new signal, named event and termination wakes. Other mutations invalidate
// the selection, so gaps cannot be mistaken for wakes.
inline void talos_rt_record_native_ready_publication_unlocked(
    talos_rt_context *context, uint64_t token, bool inserted) {
  uint64_t previous = context->schedulerSelectionGeneration;
  if (++context->schedulerSelectionGeneration == 0)
    context->schedulerSelectionGeneration = 1;
  auto *batch = context->nativeReadyPublicationBatch;
  if (!batch || !batch->valid)
    return;
  auto process = context->scheduledProcessIndices.find(token);
  if (!inserted || batch->generation != previous ||
      context->schedulerSelectionGeneration == 1 ||
      process == context->scheduledProcessIndices.end() ||
      process->second >= context->scheduledProcesses.size() ||
      context->scheduledProcesses[process->second].token != token ||
      context->scheduledProcesses[process->second].readyBatchTicket ==
          batch->ticket) {
    batch->valid = false;
    return;
  }
  batch->tokens.push_back(token);
  batch->generation = context->schedulerSelectionGeneration;
}

inline void talos_rt_set_design_task_filter_unlocked(talos_rt_context *context,
                                                     bool active,
                                                     uint64_t forcedTask) {
  if (!context)
    return;
  if (context->nativeScheduleDesignTaskFilterActive != active ||
      context->nativeScheduleForcedDesignTask != forcedTask)
    talos_rt_invalidate_design_ready_cohort(context);
  context->nativeScheduleDesignTaskFilterActive = active;
  context->nativeScheduleForcedDesignTask = forcedTask;
}

void talos_rt_sync_native_state_range_unlocked(talos_rt_context *context,
                                               uint64_t begin, uint64_t width);

void talos_rt_sampled_container_watch(
    talos_rt_context *context, talos_rt_context::SampledSlotKey key,
    talos_rt_context::SampledPropertySlot &slot, uint64_t oldIdentity,
    talos_rt_object_v1 *live, bool nested = false);
talos_rt_status
talos_rt_capture_preponed_unlocked(talos_rt_context *context,
                                   talos_rt_sampled_plane_copy copy = nullptr);
/// Retakes the time-zero Preponed snapshot once the root initializer has run.
/// Declaration initializers precede every time-zero event (IEEE 1800-2023
/// 6.8, 16.5.1), so the values they establish are what time zero samples.
talos_rt_status
talos_rt_recapture_initialized_preponed_unlocked(talos_rt_context *context);

// Emit every waveform value that changed during the time slot that is about to
// end. Called immediately before each scheduler time advance and once more when
// the run terminates, so a slot is recorded exactly once at its own time. This
// is a no-op when no dump file is open.
talos_rt_status talos_rt_dump_slot_unlocked(talos_rt_context *context);

// Nonzero while a dump file is open. Execution tiers that advance time without
// re-entering the runtime must not be selected while this holds, unless they
// end every slot with talos_rt_v1_scheduler_postponed_slot_aot while
// postponedSlotHooks says so (TALOS_RT_NATIVE_SCHEDULE_POSTPONED_HOOKS).
bool talos_rt_dump_active_unlocked(const talos_rt_context *context);

// Number of distinct canonical ranges the dump differences per time slot.
// Aliased declarations collapse onto one range, so this is at most the number
// of traced `$var` declarations.
uint64_t talos_rt_dump_traced_range_count(const talos_rt_context *context);

// Flush and release the dump state during context teardown.
// IEEE 1800-2023 D.11 and D.13 over the design database: the first top-level
// module's name, and the listing of $showvars.
std::string talos_rt_interactive_first_scope(talos_rt_context *context);
talos_rt_status
talos_rt_interactive_show_vars(talos_rt_context *context,
                               const std::vector<std::string> &paths);
talos_rt_status talos_rt_interactive_scope_objects(
    talos_rt_context *context, const std::string &scope,
    std::vector<std::string> &paths);

void talos_rt_dump_destroy(talos_rt_context *context) noexcept;

inline std::unordered_set<uint64_t> &
talos_rt_unstarted_actors(talos_rt_context *context, uint32_t phase) {
  return phase == 0 ? context->unstartedActiveActors
                    : context->unstartedFinalActors;
}

inline void talos_rt_register_unstarted_actor(talos_rt_context *context,
                                              uint32_t phase,
                                              uint64_t logicalToken) {
  talos_rt_unstarted_actors(context, phase).insert(logicalToken);
}

inline void talos_rt_unregister_unstarted_actor(talos_rt_context *context,
                                                uint32_t phase,
                                                uint64_t logicalToken) {
  talos_rt_unstarted_actors(context, phase).erase(logicalToken);
}

// The channels of `descriptor` that still name the files they named at `epoch`
// (talos_rt_v1_file_bound_channels).
uint32_t talos_rt_bound_channels_unlocked(const talos_rt_context *context,
                                          uint32_t descriptor, uint64_t epoch);
// Cancels the $fmonitor processes left without a channel by an $fclose
// (IEEE 1800-2023 21.3.1, 21.3.2).
void talos_rt_cancel_file_monitors_unlocked(talos_rt_context *context);
inline bool talos_rt_logical_process_terminated(const talos_rt_context *context,
                                                uint64_t logicalToken) {
  if (!context || logicalToken == 0)
    return false;
  if ((logicalToken & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) != 0)
    return context->terminatedNativeProcesses.count(
               logicalToken & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) != 0;
  return context->terminatedDesignTasks.count(logicalToken) != 0;
}

// Records that a logical process finished or was killed, then readmits the
// native processes parked on it whose await or join wait is now ready
// (IEEE 1800-2023 9.3.2, 9.7). Returns whether it was newly recorded.
bool talos_rt_record_termination_unlocked(talos_rt_context *context,
                                          uint64_t logicalToken,
                                          const RandomStream &random);

// An await or join wait becomes ready only when a process it names
// terminates. Parks a native process just suspended at such a wait while the
// wait is not ready, so the scheduler stops polling it. A process that cannot
// park stays an ordinary poll candidate.
void talos_rt_park_termination_wait_unlocked(talos_rt_context *context,
                                             ScheduledProcess &process);
// Returns every parked waiter to polling, as before parking. A rollback of
// recorded terminations calls it: those terminations took their waiter lists.
void talos_rt_unpark_termination_waiters_unlocked(
    talos_rt_context *context) noexcept;

// Whether a process that is created now is one that another than the root
// forks. The root creates the procedures of the design.
inline bool talos_rt_forks_unlocked(const talos_rt_context *context) {
  uint64_t creator = context->activeLogicalProcessToken;
  if ((creator & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) == 0)
    return creator != 0;
  auto indexed = context->scheduledProcessIndices.find(
      creator & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG);
  return indexed != context->scheduledProcessIndices.end() &&
         indexed->second < context->scheduledProcesses.size() &&
         !context->scheduledProcesses[indexed->second].rootProcess;
}

// Whether a callback of a VPI client executes in the run of the active process.
inline bool talos_rt_client_runs_unlocked(const talos_rt_context *context) {
  return context->clientCallbackProcess != 0 &&
         context->clientCallbackProcess == context->activeLogicalProcessToken;
}

// Top-level logical process that originated the active execution, or 0 when no
// user procedure is active or a VPI client executes.
inline uint64_t
talos_rt_active_origin_process_unlocked(const talos_rt_context *context) {
  if (talos_rt_client_runs_unlocked(context)) [[unlikely]]
    return 0;
  const uint64_t origin = context->activeOriginProcess;
  return origin != 0 && origin != kNoUpdateOwner
             ? origin
             : context->activeLogicalProcessToken;
}

// The process that an update scheduled now belongs to, or 0.
inline uint64_t
talos_rt_update_owner_unlocked(const talos_rt_context *context) {
  if (talos_rt_client_runs_unlocked(context)) [[unlikely]]
    return 0;
  const uint64_t origin = context->activeOriginProcess;
  if (origin == 0)
    return context->activeLogicalProcessToken;
  return origin == kNoUpdateOwner ? 0 : origin;
}

// Whether an update being published belongs to `logicalToken` (either directly,
// via a forked/deferred child, or via a committing NBA it scheduled).
inline bool
talos_rt_is_own_suppressed_update_unlocked(const talos_rt_context *context,
                                           uint64_t logicalToken) {
  return logicalToken != 0 &&
         (context->updatingLogicalProcessToken == logicalToken ||
          talos_rt_active_origin_process_unlocked(context) == logicalToken);
}

// Whether a change of a VPI client in the run of the process wakes it at this
// wait.
inline bool talos_rt_takes_client_change(const SignalWaitLatch *latch) {
  return latch && latch->takesClientChanges && !latch->parked;
}

// Whether the logical process waits at an Active handoff.
inline bool talos_rt_at_active_handoff(const talos_rt_context *context,
                                       uint64_t logicalToken) {
  if ((logicalToken & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) != 0) {
    uint64_t token = logicalToken & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;
    auto indexed = context->scheduledProcessIndices.find(token);
    if (indexed == context->scheduledProcessIndices.end() ||
        indexed->second >= context->scheduledProcesses.size())
      return false;
    const ScheduledProcess &process =
        context->scheduledProcesses[indexed->second];
    return process.instance && process.token == token &&
           !process.explicitlySuspended && process.atActiveHandoff();
  }
  auto indexed = context->scheduledDesignTaskIndices.find(logicalToken);
  if (indexed == context->scheduledDesignTaskIndices.end() ||
      indexed->second >= context->scheduledDesignTasks.size())
    return false;
  const ScheduledDesignTask &task =
      context->scheduledDesignTasks[indexed->second];
  return !task.terminated && task.id == logicalToken &&
         !task.explicitlySuspended && task.atActiveHandoff();
}

inline bool talos_rt_active_handoff_pending(const talos_rt_context *context) {
  return std::any_of(context->activeHandoffActors.begin(),
                     context->activeHandoffActors.end(),
                     [&](uint64_t logicalToken) {
                       return talos_rt_at_active_handoff(context, logicalToken);
                     });
}

inline void talos_rt_record_active_handoff(talos_rt_context *context,
                                           uint64_t logicalToken) {
  auto &actors = context->activeHandoffActors;
  actors.erase(std::remove_if(actors.begin(), actors.end(),
                              [&](uint64_t other) {
                                return other == logicalToken ||
                                       !talos_rt_at_active_handoff(context,
                                                                   other);
                              }),
               actors.end());
  actors.push_back(logicalToken);
}

// The earliest home region holding an actor that has never run, or UINT32_MAX
// when every actor of this phase has started. A never-started actor takes its
// first activation ahead of signal resumptions in its own region, but it must
// not hold back an earlier one: a postponed $monitor actor that preempted the
// active region would observe the values from before that region ran, and the
// Postponed region would then be reached twice in one time slot
// (IEEE 1800-2017 4.4.2.9).
inline uint32_t talos_rt_unstarted_actor_region(talos_rt_context *context,
                                                uint32_t phase) {
  auto &actors = talos_rt_unstarted_actors(context, phase);
  const bool handoff =
      !actors.empty() && talos_rt_active_handoff_pending(context);
  uint32_t earliest = UINT32_MAX;
  for (auto actor = actors.begin(); actor != actors.end();) {
    uint64_t logicalToken = *actor;
    bool pending = false;
    bool explicitlySuspended = false, forked = false;
    uint32_t homeRegion = TALOS_RT_REGION_ACTIVE;
    if ((logicalToken & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) != 0) {
      uint64_t token = logicalToken & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;
      auto indexed = context->scheduledProcessIndices.find(token);
      if (indexed != context->scheduledProcessIndices.end() &&
          indexed->second < context->scheduledProcesses.size()) {
        const ScheduledProcess &process =
            context->scheduledProcesses[indexed->second];
        pending = process.instance && process.token == token &&
                  process.phase == phase && !process.started;
        explicitlySuspended = process.explicitlySuspended;
        forked = process.forked;
        homeRegion = process.homeRegion;
      }
    } else {
      auto indexed = context->scheduledDesignTaskIndices.find(logicalToken);
      if (indexed != context->scheduledDesignTaskIndices.end() &&
          indexed->second < context->scheduledDesignTasks.size()) {
        const ScheduledDesignTask &task =
            context->scheduledDesignTasks[indexed->second];
        pending = !task.terminated && task.id == logicalToken &&
                  task.phase == phase && !task.started;
        explicitlySuspended = task.explicitlySuspended;
        forked = task.forked;
        homeRegion = task.homeRegion;
      }
    }
    if (!pending) {
      actor = actors.erase(actor);
      continue;
    }
    // An externally suspended actor remains live and unstarted, but it must
    // not hold back runnable actors in its home region. Keep its token in the
    // inventory so clearing explicit suspension restores bootstrap ordering.
    // Nor does a forked one while a process is at an Active handoff.
    if (explicitlySuspended || (forked && handoff)) {
      ++actor;
      continue;
    }
    // Nothing can precede the active region, so stop compacting there.
    if (homeRegion == TALOS_RT_REGION_ACTIVE)
      return TALOS_RT_REGION_ACTIVE;
    earliest = std::min(earliest, homeRegion);
    ++actor;
  }
  return earliest;
}

// Read-only counterpart used by inspection APIs. Unlike the scheduler helper,
// this never compacts stale inventory entries.
inline uint32_t
talos_rt_peek_unstarted_actor_region(const talos_rt_context *context,
                                     uint32_t phase) {
  const auto &actors = phase == 0 ? context->unstartedActiveActors
                                  : context->unstartedFinalActors;
  const bool handoff =
      !actors.empty() && talos_rt_active_handoff_pending(context);
  uint32_t earliest = UINT32_MAX;
  for (uint64_t logicalToken : actors) {
    bool pending = false;
    bool explicitlySuspended = false, forked = false;
    uint32_t homeRegion = TALOS_RT_REGION_ACTIVE;
    if ((logicalToken & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) != 0) {
      uint64_t token = logicalToken & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;
      auto indexed = context->scheduledProcessIndices.find(token);
      if (indexed != context->scheduledProcessIndices.end() &&
          indexed->second < context->scheduledProcesses.size()) {
        const ScheduledProcess &process =
            context->scheduledProcesses[indexed->second];
        pending = process.instance && process.token == token &&
                  process.phase == phase && !process.started;
        explicitlySuspended = process.explicitlySuspended;
        forked = process.forked;
        homeRegion = process.homeRegion;
      }
    } else {
      auto indexed = context->scheduledDesignTaskIndices.find(logicalToken);
      if (indexed != context->scheduledDesignTaskIndices.end() &&
          indexed->second < context->scheduledDesignTasks.size()) {
        const ScheduledDesignTask &task =
            context->scheduledDesignTasks[indexed->second];
        pending = !task.terminated && task.id == logicalToken &&
                  task.phase == phase && !task.started;
        explicitlySuspended = task.explicitlySuspended;
        forked = task.forked;
        homeRegion = task.homeRegion;
      }
    }
    if (!pending || explicitlySuspended || (forked && handoff))
      continue;
    if (homeRegion == TALOS_RT_REGION_ACTIVE)
      return TALOS_RT_REGION_ACTIVE;
    earliest = std::min(earliest, homeRegion);
  }
  return earliest;
}

/// The caller that an import call left on the host stack while the exported
/// task it called runs (IEEE 1800-2023 35.5.1.5), if `logical` is one.
inline talos_rt_context::DpiHostActivation *
talos_rt_dpi_host_activation(talos_rt_context *context, uint64_t logical) {
  for (auto &host : context->dpiHostActivations)
    if (host.logical == logical)
      return &host;
  return nullptr;
}

/// The logical process running the part of a parked caller's thread that
/// can run: the exported task its import call entered, or, when that task is
/// parked in an import call of its own, that call's exported task, and so on
/// (IEEE 1800-2023 35.5.1.5). Process control and state of the thread act on
/// it.
inline uint64_t talos_rt_dpi_host_thread(talos_rt_context *context,
                                         uint64_t logical) {
  for (auto *host = talos_rt_dpi_host_activation(context, logical); host;
       host = talos_rt_dpi_host_activation(context, logical))
    logical = host->exportTask;
  return logical;
}

/// The thread a logical process runs on: the caller of the import call whose
/// exported task it runs, through nested import calls (IEEE 1800-2023
/// 35.5.1.5, 35.8), or the process itself. A deeper call is pushed after the
/// one that entered its caller, so one innermost-first pass follows a chain.
inline uint64_t talos_rt_dpi_thread_of(const talos_rt_context *context,
                                       uint64_t logical) {
  for (auto host = context->dpiHostActivations.rbegin();
       logical != 0 && host != context->dpiHostActivations.rend(); ++host)
    if (host->exportTask == logical)
      logical = host->logical;
  return logical;
}

/// Whether `logical` is a child process of `thread` for wait fork (IEEE
/// 1800-2023 9.6.1): one it forked, also from an exported task it runs, but
/// not an exported task's activation, which runs as the thread itself
/// (35.5.1.5, 35.8).
inline bool talos_rt_thread_child(const talos_rt_context *context,
                                  uint64_t logical, uint64_t parent,
                                  uint64_t thread) {
  return parent == thread && talos_rt_dpi_thread_of(context, logical) != thread;
}

inline bool talos_rt_unstarted_actor_pending(talos_rt_context *context,
                                             uint32_t phase) {
  // Keep the steady-state empty inventory check inline. Region selection also
  // compacts stale startup entries and is intentionally a much larger helper.
  return !talos_rt_unstarted_actors(context, phase).empty() &&
         talos_rt_unstarted_actor_region(context, phase) != UINT32_MAX;
}

/// Whether no runtime consumer can observe a value change of the static
/// object `stableID` names: nothing subscribes to it (the counting filter has
/// false positives, never false negatives) and no publication-time side
/// effect (coverage, clock occurrences, exact events, VPI observation,
/// observer evaluation, snapshots, pending computed or conditional waiters)
/// is live (two-tier B2 Q4). Force/assign masks and generated fanout (a
/// native schedule plan) are the caller's to check.
bool talos_rt_transition_unconsumed_unlocked(const talos_rt_context *context,
                                             uint64_t stableID);

/// Whether a clock set with a condition reads values as they were published.
inline __attribute__((always_inline)) bool
talos_rt_keeps_signal_snapshots(const talos_rt_context *context) {
  return context->clockOccurrences &&
         context->clockOccurrences->conditionalWaitCount != 0;
}

/// Whether generated code may write the condition of a waiting `iff` without
/// telling the runtime. A plan with static fanout publishes every such write
/// (buildNativeStaticFanoutPlan).
inline __attribute__((always_inline)) bool
talos_rt_iff_reads_generated_state(const talos_rt_context *context) {
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  return context->conditionalSignalSubscriptions != 0 &&
         !(plan && (plan->flags & (TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT |
                                   TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT)));
}

/// Whether some wait reads the value of a condition when its event happens,
/// beyond what the plan accounts for.
inline __attribute__((always_inline)) bool
talos_rt_has_conditional_signal_waiters(const talos_rt_context *context) {
  return context && (talos_rt_iff_reads_generated_state(context) ||
                     talos_rt_keeps_signal_snapshots(context));
}

inline bool talos_rt_is_clock_occurrence_wait_flags(uint32_t flags) {
  return (flags & ~(TALOS_RT_WAIT_CLOCK_OCCURRENCE_SLOT_FINAL |
                    TALOS_RT_WAIT_CLOCK_OCCURRENCE_OBSERVERS)) ==
         TALOS_RT_WAIT_CLOCK_OCCURRENCE;
}

inline bool talos_rt_is_slot_final_clock_occurrence_wait_flags(uint32_t flags) {
  return talos_rt_is_clock_occurrence_wait_flags(flags) &&
         (flags & TALOS_RT_WAIT_CLOCK_OCCURRENCE_SLOT_FINAL) != 0;
}

inline bool talos_rt_is_slot_final_clock_occurrence_wait(
    const talos_rt_wait_record_v1 *wait) {
  return wait &&
         talos_rt_is_slot_final_clock_occurrence_wait_flags(wait->flags);
}

inline void noteNativeSlotFinalWait(talos_rt_context *context,
                                    const talos_rt_wait_record_v1 *wait) {
  if (wait && wait->kind == TALOS_RT_SUSPEND_EDGE &&
      talos_rt_is_slot_final_clock_occurrence_wait_flags(wait->flags))
    context->nativeSlotFinalWaitArmed = true;
}

inline bool
talos_rt_design_signal_wait_blocked(const ScheduledDesignTask &task) {
  if (task.terminated || !task.started || task.signalTriggered)
    return false;
  if (task.suspendKind == TALOS_RT_SUSPEND_FOREVER)
    return true;
  bool signalSuspend = task.suspendKind == TALOS_RT_SUSPEND_CHANGE ||
                       task.suspendKind == TALOS_RT_SUSPEND_EDGE;
  if (signalSuspend && task.waitSize >= sizeof(talos_rt_wait_record_v1) &&
      task.waitOffset <= task.frame.size() &&
      task.waitSize <= task.frame.size() - task.waitOffset) {
    const auto *wait = reinterpret_cast<const talos_rt_wait_record_v1 *>(
        task.frame.data() + task.waitOffset);
    if (talos_rt_is_clock_occurrence_wait_flags(wait->flags))
      return true;
  }
  // The end of the time slot wakes a monitor (IEEE 1800-2023 21.2.3).
  if (task.postponedObserverWait &&
      task.suspendKind == TALOS_RT_SUSPEND_OBSERVER)
    return true;
  return !task.signalSubscriptions.empty() && task.signalLatch &&
         !task.signalLatch->triggered &&
         (signalSuspend || task.suspendKind == TALOS_RT_SUSPEND_OBSERVER);
}

/// Whether `task` waits for a later time and for nothing else.
inline bool talos_rt_design_task_sleeps(const talos_rt_context *context,
                                        const ScheduledDesignTask &task) {
  return !task.terminated && task.started && task.phase == 0 && !task.urgent &&
         !task.signalTriggered && task.suspendKind == TALOS_RT_SUSPEND_DELAY &&
         task.wakeTime > context->schedulerTime;
}
/// Puts `task` where the scheduler finds it once it can run: among the poll
/// candidates, or in the calendar if it sleeps until a later time. The slot of
/// that time admits it (IEEE 1800-2023 4.4, 9.4.1).
void talos_rt_index_design_task_unlocked(talos_rt_context *context,
                                         const ScheduledDesignTask &task);
/// Whether a design task may be ready.
inline bool talos_rt_design_task_may_run(const talos_rt_context *context) {
  return context->designReadyCohort ||
         (!context->scheduledDesignTasks.empty() &&
          (!context->designPollCandidates.empty() ||
           context->scheduledDesignTaskIndices.size() !=
               context->scheduledDesignTasks.size()));
}

ManagedHeap *talos_rt_managed_heap_create(talos_rt_context *context);
void talos_rt_managed_heap_destroy(ManagedHeap *heap) noexcept;
// Reserve a nonzero identity in the same context-local namespace as managed
// objects. This does not allocate or root an object and needs no active lane.
talos_rt_status
talos_rt_managed_identity_reserve(talos_rt_context *context,
                                  uint64_t *outIdentity) noexcept;
// IEEE 1800-2023 9.7 and 37.33: map an existing process class object to a
// stable identity shared with the managed-object namespace. Finished/killed
// process objects remain valid through the scheduler's existing tombstones.
talos_rt_status
talos_rt_process_object_identity(talos_rt_context *context,
                                 uint64_t logicalProcess,
                                 uint64_t *outIdentity) noexcept;
/// Collections the heap made at designated collection points.
uint64_t talos_rt_managed_heap_designated_collections(ManagedHeap *heap);
/// Whether a schedule has designated the heap's collection points.
bool talos_rt_managed_heap_collections_designated(ManagedHeap *heap);
/// Compiled code roots managed values only at GC polls; allocation records
/// pressure instead of collecting (TALOS_RT_EXECUTION_POLLED_COLLECTION).
void talos_rt_managed_heap_poll_collections(ManagedHeap *heap);
bool talos_rt_managed_heap_collections_polled(ManagedHeap *heap);
/// Whether a collector waits for the active lanes to park.
bool talos_rt_managed_heap_collection_requested(ManagedHeap *heap);
/// Reclaim pressure that is due between two activations. Does nothing while
/// this thread runs a managed activation.
talos_rt_status
talos_rt_managed_heap_collect_between_activations(talos_rt_context *context);
talos_rt_status talos_rt_managed_execution_enter(talos_rt_context *context,
                                                 talos_rt_gc_lane_v1 **outLane,
                                                 bool *outEntered);
void talos_rt_managed_execution_leave(talos_rt_gc_lane_v1 *lane, bool entered);
/// What a scheduler run (runScheduler) holds until it ends. The managed
/// lane (two-tier B2 Q3): the outermost run on a thread arms it; the run's
/// first execution scope enters the lane and the lane stays entered until the
/// run ends, so the run's later scopes reuse it. Collection points reached
/// with no scope open still collect with the held lane, and a scope opened
/// there first serves a collector another thread requested. And the native
/// writers waiting beneath the run (NativeRangeSync.h), which the run
/// suspends at its first step that imports while the planes are apart.
struct SchedulerRunHold;
/// The outermost run armed on this thread. A function-local thread_local of
/// trivial type needs no initialization guard, so the run's arm and release
/// stay a few inline instructions (see ContextMutex.h for the one-instance
/// assumption).
inline SchedulerRunHold *&armedManagedRunHold() {
  static thread_local SchedulerRunHold *armed = nullptr;
  return armed;
}
/// Leaves the lane a run's first scope entered.
void talos_rt_managed_run_hold_release(SchedulerRunHold *hold);
/// Leaves a lane the run holds between scopes; the run's next scope enters it
/// again.
void talos_rt_managed_run_hold_pause(SchedulerRunHold *hold);
/// Serves a collector another thread requested while the run holds its lane
/// between scopes.
void talos_rt_managed_run_hold_serve(SchedulerRunHold *hold);
using ManagedRootVisit = void (*)(void *, talos_rt_object_v1 **);
using ManagedRootEnumerate = void (*)(void *, ManagedRootVisit, void *);

// Caller-owned lane-local root provider. Providers form a stack and enumerate
// typed storage directly, avoiding a root record or allocation per managed
// value.
struct ManagedRootProvider {
  ManagedRootEnumerate enumerate = nullptr;
  void *environment = nullptr;
  ManagedRootProvider *previous = nullptr;
  uint64_t cookie = 0;
};

talos_rt_status talos_rt_managed_roots_push(talos_rt_gc_lane_v1 *lane,
                                            ManagedRootProvider *provider,
                                            ManagedRootEnumerate enumerate,
                                            void *environment);
talos_rt_status talos_rt_managed_roots_pop(talos_rt_gc_lane_v1 *lane,
                                           ManagedRootProvider *provider);
const talos_rt_class_descriptor_v1 *
talos_rt_managed_class_lookup(talos_rt_context *context, uint64_t classID);
talos_rt_random_state_v1 *
talos_rt_random_active_state_unlocked(talos_rt_context *context);
/// A copy of the active generator for an exported task, which draws from the
/// generator of the thread that it runs on (IEEE 1800-2023 18.14.1, 35.5.1.5).
RandomStream talos_rt_random_lend_active_unlocked(talos_rt_context *context);
/// The generator state a logical process owns, live or terminated; null for an
/// unknown process. Does not forward a caller parked in an import call.
talos_rt_random_state_v1 *
talos_rt_process_random_state_unlocked(talos_rt_context *context,
                                       uint64_t logicalProcess);
void talos_rt_random_split_unlocked(talos_rt_context *context,
                                    RandomStream &child);
void talos_rt_random_split_detached_unlocked(talos_rt_context *context,
                                             RandomStream &child);
uint64_t
talos_rt_random_initialization_scope_unlocked(talos_rt_context *context);
void talos_rt_random_split_initialization_unlocked(talos_rt_context *context,
                                                   uint64_t scope,
                                                   RandomStream &child);
void talos_rt_random_split_initialization_detached_unlocked(
    talos_rt_context *context, uint64_t scope, RandomStream &child);
void talos_rt_random_seed_context_unlocked(talos_rt_context *context,
                                           uint64_t seed);
bool talos_rt_managed_object_belongs_to(talos_rt_context *context,
                                        talos_rt_object_v1 *object) noexcept;
talos_rt_context *
talos_rt_managed_lane_context(const talos_rt_gc_lane_v1 *lane) noexcept;
const talos_rt_element_type_v1 *
talos_rt_managed_element_type_lookup(talos_rt_context *context,
                                     uint64_t typeID);

using ManagedObjectAccess = talos_rt_status (*)(void *, uint8_t *, uint64_t);
using ManagedTraceVisit = void (*)(void *, talos_rt_object_v1 *);
struct ManagedObjectLease;
TALOS_RT_FEATURE_HELPER void
talos_rt_managed_object_release(ManagedObjectLease *lease) noexcept;
struct ManagedObjectLease {
  void *metadata = nullptr;
  uint8_t *object = nullptr;
  uint64_t extent = 0;
  uint32_t ticket = 0;

  ManagedObjectLease() = default;
  ManagedObjectLease(const ManagedObjectLease &) = delete;
  ManagedObjectLease &operator=(const ManagedObjectLease &) = delete;
  ManagedObjectLease(ManagedObjectLease &&other) noexcept {
    *this = std::move(other);
  }
  ManagedObjectLease &operator=(ManagedObjectLease &&other) noexcept {
    if (this != &other) {
      talos_rt_managed_object_release(this);
      metadata = std::exchange(other.metadata, nullptr);
      object = std::exchange(other.object, nullptr);
      extent = std::exchange(other.extent, 0);
      ticket = std::exchange(other.ticket, 0);
    }
    return *this;
  }
  ~ManagedObjectLease() { talos_rt_managed_object_release(this); }
};
// IEEE 1800-2023 37.33: mailboxes and semaphores are class objects even
// though their implementation uses managed container storage. Inspect an
// already-acquired lease so a caller never reacquires the same ticket lock.
enum class BuiltinClassKind : uint32_t {
  None = TALOS_RT_BUILTIN_CLASS_NONE,
  Mailbox = TALOS_RT_BUILTIN_CLASS_MAILBOX,
  Semaphore = TALOS_RT_BUILTIN_CLASS_SEMAPHORE
};
BuiltinClassKind
talos_rt_builtin_class_kind(const ManagedObjectLease &lease) noexcept;

// The check of changes in the Postponed region that the compiler can't make
// (IEEE 1800-2023 4.4.2.9): only the runtime knows whether an evaluation made
// the object behind a handle itself.
inline bool talos_rt_runs_postponed(const talos_rt_context *context) {
  return context &&
         __builtin_expect(
             context->activeExecRegion == TALOS_RT_REGION_POSTPONED, 0);
}
// Describes the change `effect` as the error that ends the simulation.
__attribute__((cold)) talos_rt_status
talos_rt_refuse_postponed(talos_rt_context *context, const char *effect);
// `object` was just made.
void talos_rt_note_postponed_object(talos_rt_context *context,
                                    const talos_rt_object_v1 *object);
// Whether the running evaluation made `object`.
bool talos_rt_made_postponed(talos_rt_context *context,
                             const talos_rt_object_v1 *object);
// Refuses `effect`, a change of `object`, if the running evaluation did not
// make the object. A null handle has an error of its own.
__attribute__((cold)) talos_rt_status talos_rt_check_postponed_object(
    talos_rt_context *context, const talos_rt_object_v1 *object,
    const char *effect);
// Whether a store through a reference changes storage of the design, not of the
// running activation. The arguments are those of
// talos_rt_v1_argument_ref_store.
bool talos_rt_refers_to_design(talos_rt_context *context,
                               talos_rt_object_v1 *owner, uint64_t payload,
                               uint32_t managed);

// Classification reads only immutable metadata and never takes an object
// ticket lock. The caller must keep the object live in an active GC lane.
BuiltinClassKind
talos_rt_builtin_class_kind_unlocked(talos_rt_object_v1 *object) noexcept;
BuiltinClassKind talos_rt_builtin_container_kind(const uint8_t *object,
                                                 uint64_t extent) noexcept;
// Resolve a direct builtin or a user class's private direct builtin payload.
// The returned payload borrows the caller's active GC lifetime; no root is
// added.
talos_rt_status talos_rt_builtin_class_payload(talos_rt_object_v1 *object,
                                               BuiltinClassKind expected,
                                               talos_rt_object_v1 **outPayload);

// Copies mailbox messages in FIFO order, with each value plane followed by
// its unknown plane when the element is four-state. The caller must keep its
// GC lane active and root traced copied values before reaching a safepoint.
// No lease for mailbox may be held while calling this helper.
talos_rt_status
talos_rt_mailbox_snapshot(talos_rt_object_v1 *mailbox,
                          const talos_rt_element_type_v1 **outElement,
                          std::vector<uint8_t> &outValues);

// Snapshot exact live threads still blocked on a named event. Event IDs are
// executable event identities; UINT64_MAX is the language null event.
talos_rt_status
talos_rt_named_event_waiters(talos_rt_context *context, uint64_t eventID,
                             std::vector<uint64_t> &outProcesses);

// The outermost activation defines a thread's source origin, independently
// of the currently executing task/function or its lexical containment.
talos_rt_status talos_rt_logical_process_origin(talos_rt_context *context,
                                                uint64_t logicalProcess,
                                                uint64_t *outCodeUnit) noexcept;

// Copies a sequential value container without changing its contents. Mailbox
// identities are excluded; callers preserve class references instead. The
// active lane must remain entered until copied managed words are inspected.
talos_rt_status
talos_rt_container_snapshot(talos_rt_object_v1 *container, uint32_t *outKind,
                            const talos_rt_element_type_v1 **outElement,
                            std::vector<uint8_t> &outValues);

// Copy the complete value/unknown planes of a one-element boxed array. The
// caller holds an active lane until conversion of any copied managed words.
// Type ID zero denotes an unbound legacy box, not an inferred source type.
talos_rt_status
talos_rt_box_snapshot(talos_rt_object_v1 *box, uint64_t *outTypeID,
                      const talos_rt_element_type_v1 **outElement,
                      std::vector<uint8_t> &outPlanes);
// Copies one sequential-container element under the same owner/buffer access
// as its size and descriptor. A missing index requests metadata only; an index
// outside the current size returns EOF. Mailboxes and associative arrays are
// excluded. Callers keep their lane entered while inspecting managed words.
struct VPIContainerElementSnapshot {
  uint32_t kind = 0;
  uint64_t size = 0;
  const talos_rt_element_type_v1 *element = nullptr;
  std::vector<uint8_t> value;
};
talos_rt_status
talos_rt_container_element_snapshot(talos_rt_object_v1 *container,
                                    std::optional<uint64_t> index,
                                    VPIContainerElementSnapshot *outSnapshot);

// Sparse associative snapshots preserve exact stored keys and value planes.
// Managed key words remain weak; callers keep their lane active until copying
// the referenced values. Entries are returned in the runtime's index order,
// without publishing or allocating its managed ordering cache.
struct VPIAssocSnapshotEntry {
  uint64_t keyWidth = 0;
  // Context-local equality encoding, independent of live key allocations.
  // Aggregate/container keys use the runtime's canonical key serializer.
  std::vector<uint8_t> identity;
  std::vector<uint8_t> key;
  std::vector<uint8_t> value;
};
struct VPIAssocSnapshot {
  uint32_t keyKind = 0;
  uint64_t keyWidth = 0;
  const talos_rt_element_type_v1 *keyElement = nullptr;
  const talos_rt_element_type_v1 *element = nullptr;
  std::vector<VPIAssocSnapshotEntry> entries;
};
talos_rt_status talos_rt_assoc_snapshot(talos_rt_object_v1 *array,
                                        VPIAssocSnapshot *outSnapshot);

// Returns logical process tokens, including the native-process tag. The
// caller holds an active lane and no lease for object; the helper does not
// change wait readiness or scheduler state and promises no iteration order.
talos_rt_status
talos_rt_builtin_class_waiters(talos_rt_gc_lane_v1 *lane,
                               talos_rt_object_v1 *object,
                               std::vector<uint64_t> &outProcesses);

talos_rt_status talos_rt_managed_allocate(talos_rt_gc_lane_v1 *lane,
                                          talos_rt_managed_kind_v1 kind,
                                          uint64_t extent, uint64_t alignment,
                                          const void *runtimeDescriptor,
                                          talos_rt_object_v1 **outObject);
// Allocate while the calling lane remains active without entering a
// safepoint. This is reserved for publishing allocation-backed caches from
// operations whose inputs are not compiler-visible GC roots. The allocation
// still uses the ordinary allocator and updates all accounting; a subsequent
// ordinary allocation observes the collection threshold.
TALOS_RT_FEATURE_HELPER talos_rt_status
talos_rt_managed_allocate_without_safepoint(talos_rt_gc_lane_v1 *lane,
                                            talos_rt_managed_kind_v1 kind,
                                            uint64_t extent, uint64_t alignment,
                                            const void *runtimeDescriptor,
                                            talos_rt_object_v1 **outObject);
talos_rt_status
talos_rt_managed_object_access(talos_rt_object_v1 *object,
                               talos_rt_managed_kind_v1 expectedKind,
                               ManagedObjectAccess access, void *environment);
// Mutate a container without a managed safepoint. The calling lane keeps
// the object live for the callback. Root it before subsequent allocation or
// observer delivery. A forced/assigned value suppresses the callback.
talos_rt_status talos_rt_mutate_owned_container(talos_rt_gc_lane_v1 *lane,
                                                talos_rt_object_v1 *container,
                                                ManagedObjectAccess access,
                                                void *environment,
                                                bool &watched);
// Feature-local zero-copy traversal can retain a managed object's ticket lock
// across an explicit continuation frame. Every successful acquire must be
// paired with exactly one release; acquiring a second lease for the same
// object before releasing the first is invalid.
TALOS_RT_FEATURE_HELPER talos_rt_status talos_rt_managed_object_acquire(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *object,
    talos_rt_managed_kind_v1 expectedKind, ManagedObjectLease *outLease);
talos_rt_managed_kind_v1
talos_rt_managed_object_kind(const talos_rt_object_v1 *object) noexcept;
uint64_t
talos_rt_managed_object_identity(const talos_rt_object_v1 *object) noexcept;
uint64_t
talos_rt_managed_object_extent(const talos_rt_object_v1 *object) noexcept;
talos_rt_context *
talos_rt_managed_object_context(const talos_rt_object_v1 *object) noexcept;

/// The mailbox generation a readiness poll starts from: read it before the
/// poll, so a mutation racing with the poll moves it past the record.
inline uint64_t
talos_rt_mailbox_generation(const talos_rt_context &context) noexcept {
  return context.mailboxGeneration.load(std::memory_order_acquire);
}
/// Whether a mailbox wait found not ready at `generation`'s predecessor polls
/// has seen no mailbox mutation since (its waitGenerations holds the
/// generation read before that poll).
inline bool
talos_rt_mailbox_wait_unchanged(uint64_t generation,
                                const std::vector<uint64_t> &generations) {
  return generations.size() == 1 && generations.front() == generation;
}
/// Whether a poll found a message for a blocked get or peek. Nothing takes the
/// message from it (IEEE 1800-2023 15.4.5), so it stays ready.
inline bool
talos_rt_mailbox_wait_granted(const std::vector<uint64_t> &generations) {
  return generations.size() == 1 && generations.front() == UINT64_MAX;
}
/// Records the result of polling a mailbox wait at `generation`. A put that was
/// ready may lose its room when a blocked get is killed. Only a mailbox of the
/// waiter's own context bumps that context's generation, so another context's
/// mailbox keeps being polled; without memory for the record the wait keeps
/// being polled too.
inline void
talos_rt_mailbox_wait_note(const talos_rt_context &context,
                           talos_rt_object_v1 *mailbox, uint32_t kind,
                           bool ready, uint64_t generation,
                           std::vector<uint64_t> &generations) noexcept {
  if (talos_rt_managed_object_context(mailbox) != &context ||
      (ready && kind == TALOS_RT_WAIT_MAILBOX_NOT_FULL))
    return;
  TALOS_RT_TRY { generations.assign(1, ready ? UINT64_MAX : generation); }
  TALOS_RT_CATCH_ALL { generations.clear(); }
}
/// Invalidates every thread's class dispatch memo. A destroyed context's
/// descriptors may be freed and their addresses reused.
void talos_rt_retire_dispatch_memos() noexcept;
const talos_rt_class_descriptor_v1 *talos_rt_managed_object_class_descriptor(
    const talos_rt_object_v1 *object) noexcept;
uint64_t talos_rt_managed_watch_range(talos_rt_object_v1 *object,
                                      uint64_t offset, uint64_t size) noexcept;
void talos_rt_managed_trace_runtime_object(talos_rt_managed_kind_v1 kind,
                                           uint8_t *object, uint64_t extent,
                                           ManagedTraceVisit visit,
                                           void *environment) noexcept;
// Replaces each container a strong slot of a traced value image holds with its
// value copy, as assignment does (IEEE 1800-2023 7.6). Mailbox and semaphore
// objects are class identities and stay shared. The caller roots the image.
talos_rt_status
talos_rt_clone_traced_containers(talos_rt_gc_lane_v1 *lane, uint8_t *image,
                                 const talos_rt_trace_layout_v1 *layout);
// A whole dynamic aggregate selected by force / procedural assign is a value,
// not a mutable reference. Suppress mutations through that selected value
// while its owning override layer is active.
bool talos_rt_managed_value_mutation_masked(
    talos_rt_object_v1 *object) noexcept;
talos_rt_status talos_rt_reference_path_shape(talos_rt_object_v1 *path,
                                              uint64_t valueSize,
                                              uint64_t bitWidth,
                                              uint32_t fourState,
                                              uint32_t managedValue);
talos_rt_status
talos_rt_reference_path_element(talos_rt_object_v1 *path,
                                const talos_rt_element_type_v1 **outElement);
// What a wait on the element or part a reference path names watches, since
// a store to it wakes that watch (IEEE 1800-2023 9.4.2, 13.5.2): the queue,
// dynamic or associative array holding the element (`container`); else the
// class property (`object` at byte offset `payload`) or the variable (static
// handle `payload` of `width` bits) the part belongs to.
struct talos_rt_reference_path_watch {
  talos_rt_object_v1 *container = nullptr;
  talos_rt_object_v1 *object = nullptr;
  uint64_t payload = 0;
  uint64_t width = 0;
  bool elementRef = false;
};
talos_rt_status
talos_rt_reference_path_watch_target(talos_rt_object_v1 *path,
                                     talos_rt_reference_path_watch &watch);
// Watch token for waits through live references to elements of `container`,
// distinct from container-wide waits so an equal assignment can move it to the
// outdated copy without waking array readers (IEEE 1800-2023 7.10.3, 13.5.2).
uint64_t talos_rt_managed_ref_watch(talos_rt_object_v1 *container);
void talos_rt_transfer_managed_ref_watch(talos_rt_object_v1 *from,
                                         talos_rt_object_v1 *to, bool move);
// Reads `container`'s current epoch and nested-container metadata for
// copy-on-change Preponed snapshotting. Returns false for null, non-container
// objects, or mailbox handles (which keep object identity).
bool talos_rt_container_snapshot_info(talos_rt_object_v1 *container,
                                      uint64_t &epoch,
                                      bool &hasNestedContainers,
                                      bool &isEmpty) noexcept;
talos_rt_managed_word_v1 talos_rt_sampled_managed_root_at(
    const talos_rt_context *context, uint64_t snapshotBitOffset) noexcept;
talos_rt_managed_word_v1 talos_rt_sampled_string_root(
    const talos_rt_context *context,
    uint64_t canonicalBitOffset) noexcept;
void talos_rt_enumerate_design_managed_roots(talos_rt_context *context,
                                             ManagedRootVisit visit,
                                             void *visitorEnvironment) noexcept;
talos_rt_status talos_rt_validate_string(talos_rt_context *context,
                                         talos_rt_string_v1 string) noexcept;
talos_rt_status talos_rt_class_bitstream_export_bytecode(
    talos_rt_context *context, uint32_t function, uint32_t site,
    const void *input_value, const void *input_unknown,
    uint64_t input_plane_size, uint64_t input_bit_width,
    uint32_t input_four_state, void *out_value, void *out_unknown,
    uint64_t output_plane_size, uint64_t output_bit_width,
    uint32_t output_four_state, uint32_t observe, uint32_t *out_matched,
    uint64_t *out_watch);

class ManagedExecutionScope {
public:
  explicit ManagedExecutionScope(talos_rt_context *context)
      : status(context
                   ? talos_rt_managed_execution_enter(context, &lane, &entered)
                   : TALOS_RT_OK) {}
  ManagedExecutionScope(const ManagedExecutionScope &) = delete;
  ManagedExecutionScope &operator=(const ManagedExecutionScope &) = delete;
  ~ManagedExecutionScope() { talos_rt_managed_execution_leave(lane, entered); }

  talos_rt_status getStatus() const { return status; }
  talos_rt_gc_lane_v1 *getLane() const { return lane; }

private:
  talos_rt_gc_lane_v1 *lane = nullptr;
  bool entered = false;
  talos_rt_status status = TALOS_RT_OK;
};

struct SchedulerRunHold {
  explicit SchedulerRunHold(talos_rt_context *context) {
    SchedulerRunHold *&slot = armedManagedRunHold();
    if (slot || !context->managedHeap)
      return;
    heap = context->managedHeap;
    duties = kArmed;
    slot = this;
  }
  SchedulerRunHold(const SchedulerRunHold &) = delete;
  SchedulerRunHold &operator=(const SchedulerRunHold &) = delete;
  ~SchedulerRunHold() {
    if (!duties)
      return;
    // A run that suspended writers ends out of line; an armed run, as one
    // that holds only its lane, tests nothing more.
    if (__builtin_expect(duties & kSuspendsWriters, 0)) {
      release();
      return;
    }
    armedManagedRunHold() = nullptr;
    duties = 0;
    if (lane)
      talos_rt_managed_run_hold_release(this);
  }
  /// The run's import at a step while the planes are apart and some running
  /// writers are not suspended (importNativeStatePlanesBeneathRunUnlocked):
  /// they wait beneath the run and store nothing until it returns, so it
  /// suspends them until the run ends, then imports. False if it suspended
  /// none or the import fails.
  bool importSuspendingWriters(talos_rt_context *context);

  ManagedHeap *heap = nullptr;
  /// The lane the run's first scope entered, if any.
  talos_rt_gc_lane_v1 *lane = nullptr;
  /// kArmed: this is the thread's outermost run (nested runs hold no lane).
  /// kSuspendsWriters: the run suspended the running writers. One byte, so
  /// a run that holds neither tests it once at its end.
  enum : uint8_t { kArmed = 1, kSuspendsWriters = 2 };
  uint8_t duties = 0;

private:
  void release();
};

/// While user code runs (VPI callbacks, observer evaluators), the run holds
/// no lane: a lane it holds between scopes is left, and the run is disarmed
/// so scopes inside the callback enter and leave the lane themselves instead
/// of handing it back. The lane is then as it was before runs held lanes.
class ManagedRunHoldPause {
public:
  ManagedRunHoldPause() : run(armedManagedRunHold()) {
    if (!run)
      return;
    if (run->lane)
      talos_rt_managed_run_hold_pause(run);
    armedManagedRunHold() = nullptr;
  }
  ManagedRunHoldPause(const ManagedRunHoldPause &) = delete;
  ManagedRunHoldPause &operator=(const ManagedRunHoldPause &) = delete;
  ~ManagedRunHoldPause() {
    if (run)
      armedManagedRunHold() = run;
  }

private:
  SchedulerRunHold *run;
};

/// At a time-slot boundary, serve a collector another thread requested while
/// the run holds its lane between scopes.
inline void serveManagedRunHold() {
  if (SchedulerRunHold *run = armedManagedRunHold(); run && run->lane)
    talos_rt_managed_run_hold_serve(run);
}

// Serialize a complete external mutation or scheduler fragment across any
// recursively invoked observer callbacks. If a callback destroys its active
// context, final cleanup is deferred until the outermost transaction returns.
class ContextTransaction {
public:
  explicit ContextTransaction(talos_rt_context *requested) {
    if (requested && current != requested)
      enter(requested);
  }
  ContextTransaction(const ContextTransaction &) = delete;
  ContextTransaction &operator=(const ContextTransaction &) = delete;
  ~ContextTransaction() noexcept {
    if (context)
      leave();
  }

private:
  // The owning scope already serializes every nested operation on this
  // context. A callback entering a different context becomes a new owner and
  // restores the previous one when it returns.
  inline static thread_local talos_rt_context *current = nullptr;
  void enter(talos_rt_context *requested);
  void leave() noexcept;
  talos_rt_context *context = nullptr;
  talos_rt_context *previousThreadContext = nullptr;
};

class ContextCallbackUnlock {
public:
  explicit ContextCallbackUnlock(talos_rt_context *context) : context(context) {
    context->mutex.unlock();
  }
  ContextCallbackUnlock(const ContextCallbackUnlock &) = delete;
  ContextCallbackUnlock &operator=(const ContextCallbackUnlock &) = delete;
  ~ContextCallbackUnlock() { context->mutex.lock(); }

private:
  // Paused before the mutex is released and resumed after it is retaken.
  ManagedRunHoldPause pause;
  talos_rt_context *context;
};

void setLastErrorUnlocked(talos_rt_context *context, std::string message);
/// Latch a nonterminating simulation error while the context mutex is held.
/// The scheduler continues running, but orderly shutdown reports failure.
void latchSchedulerErrorUnlocked(talos_rt_context *context) noexcept;
/// Begin the Final phase (IEEE 1800-2023 9.2.3). A pending termination
/// request is consumed so final procedures run to completion unless they
/// execute $finish themselves.
void enterFinalPhaseUnlocked(talos_rt_context *context) noexcept;
void setLastError(talos_rt_context *context, std::string message);
/// A complete source diagnostic, including location and severity.
void setLastDiagnostic(talos_rt_context *context, std::string message);
void talos_rt_report_signal_diagnostics_unlocked(talos_rt_context *context);
void talos_rt_release_native_schedule_plan(talos_rt_context *context) noexcept;
void talos_rt_release_eval_nba_queues(talos_rt_context *context) noexcept;
/// Before a context is freed: process instances still tracing their frames'
/// managed fields for it (instances a host keeps) forget it, so destroying
/// them later does not touch the freed context.
void talos_rt_detach_managed_frame_roots_unlocked(
    talos_rt_context *context) noexcept;
void talos_rt_aot_external_write_unlocked(talos_rt_context *context);
talos_rt_status
talos_rt_aot_prepare_vpi_mutation_unlocked(talos_rt_context *context);
void talos_rt_aot_observation_demand_changed_unlocked(talos_rt_context *context,
                                                      bool active);
/// Every update that waits in a queue gets its number here, whatever it
/// assigns or triggers.
class UpdateOrder {
public:
  enum class Target {
    Variable, ///< A module variable, which generated code can assign as well.
    Watched,  ///< The same, and a VPI client watches it.
    Other, ///< A class property, an element, an automatic variable, an event.
  };
  /// Asked before an update of `region` in `delay` time units is numbered.
  /// Takes over what generated code has captured in this time step, unless
  /// nobody can see the order of the two (orderGeneratedNBAsUnlocked).
  static talos_rt_status ask(talos_rt_context *context, uint32_t region,
                             uint64_t delay, Target target, UpdateOrder &order);
  /// Whether the runtime holds all earlier assignments of the variable.
  bool isAsked() const { return asked; }
  UpdateNumber next(talos_rt_context *context) const;
  /// For an update that generated code has nothing to be ordered with: of
  /// another region than NBA, or in a plan without nonblocking assignments.
  static UpdateNumber withoutCaptures(talos_rt_context *context);

private:
  bool asked = false, immediate = false;
};

// A VPI application can run from now while the simulation runs: it has
// registered a callback or a system task or function. The generated writers
// are counted from now (nativeRangeSync), or, while the generated schedule
// runs, from its next step: a context import, the only import that may reach
// the model through VPI (IEEE 1800-2023 35.5.3, lrm-2023.txt:64303-64308;
// H.9.5, lrm-2023.txt:82890-82895), registers from beneath the generated
// writer that calls it, which no bracket counts. Call it before the
// registered routine can run; only the first call has an effect.
void talos_rt_vpi_applications_may_run_unlocked(
    talos_rt_context *context) noexcept;
// Physical overlap includes aliased storage. The lists belong to one watched
// root and let removal release exactly the routes registration acquired.
talos_rt_status
talos_rt_observe_writers_unlocked(talos_rt_context *context, uint64_t offset,
                                  uint64_t width, bool resolvedNet,
                                  std::vector<uint32_t> &roots,
                                  std::vector<uint32_t> &actors);
void talos_rt_unobserve_writers_unlocked(talos_rt_context *context,
                                         bool resolvedNet,
                                         std::vector<uint32_t> &roots,
                                         std::vector<uint32_t> &actors);
talos_rt_status talos_rt_bind_observed_net_writer_unlocked(
    talos_rt_context *context, uint32_t slot, ScheduledProcess &scheduled,
    const talos_rt_process_instance_v1 &owner);

void talos_rt_aot_external_write_range_unlocked(talos_rt_context *context,
                                                uint64_t bitOffset,
                                                uint64_t bitWidth,
                                                bool persistent);
void talos_rt_aot_external_write_handle_unlocked(talos_rt_context *context,
                                                 uint64_t stableID,
                                                 uint64_t bitOffset,
                                                 uint64_t bitWidth,
                                                 bool persistent);
bool talos_rt_aot_external_deposit_unlocked(talos_rt_context *context,
                                            uint64_t stableID,
                                            uint64_t bitOffset,
                                            uint64_t bitWidth);
void talos_rt_aot_release_range_unlocked(talos_rt_context *context,
                                         uint64_t bitOffset, uint64_t bitWidth);

void talos_rt_retain_controls_unlocked(talos_rt_context *context,
                                       const std::vector<uint64_t> &controls);
void talos_rt_release_control_unlocked(talos_rt_context *context,
                                       uint64_t control);
void talos_rt_release_controls_unlocked(talos_rt_context *context,
                                        const std::vector<uint64_t> &controls);

// `root` marks one of the program's initial procedures (IEEE 1800-2023 24.3).
void talos_rt_program_register_unlocked(talos_rt_context *context,
                                        uint64_t logicalProcess,
                                        uint64_t programOwner,
                                        bool root = false);
void talos_rt_program_complete_unlocked(talos_rt_context *context,
                                        uint64_t logicalProcess,
                                        uint64_t programOwner);
void talos_rt_program_seal_unlocked(talos_rt_context *context);
/// Kills the remaining threads of every program whose initial procedures have
/// all ended (IEEE 1800-2023 24.3). Call without the context lock, after the
/// activation that ended the last of them.
talos_rt_status talos_rt_end_programs(talos_rt_context *context);
inline talos_rt_status talos_rt_end_programs_if_any(talos_rt_context *context) {
  return context->programsEnded.load(std::memory_order_relaxed)
             ? talos_rt_end_programs(context)
             : TALOS_RT_OK;
}

/// Whether some bit of the condition of an `iff` wait is a known one now.
bool talos_rt_iff_condition_true_unlocked(const talos_rt_context *context,
                                          const SignalWaitLatch &latch);
/// Records that logical process `logical` waits for the clocking block event of
/// a clocking event that has occurred.
void talos_rt_note_block_event_waiter_unlocked(talos_rt_context *context,
                                               uint64_t logical);
/// Whether that clocking block event is still to come in this time step.
bool talos_rt_block_event_ahead_unlocked(const talos_rt_context *context,
                                         uint64_t logical);
/// The Observed region of this time step passed, or the time step ended: the
/// clocking block events have occurred, and suspended processes missed them.
void talos_rt_drop_suspended_observed_wakes_unlocked(talos_rt_context *context);
inline void
talos_rt_observed_region_passed_unlocked(talos_rt_context *context) {
  ++context->observedRegionEpoch;
  if (!context->suspendedObservedWaiters.empty()) [[unlikely]]
    talos_rt_drop_suspended_observed_wakes_unlocked(context);
}
/// Whether the wait that ends as `scheduled` resumes has failed: the events of
/// a wait_order occurred out of order, or the process was suspended across the
/// end of a clocking block event wait. Clears it.
template <typename Scheduled> bool takeWaitFailure(Scheduled &scheduled) {
  bool failed = scheduled.waitOrderFailed &&
                (scheduled.suspendKind == TALOS_RT_SUSPEND_DELAY ||
                 (scheduled.suspendKind == TALOS_RT_SUSPEND_EVENT_ORDER &&
                  scheduled.waitOrderReady));
  if (scheduled.suspendKind == TALOS_RT_SUSPEND_DELAY)
    scheduled.waitOrderFailed = false;
  return failed;
}
/// suspend() suspends a process that may wait for a clocking block event. One
/// that has been woken but has not run yet waits again (IEEE 1800-2023 9.7).
void talos_rt_note_suspended_process_unlocked(talos_rt_context *context,
                                              ScheduledProcess &process);
void talos_rt_note_suspended_design_task_unlocked(talos_rt_context *context,
                                                  ScheduledDesignTask &task);
/// Resensitizes a process resumed while WAITING (IEEE 1800-2023 9.7): events
/// that occurred while it was suspended are forgotten, while the process of a
/// wait statement tests its condition, a delay keeps its deadline, and a
/// clocking block event that is still to come in this time step resumes it
/// (14.10).
void talos_rt_resensitize_process_unlocked(talos_rt_context *context,
                                           ScheduledProcess &process);
void talos_rt_resensitize_design_task_unlocked(talos_rt_context *context,
                                               ScheduledDesignTask &task);
/// The same for a computed wait, whose expressions it evaluates: this may start
/// and end processes, or run process control. An event expression's value now
/// is the one the next change is compared with, and the condition of a wait
/// statement resumes the process if it is true now. False after an error.
bool talos_rt_resensitize_native_computed_wait_unlocked(
    talos_rt_context *context, uint64_t token);
bool talos_rt_resensitize_design_computed_wait_unlocked(
    talos_rt_context *context, uint64_t taskID);

/// Drops finished-process links from which no live process descends.
void talos_rt_prune_finished_process_parents_unlocked(
    talos_rt_context *context);

inline __attribute__((always_inline)) SAIFExecutionScope::SAIFExecutionScope(
    talos_rt_context *context, uint64_t logical,
    const talos_rt_fragment_action_v1 *result)
    : result(result) {
  if (context && context->saif) {
    talos_rt_saif_enter_logical_unlocked(context, logical);
    this->context = context;
  }
}
inline __attribute__((always_inline)) SAIFExecutionScope::SAIFExecutionScope(
    talos_rt_context *context, const std::shared_ptr<const SAIFCause> &cause,
    CauseFallback fallback) {
  if (context && context->saif) {
    talos_rt_saif_enter_cause_unlocked(context, cause, fallback);
    this->context = context;
  }
}
inline
    __attribute__((always_inline)) SAIFExecutionScope::~SAIFExecutionScope() {
  if (context)
    talos_rt_saif_leave_unlocked(context, result);
}

// A join_none branch may finish, or be killed by a disable that does not reach
// its children, while processes spawned beneath it remain live. They stay its
// children: wait fork in an ancestor waits only for its own immediate children
// (IEEE 1800-2023 9.6.1). Remember the terminated branch's parent so disable
// fork and kill() in an ancestor, and kill() of the FINISHED or KILLED branch
// itself, still reach them as descendants (9.6.3, 9.7). The caller has
// already cleared the branch's parent mark.
inline void talos_rt_record_terminated_parent_unlocked(
    talos_rt_context *context, uint64_t terminated, uint64_t parent) {
  if (context->saif)
    talos_rt_saif_complete_unlocked(context, terminated);
  auto &links = context->finishedProcessParents;
  if (links.size() >= context->finishedProcessParentsPruneSize) {
    talos_rt_prune_finished_process_parents_unlocked(context);
    // The prune scanned every link and scheduled process. Record at least as
    // many links again before the next one so retirement stays amortized O(1)
    // however many processes are alive.
    size_t scanned = context->scheduledProcesses.size() +
                     context->scheduledDesignTasks.size();
    context->finishedProcessParentsPruneSize =
        links.size() + std::max({size_t{64}, links.size(), scanned});
  }
  links[terminated] = parent;
}

/// Records the parent of a naturally finishing process that spawned children.
inline void talos_rt_retire_process_parent_unlocked(talos_rt_context *context,
                                                    uint64_t finished,
                                                    uint64_t parent) {
  if (context->saif)
    talos_rt_saif_complete_unlocked(context, finished);
  if (context->logicalProcessParentsWithChildren.erase(finished))
    talos_rt_record_terminated_parent_unlocked(context, finished, parent);
}

/// Returns `root` and every logical process descending from it: live
/// processes and design tasks, the executing activation, and finished
/// processes whose descendants are still alive (IEEE 1800-2023 9.6.3, 9.7).
/// Sets `rootLive` when `root` itself is scheduled or executing. The cost is
/// linear in the scheduled processes and finished links, independent of the
/// tree's size or depth. For a native process that never spawned a child it
/// is a lookup of that process alone.
std::unordered_set<uint64_t>
talos_rt_collect_process_tree_unlocked(talos_rt_context *context, uint64_t root,
                                       bool &rootLive);

talos_rt_status talos_rt_initialize_design_bytecode_image(
    const talos_rt_execution_descriptor_v1 &execution,
    talos::designbytecode::Image &image) noexcept;

DpiScopeHandle *talos_rt_find_dpi_scope(talos_rt_context *context, uint64_t id);
talos_rt_status talos_rt_initialize_dpi_scopes(
    talos_rt_context *context,
    const talos_rt_execution_descriptor_v1 *execution);

// Cold VPI query support. The caller holds the recursive context lock. This
// snapshots only canonical future scheduler calendars, never their heaps,
// mirrors, or deoptimization scratch state.
talos_rt_status
talos_rt_snapshot_future_time_queues_unlocked(const talos_rt_context *context,
                                              std::vector<uint64_t> &times);
bool talos_rt_current_time_queue_pending_unlocked(talos_rt_context *context);
bool talos_rt_design_task_pending_before_read_only_unlocked(
    talos_rt_context *context);

template <typename Callable>
talos_rt_status guarded(talos_rt_context *context,
                        Callable &&callable) noexcept {
  TALOS_RT_TRY { return callable(); }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setLastError(context, "runtime allocation failed");
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    setLastError(context, "unexpected runtime exception");
    return TALOS_RT_IO_ERROR;
  }
}

// Feature-only counterpart to guarded().  Keeping the wrapper itself in the
// feature section prevents a cold callable from leaving a template
// instantiation in the ordinary runtime text.
template <typename Callable>
TALOS_RT_FEATURE_HELPER talos_rt_status talos_rt_feature_guarded(
    talos_rt_context *context, Callable &&callable) noexcept {
  TALOS_RT_TRY { return callable(); }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setLastError(context, "runtime allocation failed");
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    setLastError(context, "unexpected runtime exception");
    return TALOS_RT_IO_ERROR;
  }
}

// The IEEE 1800-2017 21.2.1.7 rendering of one singular integral value inside
// an assignment pattern: the default decimal format of $display (21.2.1),
// unpadded. Shared so a container element reads the same as a struct member.
std::string talos_rt_pattern_integer_text(uint64_t width, bool isSigned,
                                          const uint64_t *value,
                                          const uint64_t *unknown);

// The same for a real value: the default %f of $display (21.2.1.1).
std::string talos_rt_pattern_real_text(double value);

talos_rt_status makeBuffer(std::string_view source, talos_rt_buffer_v1 *output);
bool validBytes(const void *data, uint64_t size);
std::string hostErrorMessage(int error);

// Cancel every not-yet-matured deferred-immediate report owned by one
// logical process. The caller must hold the context mutex.
/// Cancels the reports that processes queued in the outermost block `target`,
/// also those of a block that has ended.
void talos_rt_flush_deferred_immediate_reports_of_scope_unlocked(
    talos_rt_context *context, uint64_t target);
void talos_rt_flush_deferred_immediate_reports_unlocked(
    talos_rt_context *context, uint64_t logicalProcess);
// IEEE 1800-2023 16.4.2: a process resuming from an event control or a wait
// statement reaches a deferred assertion flush point. Resuming from a delay,
// a fork join, or a built-in blocking method does not. Nor does a run of a
// process that only tests the condition of its wait statement (9.4.3): it calls
// talos_rt_v1_deferred_flush if the wait has ended.
// `currentWait` finds the record of the wait, only while a report is pending.
template <typename CurrentWait>
inline void talos_rt_flush_deferred_reports_at_resume(
    talos_rt_context *context, uint64_t logicalProcess, uint32_t suspendKind,
    CurrentWait &&currentWait) {
  switch (suspendKind) {
  case TALOS_RT_SUSPEND_CHANGE:
  case TALOS_RT_SUSPEND_EDGE:
    if (!context->deferredImmediateProcessReports.empty()) {
      const talos_rt_wait_record_v1 *wait = currentWait();
      if (wait && (wait->flags & TALOS_RT_WAIT_CONDITION))
        return;
    }
    break;
  case TALOS_RT_SUSPEND_EVENT:
  case TALOS_RT_SUSPEND_EVENT_ORDER:
  case TALOS_RT_SUSPEND_CHILDREN:
  case TALOS_RT_SUSPEND_OBSERVER:
    break;
  default:
    return;
  }
  talos_rt_flush_deferred_immediate_reports_unlocked(context, logicalProcess);
}
inline bool
talos_rt_generated_deferred_reports_pending(const talos_rt_context *context) {
  return context->generatedDeferredReports != 0;
}
inline bool
talos_rt_covergroup_strobes_pending_unlocked(const talos_rt_context *context) {
  return context && context->exactEvents &&
         context->exactEvents->pendingStrobeCount != 0;
}
// Whether the runtime has to run the end of this time step, for strobed samples
// that are due, or enter the next one, for the waits on their coverage
// (talos_rt_context::coverageStep).
inline bool
talos_rt_covergroup_strobe_work_unlocked(const talos_rt_context *context) {
  return talos_rt_covergroup_strobes_pending_unlocked(context) ||
         (context && context->coverageStep != UINT64_MAX);
}
// IEEE 1800-2023 4.4.2.9: whether a publication comes from a sample that the
// Postponed region took (19.3, strobe). No earlier region of the time step may
// get an event from it, so only the processes of the Postponed region see it.
inline bool
talos_rt_publishes_strobed_coverage(const talos_rt_context &context,
                                    uint64_t token) {
  return token == context.coverageWatchToken &&
         context.activeExecRegion == TALOS_RT_REGION_POSTPONED;
}
bool talos_rt_cancel_deferred_immediate_assertion_unlocked(
    talos_rt_context *context, uint64_t assertion, uint64_t logicalProcess = 0);

talos_rt_status writeUnlocked(talos_rt_context *context, uint32_t descriptor,
                              const void *data, uint64_t size,
                              uint64_t *outWritten);

// Fully validate immutable bytecode metadata without executing or mutating a
// process frame. Missing continuations are tier-unavailable; malformed
// programs are invalid bytecode.
talos_rt_status
talos_rt_validate_bytecode_program(const talos_rt_bytecode_v1 &program,
                                   uint32_t continuation) noexcept;
bool talos_rt_validate_computed_wait_record(
    const talos_rt_execution_descriptor_v1 *execution,
    const talos_rt_computed_wait_record_v1 *wait, uint64_t available);

// Design-wide bytecode helpers shared by process construction/dispatch.
// Standalone descriptors receive full validation; context-bound dispatch
// reuses the image validated when that context was created.
talos_rt_status talos_rt_validate_design_bytecode(
    const talos_rt_design_bytecode_entry_v1 &entry, talos_rt_context *context,
    uint64_t *outScratchSize, uint64_t *outScratchAlignment) noexcept;
talos_rt_status talos_rt_execute_design_bytecode(
    const talos_rt_design_bytecode_entry_v1 &entry, talos_rt_context *context,
    void *frame, uint64_t frameSize, uint64_t scratchOffset,
    uint64_t scratchSize, uint32_t continuation, uint64_t instructionLimit,
    talos_rt_fragment_action_v1 *outAction) noexcept;
talos_rt_status talos_rt_execute_design_observer(
    const talos_rt_execution_descriptor_v1 &execution,
    talos_rt_context *context, uint32_t function,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    uint64_t *value, uint64_t *unknown, uint32_t limbCount) noexcept;
talos_rt_status talos_rt_execute_design_export(
    const talos_rt_execution_descriptor_v1 &execution,
    const talos_rt_export_descriptor_v1 &descriptor, talos_rt_context *context,
    const talos_rt_import_input_v1 *inputs, uint32_t inputCount,
    talos_rt_import_output_v1 *outputs, uint32_t outputCount) noexcept;
talos_rt_status talos_rt_execute_design_export_task(
    const talos_rt_execution_descriptor_v1 &execution,
    const talos_rt_export_descriptor_v1 &descriptor, talos_rt_context *context,
    const talos_rt_import_input_v1 *inputs, uint32_t inputCount,
    talos_rt_import_output_v1 *outputs, uint32_t outputCount,
    const uint8_t *directions, const int64_t *const *aggregatePlans,
    const uint64_t *aggregatePlanWords) noexcept;
/// IEEE 1800-2023 35.9, 9.6.2: ends what a disable targeted of a process whose
/// import call, parked when the disable ran, has returned: the process resumes
/// after its own disabled block or task, or ends with one it inherited.
/// `activation` is the outermost disabled control of the process, which is
/// scheduled again and not running.
talos_rt_status talos_rt_disable_import_caller(talos_rt_context *context,
                                               uint64_t activation);
talos_rt_status talos_rt_run_dpi_export_task_logical(talos_rt_context *context,
                                                     uint64_t logical) noexcept;
talos_rt_status
talos_rt_initialize_design_state(talos_rt_context *context) noexcept;

// Replaces the bits of a read of driver slots [stateOffset, stateOffset +
// width) that belong to mirror drivers (TALOS_RT_DB_DRIVER_MIRRORS_NET) with
// the net bits they drive: native drives leave those slots stale.
talos_rt_status talos_rt_overlay_mirror_driver_read(talos_rt_context *context,
                                                    uint64_t stateOffset,
                                                    uint64_t width,
                                                    uint64_t *value,
                                                    uint64_t *unknown) noexcept;
talos_rt_status talos_rt_resolve_design_drivers(talos_rt_context *context,
                                                uint64_t begin,
                                                uint64_t end) noexcept;
talos_rt_status talos_rt_design_net_is_connected(talos_rt_context *context,
                                                 uint64_t begin, uint64_t end,
                                                 bool *outConnected) noexcept;
talos_rt_status talos_rt_run_one_design_task(
    talos_rt_context *context, uint32_t maximumRegion, uint32_t maximumRank,
    uint64_t maximumInsertionSequence, bool *outProgress,
    bool stopBeforeExecution = false) noexcept;
// IEEE 1800-2023 4.5, 9.4.2.4, 14.10: once a post-Observed resumption is the
// next work to run, nothing else remains before the Reactive region set, so
// every ready post-Observed resumption moves to its Active home together. The
// Inactive and NBA work any of them schedules then follows all of them; those
// not yet ready wait for a later Observed region.
void talos_rt_promote_post_observed_resumptions_unlocked(
    talos_rt_context *context);
// Runs the other ready work of the end of Observed right after the selected
// one, by its logical token, before what that one wakes in Active: every
// clocking block samples and publishes in the same Observed region (IEEE
// 1800-2023 14.13, 4.4.2.5). Returns whether there was any.
bool talos_rt_promote_observed_end_unlocked(talos_rt_context *context,
                                            uint64_t selected);
// The part of enterFinalPhaseUnlocked that concerns design tasks: moves the
// woken cancellers of assertion attempts to the final phase.
void talos_rt_carry_cancellers_to_finals_unlocked(
    talos_rt_context *context) noexcept;
bool talos_rt_promote_observed_end_design_tasks_unlocked(
    talos_rt_context *context, uint64_t selected);
enum class PostObservedPromotion { Stale, Waiting, Promoted };
PostObservedPromotion
talos_rt_promote_post_observed_design_task_unlocked(talos_rt_context *context,
                                                    uint64_t taskID);
talos_rt_status talos_rt_promote_inactive_design_tasks_unlocked(
    talos_rt_context *context, uint32_t region, bool &promoted);
// Runs one task up to its next wait inside the statement that is executing.
// `restart`: the task may end the simulation instead.
talos_rt_status talos_rt_prime_design_task(talos_rt_context *context,
                                           uint64_t taskID,
                                           bool restart = false) noexcept;
talos_rt_status talos_rt_apply_managed_nba(talos_rt_context *context,
                                           const ScheduledManagedNBA &update);

// Append one already-committed scalar transition while the context mutex is
// held, and latch level/iff observers against the state at this exact
// occurrence. Both native stores and design bytecode use this path.
bool talos_rt_append_signal_event_unlocked(talos_rt_context *context,
                                           uint64_t bitOffset, bool oldValue,
                                           bool oldUnknown, bool newValue,
                                           bool newUnknown);
bool talos_rt_append_signal_event_unlocked(talos_rt_context *context,
                                           uint64_t bitOffset, bool oldValue,
                                           bool oldUnknown, bool newValue,
                                           bool newUnknown,
                                           bool evaluateComputedObservers);
bool talos_rt_publish_signal_occurrence_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    uint32_t edges, uint64_t *outSequence = nullptr);
bool talos_rt_read_signal_bit_unlocked(talos_rt_context *context,
                                       uint64_t stableID, uint64_t bit,
                                       bool &value, bool &unknown,
                                       bool useSnapshot = true);
// Publish one packed transition mask for a committed signal range. The three
// planes retain per-bit edge identity so a batched NBA cannot spuriously wake
// a posedge waiter because another bit in the range had a posedge.
bool talos_rt_publish_signal_transition_batch_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    const uint8_t *changed, const uint8_t *posedge, const uint8_t *negedge,
    uint64_t edgeBitOffset = 0, uint64_t *outSequence = nullptr,
    const uint8_t *oldValue = nullptr, const uint8_t *oldUnknown = nullptr,
    const uint8_t *newValue = nullptr, const uint8_t *newUnknown = nullptr,
    const uint8_t *bitsChanged = nullptr);
bool talos_rt_publish_native_signal_transition_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    const uint8_t *changed, const uint8_t *posedge, const uint8_t *negedge,
    const uint8_t *oldValue, const uint8_t *oldUnknown, const uint8_t *newValue,
    const uint8_t *newUnknown, bool indexedExternalDeposit = false,
    bool establishesOverride = false);
bool talos_rt_read_clock_condition_publication_bit_unlocked(
    const talos_rt_context *context, uint64_t stableID, uint64_t bit,
    bool &value, bool &unknown);
bool talos_rt_register_signal_wait_unlocked(
    talos_rt_context *context, const talos_rt_wait_record_v1 *wait,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions,
    std::unique_ptr<SignalWaitLatch> &latch, uint64_t waiterToken = 0,
    bool designWaiter = false);
// `extraReads` is the waiter's ScheduledProcess or ScheduledDesignTask
// computedExtraReads.
bool talos_rt_register_computed_signal_wait_unlocked(
    talos_rt_context *context, talos_rt_computed_wait_record_v1 *wait,
    uint64_t waiterToken, bool designWaiter,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions,
    std::unique_ptr<SignalWaitLatch> &latch,
    std::vector<std::vector<uint64_t>> &extraReads);
void talos_rt_unregister_signal_wait_unlocked(
    talos_rt_context *context,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions,
    uint64_t waiterToken = 0, bool designWaiter = false);
/// Parks the direct subscriptions of a process that suspends on a delay: they
/// stay in their buckets, and a bucket holding only parked entries leaves the
/// static watched index, so publications treat it as after a removal.
void talos_rt_park_signal_wait_unlocked(
    talos_rt_context *context,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions);
/// Returns parked subscriptions to their buckets' watched index for the
/// process's next identical event control. Does nothing to unparked ones.
void talos_rt_unpark_signal_wait_unlocked(
    talos_rt_context *context,
    std::vector<std::unique_ptr<SignalSubscription>> &subscriptions);
bool talos_rt_notify_managed_waiters_unlocked(talos_rt_context *context,
                                              uint64_t token,
                                              bool urgent = false);
bool talos_rt_notify_observer_event_unlocked(talos_rt_context *context,
                                             uint64_t stableID,
                                             bool beginsState);
/// Evaluates the computed waits that read functional coverage, where `status`
/// tells that a change of it succeeded. Returns `status` or a new error.
talos_rt_status talos_rt_publish_coverage(talos_rt_context *context,
                                          talos_rt_status status);
/// Publishes the token of each watched process whose status() changed since
/// it was last published, and forgets the processes that have ended.
bool talos_rt_publish_process_states_unlocked(talos_rt_context *context);
bool talos_rt_initialize_event_order_wait_unlocked(
    talos_rt_context *context, const talos_rt_wait_record_v1 *wait,
    uint32_t &index, bool &ready, bool &failed);
bool talos_rt_notify_procedural_path_sources_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    const uint8_t *changed, const uint8_t *posedge, const uint8_t *negedge,
    uint64_t edgeBitOffset = 0, const uint8_t *newValue = nullptr,
    const uint8_t *newUnknown = nullptr);
bool talos_rt_notify_procedural_path_source_edges_unlocked(
    talos_rt_context *context, uint64_t stableID, uint64_t bitWidth,
    uint32_t edges);
bool talos_rt_notify_event_order_waiters_unlocked(talos_rt_context *context,
                                                  uint64_t stableID);
bool talos_rt_notify_observer_signal_unlocked(talos_rt_context *context,
                                              uint64_t stableID,
                                              uint64_t width);
bool talos_rt_notify_observer_managed_unlocked(talos_rt_context *context,
                                               uint64_t token);
// Lists a native process under the events and managed watches its observer
// wait depends on (NativeObserverWaiters). False, with the scheduler status
// set, when that fails.
bool talos_rt_index_native_observer_wait_unlocked(
    talos_rt_context *context, ScheduledProcess &process,
    const talos_rt_computed_wait_record_v1 &wait);
bool talos_rt_evaluate_covergroup_managed_clock_events_unlocked(
    talos_rt_context *context, uint64_t token);
bool talos_rt_evaluate_covergroup_event_clock_events_unlocked(
    talos_rt_context *context, uint64_t stableID);
void talos_rt_notify_managed_watch(talos_rt_object_v1 *object,
                                   talos_rt_managed_watch_kind kind,
                                   uint64_t selector, uint64_t size = 0);
void talos_rt_set_container_nested(talos_rt_object_v1 *container,
                                   talos_rt_object_v1 *parent);
// Notifies watches on `container` itself and reports whether its ancestors
// must also be walked for a wait or a sampled property.
// When one element changed, the store keeps its committed planes alive
// until notification returns. A null change means rescan the group.
struct ElementChange {
  uint64_t key;
  const uint8_t *planes;
  uint64_t size;
  const char *text = nullptr;
  uint64_t length = 0;
};
bool talos_rt_read_string_element(talos_rt_object_v1 *container,
                                  const char *text, uint64_t length,
                                  void *value, void *unknown);
bool talos_rt_notify_container_watch(talos_rt_object_v1 *container,
                                     const ElementChange *change = nullptr);
// Makes the mutations of `container` compare its watched elements.
void talos_rt_watch_container_elements(talos_rt_object_v1 *container);
// Wakes the processes that wait for an element of `container` that differs.
bool talos_rt_container_elements_changed_unlocked(talos_rt_context *context,
                                                  talos_rt_object_v1 *container,
                                                  uint64_t identity,
                                                  const ElementChange *change);
// The same after the variable at `signal` got another container.
bool talos_rt_element_container_replaced_unlocked(talos_rt_context *context,
                                                  uint64_t signal);
// Notifies the watches of the property at `field` that `size` bytes changed at
// `offset`, and in its unknown plane `unknownDistance` bytes further on when
// that is nonzero.
void talos_rt_notify_managed_slice(talos_rt_object_v1 *object, uint64_t field,
                                   uint64_t offset, uint64_t size,
                                   uint64_t unknownDistance);
// Evaluates the computed waiters of both tiers that a change reaches, or
// leaves that to the running observer that made it (ObserverPublications).
bool talos_rt_evaluate_computed_waiters_unlocked(talos_rt_context *context,
                                                 uint32_t dependencyKind,
                                                 uint64_t publishedHandle,
                                                 uint64_t publishedWidth);
bool talos_rt_evaluate_design_observers_unlocked(talos_rt_context *context,
                                                 uint32_t dependencyKind,
                                                 uint64_t publishedHandle,
                                                 uint64_t publishedWidth);
namespace talos::runtime {
enum class ComputedWaitRetest;
} // namespace talos::runtime
// IEEE 1800-2023 4.5, 9.4.3: makes, as the waiting design task `taskID` about
// to run, the evaluations its computed wait owes (ComputedWaits.h).
talos_rt_status talos_rt_retest_design_computed_wait_unlocked(
    talos_rt_context *context, uint64_t taskID,
    talos::runtime::ComputedWaitRetest &result);
bool talos_rt_evaluate_design_clock_condition_unlocked(
    talos_rt_context *context, uint64_t taskID, uint64_t codeUnitID,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    uint64_t &value, uint64_t &unknown);
bool talos_rt_evaluate_design_bound_observer_unlocked(
    talos_rt_context *context, uint64_t taskID, uint64_t codeUnitID,
    const talos_rt_computed_capture_v1 *captures, uint32_t captureCount,
    uint64_t *value, uint64_t *unknown, uint32_t limbCapacity);
void talos_rt_erase_automatic_bookkeeping_unlocked(talos_rt_context *context,
                                                   uint32_t automaticID);
void talos_rt_drop_frame_reference_holds_unlocked(
    talos_rt_context *context,
    const talos_rt_context::FrameReferenceHolds &holds);
// Drops a finished design task's ownership of its automatic states (releasing
// those only it held); the caller holds the context mutex.
void talos_rt_release_design_task_states_unlocked(talos_rt_context *context,
                                                  uint64_t taskID);
talos_rt_status talos_rt_native_state_alloc_with_root_offsets(
    talos_rt_context *context, uint64_t bitWidth, const uint8_t *value,
    const uint8_t *unknown, std::vector<uint64_t> bitOffsets,
    uint64_t *outHandle);
talos_rt_status talos_rt_native_state_alloc_managed(talos_rt_context *context,
                                                    talos_rt_object_v1 *value,
                                                    uint64_t *outHandle);
// The fixed state range of a readable storage or net record of any width:
// where talos_rt_v1_design_read reads it. A caller that reads one word at the
// location must refuse a width above 64. The state layout is fixed for
// the run (an implementation invariant), so a VPI handle resolves it once.
talos_rt_status talos_rt_design_state_location(talos_rt_context *context,
                                               talos_rt_design_cursor_v1 cursor,
                                               uint64_t *stateOffset,
                                               uint64_t *width,
                                               bool *fourState);
// Read up to 64 state bits from the authoritative planes, exactly as
// talos_rt_v1_design_read reads a record at that location.
talos_rt_status talos_rt_read_state_word(talos_rt_context *context,
                                         uint64_t stateOffset, uint64_t width,
                                         bool fourState, uint64_t *value,
                                         uint64_t *unknown);
talos_rt_status talos_rt_write_design_string(talos_rt_context *context,
                                             talos_rt_design_cursor_v1 cursor,
                                             uint64_t bitOffset,
                                             talos_rt_string_v1 value);
enum class DesignWritePropagation { Notify, Suppress };
talos_rt_status talos_rt_write_design_value(talos_rt_context *context,
                                            talos_rt_design_cursor_v1 cursor,
                                            const uint64_t *value,
                                            const uint64_t *unknown,
                                            uint64_t bitWidth,
                                            DesignWritePropagation propagation);
// Normalize a flat design-plane range to the stable identity used by native
// waits and publications. The caller holds context->mutex.
uint64_t
talos_rt_canonical_state_handle_unlocked(const talos_rt_context *context,
                                         uint64_t bitOffset,
                                         uint64_t bitWidth) noexcept;
void talos_rt_invalidate_signal_snapshots_unlocked(talos_rt_context *context,
                                                   uint64_t bitOffset,
                                                   uint64_t bitWidth);

talos_rt_status talos_rt_force_design_nets(talos_rt_context *context,
                                           uint64_t begin, uint64_t width,
                                           const uint8_t *value,
                                           const uint8_t *unknown) noexcept;
// IEEE 1800-2023 38.34: whether a native store of design bits
// [storeBegin, storeEnd) must leave `bit` at its held put value. The put holds
// while every driver of its net keeps the value it had at the put. Once one
// changed, the hold ends and the rest of the net outside the store is
// resolved from its drivers again; the store then proceeds. Context lock held.
bool talos_rt_net_deposit_holds_unlocked(talos_rt_context *context,
                                         uint64_t bit, uint64_t storeBegin,
                                         uint64_t storeEnd) noexcept;
// IEEE 1800-2023 38.34 (lrm-2023.txt:73592-73595): put a value on every
// alias of the selected bits and hold it until any driver of the declaration
// changes value. Returns
// TALOS_RT_PERMISSION_DENIED for a net in a switch network, with a delay or
// with charge storage, which this does not model.
talos_rt_status talos_rt_deposit_design_nets(
    talos_rt_context *context, uint64_t begin, uint64_t width, uint64_t offset,
    uint64_t selectedWidth, const uint8_t *value, const uint8_t *unknown,
    DesignWritePropagation propagation =
        DesignWritePropagation::Notify) noexcept;
talos_rt_status talos_rt_validate_net_array_deposit(talos_rt_context *context,
                                                    uint64_t begin,
                                                    uint64_t stride,
                                                    uint64_t elementWidth,
                                                    uint32_t count) noexcept;
// Update the comparison baseline for a suppressed VPI write. Requires the
// context mutex and a coherent canonical state range.
talos_rt_status
talos_rt_vpi_sync_quiet_change_unlocked(talos_rt_context *context,
                                        uint64_t offset, uint64_t width);
talos_rt_status talos_rt_release_design_nets(talos_rt_context *context,
                                             uint64_t begin,
                                             uint64_t width) noexcept;
uint64_t talos_rt_canonical_net_bit_unlocked(const talos_rt_context *context,
                                             uint64_t bit) noexcept;
void talos_rt_claim_override_range_unlocked(
    talos_rt_context *context, uint64_t begin, uint64_t width, bool assign,
    uint64_t owner, std::vector<uint64_t> &retiredOwners);
void talos_rt_release_override_range_unlocked(
    talos_rt_context *context, uint64_t begin, uint64_t width, bool assign,
    std::vector<uint64_t> &retiredOwners);
// IEEE 1800-2023 10.6.2: ends the force of each bit of the range that a
// procedural assign with an evaluator, or a continuous assignment, drives. The
// bit keeps the forced value, as the caller has the assignment evaluated again.
void talos_rt_release_reevaluated_bits_unlocked(talos_rt_context *context,
                                                uint64_t begin, uint64_t width);
bool talos_rt_override_owner_matches_unlocked(const talos_rt_context *context,
                                              uint64_t bit, bool assign,
                                              uint64_t owner);
talos_rt_status
talos_rt_retire_override_owners(talos_rt_context *context,
                                std::vector<uint64_t> retiredOwners);

bool talos_rt_checked_design_record(
    const talos_rt_execution_descriptor_v1 *execution, uint64_t offset,
    const uint8_t *&record, uint32_t &kind) noexcept;

talos_rt_status talos_rt_initialize_design_database(
    const talos_rt_execution_descriptor_v1 *execution,
    DesignDatabaseCache &cache, uint64_t validatedChecksum = 0) noexcept;
talos_rt_status talos_rt_register_design_database(
    const talos_rt_execution_descriptor_v1 *execution,
    const DesignDatabaseCache &cache) noexcept;
void talos_rt_unregister_design_database(
    const talos_rt_execution_descriptor_v1 *execution) noexcept;
talos_rt_status
talos_rt_cached_design_root(const talos_rt_context *context,
                            talos_rt_design_cursor_v1 *outCursor) noexcept;
talos_rt_status
talos_rt_cached_design_parent(const talos_rt_context *context,
                              talos_rt_design_cursor_v1 cursor,
                              talos_rt_design_cursor_v1 *outCursor) noexcept;
talos_rt_status
talos_rt_cached_design_child(const talos_rt_context *context,
                             talos_rt_design_cursor_v1 cursor,
                             talos_rt_design_cursor_v1 *outCursor) noexcept;
talos_rt_status talos_rt_cached_design_child_at(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint64_t index, talos_rt_design_cursor_v1 *outCursor) noexcept;
talos_rt_status
talos_rt_cached_design_sibling(const talos_rt_context *context,
                               talos_rt_design_cursor_v1 cursor,
                               talos_rt_design_cursor_v1 *outCursor) noexcept;
talos_rt_status
talos_rt_cached_design_lookup(const talos_rt_context *context,
                              const uint8_t *name, uint64_t nameSize,
                              talos_rt_design_cursor_v1 *outCursor) noexcept;
talos_rt_status
talos_rt_cached_design_info(const talos_rt_context *context,
                            talos_rt_design_cursor_v1 cursor,
                            talos_rt_design_info_v1 *outInfo) noexcept;
talos_rt_status talos_rt_cached_design_type_info(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    talos_rt_design_type_info_v1 *outInfo) noexcept;
talos_rt_status talos_rt_cached_design_type_child(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint64_t index, talos_rt_design_cursor_v1 *outCursor) noexcept;
talos_rt_status talos_rt_cached_design_semantic_root(
    const talos_rt_context *context, talos_rt_design_cursor_v1 object,
    talos_rt_design_cursor_v1 *outCursor) noexcept;
// Canonical specialization bindings preserve the lexical semantic identity.
talos_rt_status talos_rt_cached_vpi_class_typespec(
    const talos_rt_context *context, uint64_t classID,
    talos_rt_design_cursor_v1 *outCursor) noexcept;
// A virtual-interface value is its physical scope ID; zero denotes null.
talos_rt_status
talos_rt_cached_vpi_scope(const talos_rt_context *context, uint64_t scopeID,
                          talos_rt_design_cursor_v1 *outCursor) noexcept;
std::optional<uint64_t> talos_rt_cached_vpi_coverage_scope(
    const talos_rt_context *context, talos_rt_design_cursor_v1 instance) noexcept;
std::optional<int32_t> talos_rt_cached_vpi_module_time_precision(
    const talos_rt_context *context) noexcept;
talos_rt_status talos_rt_cached_vpi_lexical_instance(
    const talos_rt_context *context, talos_rt_design_cursor_v1 declaration,
    talos_rt_design_cursor_v1 &instance, uint32_t &kind) noexcept;
// A named-event array leaf selects a private storage cell without creating
// another public VPI identity. The offset is in bits relative to storage.
struct VPIEventCellBinding {
  talos_rt_design_cursor_v1 storage{};
  uint64_t bitOffset = 0;
};
talos_rt_status
talos_rt_cached_vpi_event_array_cell(const talos_rt_context *context,
                                     talos_rt_design_cursor_v1 event,
                                     VPIEventCellBinding *outBinding) noexcept;

// Stable source identities used by explicit frame events. Cursor provenance is
// returned separately because call-as-statement aliases share a public kind
// with expression occurrences. No native code passes packed image-table
// references.
// Immutable automatic declaration inventory. A successful lookup never
// implies that any activation has initialized or bound executable storage.
struct VPIFrameLocalBinding {
  uint64_t id = 0;
  talos_rt_design_cursor_v1 declaration{};
  uint64_t lexicalCodeUnitID = 0;
  talos_rt_design_cursor_v1 scope{};
  uint32_t ordinal = 0;
};
talos_rt_status
talos_rt_cached_vpi_frame_local(const talos_rt_context *context, uint64_t id,
                                VPIFrameLocalBinding *outBinding) noexcept;
talos_rt_status talos_rt_cached_vpi_frame_locals(
    const talos_rt_context *context, uint64_t lexicalCodeUnitID,
    talos_rt_design_cursor_v1 scope,
    std::vector<VPIFrameLocalBinding> &outBindings) noexcept;

talos_rt_status
talos_rt_cached_vpi_initializer(const talos_rt_context *context,
                                uint64_t codeUnitID,
                                talos_rt_design_cursor_v1 *outSource) noexcept;

// A system task or function call site. userTaskSlot is the dense slot of a
// user-defined system task call (IEEE 1800-2023 36.9.1), else UINT32_MAX.
struct VPISystemCallSite {
  talos_rt_design_cursor_v1 cursor;
  bool isStatement;
  uint32_t userTaskSlot;
};
std::optional<uint32_t> talos_rt_vpi_user_task_slot_count(
    const talos_rt_execution_descriptor_v1 &execution) noexcept;
talos_rt_status talos_rt_cached_vpi_system_call_sites(
    const talos_rt_context *context,
    std::vector<VPISystemCallSite> &sites) noexcept;
talos_rt_status talos_rt_cached_vpi_call(const talos_rt_context *context,
                                         uint64_t callID,
                                         talos_rt_design_cursor_v1 *outCursor,
                                         uint64_t *outOwnerCodeUnitID,
                                         bool *outIsStatement) noexcept;
talos_rt_status
talos_rt_cached_vpi_statement(const talos_rt_context *context,
                              uint64_t statementID,
                              talos_rt_design_cursor_v1 *outCursor,
                              uint64_t *outOwnerCodeUnitID) noexcept;
// Resolve the executable call transport independently of the public source
// callable kind. A mapped DPI task has a Function transport and Task scope.
talos_rt_status
talos_rt_cached_vpi_code_unit_transport(const talos_rt_context *context,
                                        uint64_t codeUnitID,
                                        bool *outIsTask) noexcept;
talos_rt_status
talos_rt_cached_vpi_code_unit_scope(const talos_rt_context *context,
                                    uint64_t codeUnitID,
                                    talos_rt_design_cursor_v1 *outCursor,
                                    uint64_t *outLexicalCodeUnitID) noexcept;
talos_rt_status
talos_rt_cached_code_unit_name(const talos_rt_context *context,
                               uint64_t codeUnitID, const uint8_t **outData,
                               uint64_t *outSize) noexcept;
talos_rt_status
talos_rt_cached_vpi_call_target(const talos_rt_context *context,
                                uint64_t callID,
                                uint64_t calleeCodeUnitID) noexcept;
// Resolve the exact net and its retained nettype resolution function.
talos_rt_status talos_rt_cached_vpi_net_resolution(
    const talos_rt_context *context, uint64_t netID,
    talos_rt_design_cursor_v1 *outNet,
    talos_rt_design_cursor_v1 *outFunction) noexcept;
talos_rt_status
talos_rt_cached_vpi_resolution_target(const talos_rt_context *context,
                                      uint64_t netID,
                                      uint64_t calleeCodeUnitID) noexcept;
// OriginKind: 0 code-unit scope, 1 call, 2 scoped statement, 3 resolution net.
talos_rt_status talos_rt_cached_vpi_frame_origin(
    const talos_rt_context *context, uint32_t originKind, uint64_t originID,
    talos_rt_design_cursor_v1 *outCursor, bool *outIsStatement) noexcept;

// Remove activations belonging to a returned, disabled, or killed scope.
// Scheduler callers hold the context mutex; this helper is also safe to call
// recursively from ordinary execution. A zero target depth removes the root.
// Scoped provenance for C-to-SystemVerilog dispatch. These runtime-only
// boundaries do not themselves create an observable activation.
talos_rt_status
talos_rt_vpi_export_begin(talos_rt_context *context,
                          const talos_rt_export_descriptor_v1 *descriptor,
                          uint64_t *outToken);
// IEEE 1800-2023 38.36.3: a simulation run-time error ($error, $fatal; 20.10)
// delivers cbError callbacks, during which vpi_chk_error reports `message`.
// Cold; returns at once without registered cbError callbacks.
void talos_rt_vpi_run_time_error(talos_rt_context *context,
                                 const char *message) noexcept;
// IEEE 1800-2023 38.36.3 feature callbacks: cbStartOfReset at the start of
// $reset (D.8), before the executable runs again; cbEnterInteractive and
// cbExitInteractive around $stop, which ends a batch simulation instead of
// entering an interactive mode. Cold; only with VPI state.
void talos_rt_vpi_reset_starting(talos_rt_context *context) noexcept;
void talos_rt_vpi_stop_requested(talos_rt_context *context) noexcept;
inline constexpr uint32_t kIndexedStaticSignalObjects = UINT32_C(1) << 20;
// An indexed id the index never reached has no bucket at all. Namespace
// scope, so a lookup tests no initialization guard.
inline const std::vector<talos_rt_context::StaticSignalBucketPage>
    kNoStaticSignalBucketPages;
/// The static-object bucket pages of (kind, id), or null when the object has
/// no index (not static or beyond the indexed ids); then the bucket map
/// answers. An indexed object's pages are every bucket it has that holds an
/// entry not parked (talos_rt_park_signal_wait_unlocked).
inline const std::vector<talos_rt_context::StaticSignalBucketPage> *
talos_rt_static_signal_bucket_pages(const talos_rt_context *context,
                                    uint32_t kind, uint32_t id) {
  if (kind != TALOS_RT_STABLE_HANDLE_STATIC ||
      id >= kIndexedStaticSignalObjects)
    return nullptr;
  return id < context->staticSignalBucketPages.size()
             ? &context->staticSignalBucketPages[id]
             : &kNoStaticSignalBucketPages;
}
// Keep the index in step with bucket creation and removal, and with parking.
// Indexing may throw bad_alloc; removal never throws.
void talos_rt_index_static_signal_bucket(
    talos_rt_context *context, const SignalSubscriptionBucketKey &key,
    std::vector<SignalSubscriptionBucketEntry> *bucket);
void talos_rt_unindex_static_signal_bucket(
    talos_rt_context *context, const SignalSubscriptionBucketKey &key) noexcept;

inline constexpr uint8_t kPreponedObserverSlotHook = 1;
inline constexpr uint8_t kVPISignalSlotHook = 2;
inline constexpr uint8_t kPreponedSnapshotSlotHook = 4;
inline constexpr uint8_t kVPINextTimeSlotHook = 8;
// No Preponed work: a generated clock loop looks after each step whether the
// runtime has to run the next one (talos_rt_v1_scheduler_handoff_pending),
// which tests this one bit. Set while a cbSignal callback is registered
// (kVPISignalSlotHook), while a periodic clock or alias is watched by a VPI
// value-change callback (clockHandoff, IEEE 1800-2023 38.36.1), while a VPI
// synchronization point (a synchronization callback or a scheduled put) is due
// at the current time, or while a process has asked for the next step
// (kNextStepSlotHook). refreshHandoffHook keeps it current.
inline constexpr uint8_t kHandoffSlotHook = 16;
// Waits on coverage wake as the next time step begins
// (talos_rt_context::coverageStep).
inline constexpr uint8_t kCoverageSlotHook = 64;
// The bit that changes as the next time step begins, for one step only. A
// generated clock loop does not know who waits for it, so the loop hands that
// step to the runtime. Grouped contiguously with kHandoffSlotHook,
// kTriggeredSlotHook, kCoverageSlotHook and kPendingStrobeHook so the periodic
// handoff check tests them with one immediate bitmask.
inline constexpr uint16_t kNextStepSlotHook = 256;
// The bit that changes as each time step begins
// (talos_rt_context::timeStepBit).
inline constexpr uint16_t kTimeStepSlotHook = 512;

/// Keeps kHandoffSlotHook. A synchronization point made due inside a step
/// comes from a VPI call, which refreshes this; one that falls due as time
/// advances is the loop's runtime deadline
/// (nextPeriodicRuntimeDeadlineUnlocked), where the loop hands back anyway.
inline void refreshHandoffHook(talos_rt_context *context) {
  if ((context->preponedSlotHooks & (kVPISignalSlotHook | kNextStepSlotHook)) ||
      (context->observedWriters && context->observedWriters->clockHandoff) ||
      (context->nextVPISyncCallback &&
       *context->nextVPISyncCallback <= context->schedulerTime))
    context->preponedSlotHooks |= kHandoffSlotHook;
  else
    context->preponedSlotHooks &= ~kHandoffSlotHook;
}

// talos_rt_context::vpiNBACapture.
inline constexpr uint8_t kVPINBACapturePending = 1;
inline constexpr uint8_t kVPINBACaptureFirstCut = 2;
// An NBA event issued after its writers transferred follows staging that the
// coordinator still holds. The NBA region of the runtime then waits until the
// staging commits or the coordinator holds none
// (nextDueNBABarrierRegionUnlocked): the updates of one region take place in
// order and before the processes that they wake (IEEE 1800-2023 4.6(b),
// 10.4.2), so none of them can go ahead of the others.
inline constexpr uint8_t kVPINBACaptureHolding = 4;
// The coordinator's current call runs with a word that yields at no cut
// (COMMIT): the runtime answers its cuts as COMMIT would pass them, only
// selecting the publishing barrier at its NBA cut.
inline constexpr uint8_t kVPINBACaptureNoYield = 8;
// The queue of the runtime has the order of all assignments of this round
// (generatedNBAsOrdered), so that at its NBA cut the coordinator leaves what it
// has captured since to the runtime (IEEE 1800-2023 4.6(b), 10.4.2).
inline constexpr uint8_t kVPINBACaptureOrdered = 16;
// Arms the publishing barrier for a coordinator call that runs now: a live
// yield word that would pass the NBA cut without asking (COMMIT, FIRST_CUT)
// becomes ALLOWED with the flag that passes the cuts it would have passed.
void armCaptureYieldWordUnlocked(talos_rt_context *context);
// Whether updates that the capture is armed for can still be on their way. It
// stays armed to the end of the slot, but a coordinator commits what it staged
// before it returns, unless it yields.
bool vpiNBACaptureHasStagingUnlocked(const talos_rt_context *context);
// Ends the hold: the coordinator's staging committed, or it holds none.
void releaseNBAsHeldBehindGeneratedStagingUnlocked(talos_rt_context *context);
// Whether a wait of the runtime that begins now can miss an update which
// generated code has staged and will commit itself.
inline bool waitMayMissGeneratedNBA(const talos_rt_context *context) {
  return context->nativeSchedulePlan &&
         (context->nativeSchedulePlan->flags &
          TALOS_RT_NATIVE_SCHEDULE_PUBLISHING_NBA) &&
         (context->nativeScheduleRunActive ||
          context->nativeScheduleCoordinatorRunning ||
          context->nativeScheduleCoordinatorYielded);
}
// Makes the commits of the `width` bits at `handle`, if they are in a static
// NBA root, publish to the runtime's waits until the end of the time slot.
void talos_rt_await_nba_root_unlocked(talos_rt_context *context,
                                      uint64_t handle, uint64_t width);
// A process suspends on the direct signal wait `wait`, whether it registers
// the wait or finds it registered.
void talos_rt_signal_wait_begins_unlocked(talos_rt_context *context,
                                          const talos_rt_wait_record_v1 *wait);
// Whether a wait of the runtime needs the publishing barrier in this slot.
inline bool nbaWaitRootsCurrent(const talos_rt_context *context) {
  return !context->nbaWaitRoots.empty() &&
         context->nbaWaitTime == context->schedulerTime;
}
// Reads the planes of the waited roots (talos_rt_context::nbaWaitRoots) before
// a publishing barrier commits. A failure sets the scheduler status.
void snapshotNBAWaitRootsUnlocked(talos_rt_context *context);
// Ends the capture of a time slot (talos_rt_context::vpiNBACapture), with any
// hold. Waits of the runtime in the current slot keep the capture: a later NBA
// round of the slot can still hold updates for them.
void clearVPINBACaptureUnlocked(talos_rt_context *context);
talos_rt_status talos_rt_vpi_enter_time_slot_unlocked(talos_rt_context *);
// talos_rt_context::postponedSlotHooks: something is selected for a value
// change dump whose file is open.
inline constexpr uint8_t kDumpSlotHook = 1;
// talos_rt_context::postponedSlotHooks: a $monitor waits on its arguments.
inline constexpr uint8_t kMonitorSlotHook = TALOS_RT_POSTPONED_HOOK_MONITOR;
// A source route queued work outside the generated periodic NBA barrier.
inline constexpr uint8_t kVPIWriterSlotHook = 4;
// --debug-check-wakeups: every waiter is checked (WakeupCheck.cpp).
inline constexpr uint8_t kWakeupCheckSlotHook = 8;
// End of the current time slot (IEEE 1800-2023 4.4.2.9, 21.2.3): evaluate every
// postponed observer wait and wake the waiters whose observed value changed.
// `triggered` reports whether any woke; they run in the Postponed region.
bool talos_rt_evaluate_postponed_observers_unlocked(talos_rt_context *context,
                                                    bool &triggered);
// A signal a cbSignal callback watches arrived: its callbacks run at the start
// of the current slot, with the timed callbacks (38.36.3 "proceed to a safe
// point").
void talos_rt_vpi_signal_poll_unlocked(talos_rt_context *context) noexcept;
// Whether a watched signal waits for delivery: a closed native clock loop
// hands control back for it (talos_rt_v1_scheduler_handoff_pending).
bool talos_rt_vpi_signals_pending() noexcept;
// $reset could not run the executable again: watched signals get their
// handler back (talos_rt_vpi_reset_starting put the earlier actions back).
void talos_rt_vpi_reset_failed(talos_rt_context *context) noexcept;
/// The scheduler reached the final phase: $stop's cbEnterInteractive and
/// cbExitInteractive run, then a reset vpi_control(vpiReset) requested from
/// an imported task or function runs instead of the final procedures (38.4).
/// Pending says whether either is due.
void talos_rt_vpi_termination_reached(talos_rt_context *context) noexcept;
bool talos_rt_vpi_termination_pending(const talos_rt_context *context) noexcept;
void talos_rt_vpi_interactive_scope_changed(talos_rt_context *context,
                                            const std::string &path) noexcept;
// $reset (D.8) with `value` for $reset_value, entering interactive mode
// after it (a zero stop_value) when `interactive`; on success it does not
// return.
talos_rt_status talos_rt_reset_to_time_zero(talos_rt_context *context,
                                            std::string_view value,
                                            bool interactive);
// $reset_count (D.8): resets that led to this run; whether the last one
// enters interactive mode.
int32_t talos_rt_reset_count() noexcept;
bool talos_rt_reset_interactive() noexcept;
// A descriptor the runtime opens for the design ($fopen, $log, $dumpfile)
// closes when $reset runs the executable again (D.8) or $system starts a
// program, so none accumulates across resets.
inline void talos_rt_close_on_exec(std::FILE *file) noexcept {
#if !defined(_WIN32)
  if (!file)
    return;
  int descriptor = fileno(file);
  int flags = descriptor < 0 ? -1 : fcntl(descriptor, F_GETFD);
  if (flags >= 0)
    (void)fcntl(descriptor, F_SETFD, flags | FD_CLOEXEC);
#else
  (void)file;
#endif
}
talos_rt_status talos_rt_vpi_export_task_enter(talos_rt_context *context,
                                               uint64_t executor);
talos_rt_status talos_rt_vpi_export_end(talos_rt_context *context,
                                        uint64_t token);
talos_rt_status
talos_rt_cached_vpi_export_target(const talos_rt_context *context,
                                  uint64_t codeUnitID, uint64_t scopeID,
                                  bool isTask) noexcept;
talos_rt_status talos_rt_vpi_frame_unwind_process(talos_rt_context *context,
                                                  uint64_t logicalProcess,
                                                  uint64_t depth);
talos_rt_status talos_rt_vpi_pending_call(talos_rt_context *context,
                                          uint64_t *outCallID);
talos_rt_status
talos_rt_vpi_bind_native_callsite(talos_rt_context *context,
                                  talos_rt_process_instance_v1 *callee,
                                  uint64_t callID, uint64_t preparedCallID);
talos_rt_status talos_rt_vpi_activation_callsite(talos_rt_context *context,
                                                 uint64_t *outCallID);
talos_rt_status talos_rt_vpi_frame_depth_process(talos_rt_context *context,
                                                 uint64_t logicalProcess,
                                                 uint64_t *outDepth);

// Returns the immutable source statement for an exact executable code unit,
// or EOF when this image has no retained thread-origin binding.
talos_rt_status talos_rt_cached_vpi_thread_origin(
    const talos_rt_context *context, uint64_t codeUnitID,
    talos_rt_design_cursor_v1 *outStatement) noexcept;
// Returns EOF when the source event uses a mutable cell or has no executable
// binding in this image. A successful lookup may return event identity zero.
talos_rt_status
talos_rt_cached_vpi_event_binding(const talos_rt_context *context,
                                  talos_rt_design_cursor_v1 event,
                                  uint64_t *outEventID) noexcept;

talos_rt_status
talos_rt_cached_vpi_modport_binding(const talos_rt_context *context,
                                    talos_rt_design_cursor_v1 modport,
                                    VPIModportBinding *outBinding) noexcept;
talos_rt_status
talos_rt_cached_vpi_modport(const talos_rt_context *context,
                            talos_rt_design_cursor_v1 scope,
                            const uint8_t *name, uint64_t nameSize,
                            talos_rt_design_cursor_v1 *outCursor) noexcept;
// Return the immutable normalized storage type for a node in a canonical
// mailbox's effective element DAG. Legacy images without bindings return EOF.
// Exact layout ownership stays separate from source object identity. Box
// descriptors are rows in their own validated table, never packed VPI objects.
struct VPIValueLayoutOwner {
  talos::reflection::ValueLayoutOwnerKind kind =
      talos::reflection::ValueLayoutOwnerKind::ReflectedObject;
  uint32_t index = 0;
};
struct VPIBoxTypeBinding {
  VPIValueLayoutOwner layout;
  talos_rt_design_cursor_v1 semantic{};
  talos_rt_design_cursor_v1 physical{};
};
talos_rt_status
talos_rt_cached_vpi_value_layout_owner(const talos_rt_context *context,
                                       talos_rt_design_cursor_v1 owner,
                                       VPIValueLayoutOwner *outOwner) noexcept;
talos_rt_status talos_rt_cached_vpi_value_element_type(
    const talos_rt_context *context, VPIValueLayoutOwner owner,
    talos_rt_design_cursor_v1 semantic,
    talos_rt_design_cursor_v1 *outType) noexcept;
talos_rt_status talos_rt_cached_vpi_value_element_type(
    const talos_rt_context *context, talos_rt_design_cursor_v1 owner,
    talos_rt_design_cursor_v1 semantic,
    talos_rt_design_cursor_v1 *outType) noexcept;
// Validate a runtime element against exact reflected semantic/storage graphs.
// Source signedness and descriptor IDs are independent of physical shape.
talos_rt_status
talos_rt_vpi_element_matches(const talos_rt_context *context,
                             VPIValueLayoutOwner owner,
                             talos_rt_design_cursor_v1 semantic,
                             const talos_rt_element_type_v1 *element);

talos_rt_status
talos_rt_cached_vpi_box_type(const talos_rt_context *context, uint64_t id,
                             VPIBoxTypeBinding *outType) noexcept;

talos_rt_status talos_rt_cached_vpi_mailbox_element_type(
    const talos_rt_context *context, talos_rt_design_cursor_v1 typespec,
    talos_rt_design_cursor_v1 semantic,
    talos_rt_design_cursor_v1 *outType) noexcept;
talos_rt_status
talos_rt_cached_vpi_class_member(const talos_rt_context *context,
                                 talos_rt_design_cursor_v1 member,
                                 VPIClassMemberBinding *outBinding) noexcept;
talos_rt_status talos_rt_cached_vpi_semantic_class_typespec(
    const talos_rt_context *context, talos_rt_design_cursor_v1 semantic,
    talos_rt_design_cursor_v1 *outCursor) noexcept;
talos_rt_status talos_rt_cached_design_semantic_type_info(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    talos_rt_design_semantic_type_info_v1 *outInfo) noexcept;
// Return an integral/real semantic width, including nested packed dimensions
// and enum bases. EOF denotes a semantic kind without a fixed packed width.
talos_rt_status
talos_rt_cached_design_semantic_bit_width(const talos_rt_context *context,
                                          talos_rt_design_cursor_v1 cursor,
                                          uint64_t *outWidth) noexcept;
talos_rt_status talos_rt_cached_design_semantic_type_edge(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint64_t index, talos_rt_design_semantic_type_edge_v1 *outEdge) noexcept;
talos_rt_status talos_rt_cached_design_source(const talos_rt_context *context,
                                              talos_rt_design_cursor_v1 cursor,
                                              const uint8_t **outFile,
                                              uint64_t *outFileSize,
                                              uint32_t *outLine,
                                              uint32_t *outColumn) noexcept;

talos_rt_status talos_rt_cached_design_name(const talos_rt_context *context,
                                            talos_rt_design_cursor_v1 cursor,
                                            const uint8_t **outData,
                                            uint64_t *outSize) noexcept;
talos_rt_status talos_rt_cached_vpi_sequence_scope(
    const talos_rt_context *context, talos_rt_design_cursor_v1 declaration,
    talos_rt_design_cursor_v1 &scope, uint32_t &scopeKind) noexcept;

// Read a narrow bit window from one reflected storage object. This is the
// cold VPI/debugger path and deliberately preserves direct native state
// access without allocating buffers proportional to the containing object.
talos_rt_status talos_rt_read_design_slice(talos_rt_context *context,
                                           talos_rt_design_cursor_v1 cursor,
                                           uint64_t bitOffset,
                                           uint64_t bitWidth, uint64_t *value,
                                           uint64_t *unknown) noexcept;

// Stores `ticks` in the VPI delay cell at state bit `stateBit` (IEEE
// 1800-2023 38.32), a 2-state 64-bit word only vpi_put_delays writes, in the
// runtime's and the generated state planes alike. No process waits on a
// cell, so the store publishes no transition.
talos_rt_status talos_rt_read_delay_cell(talos_rt_context *context,
                                         uint64_t stateBit, uint64_t &ticks);
talos_rt_status talos_rt_write_delay_cell(talos_rt_context *context,
                                          uint64_t stateBit, uint64_t ticks);

// Resolve one reflected storage/net bit to its canonical global-state
// coordinate. Query-only consumers use this instead of confusing a source
// object ID with its independently allocated state offset.
talos_rt_status talos_rt_design_state_offset(const talos_rt_context *context,
                                             talos_rt_design_cursor_v1 cursor,
                                             uint64_t bitOffset,
                                             uint64_t *outStateOffset) noexcept;

talos_rt_status talos_rt_cached_vpi_type(const talos_rt_context *context,
                                         talos_rt_design_cursor_v1 cursor,
                                         uint32_t *outType) noexcept;
bool talos_rt_cached_vpi_physical_assertion_instance(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint32_t sourceKind, talos_rt_design_cursor_v1 &instance,
    uint32_t &instanceKind) noexcept;
talos_rt_status talos_rt_cached_vpi_fixed_property(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint32_t selector, VPIFixedPropertyValue *outValue) noexcept;
// Exact instance context for a shared declaration; EOF for physical records.
talos_rt_status talos_rt_cached_vpi_definition_member_scope(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    talos_rt_design_cursor_v1 *outScope) noexcept;

talos_rt_status
talos_rt_cached_vpi_frozen_value(const talos_rt_context *context,
                                 talos_rt_design_cursor_v1 cursor,
                                 VPIFrozenValue *outValue) noexcept;
talos_rt_status talos_rt_cached_vpi_resolved_net_type(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint64_t bitOffset, uint64_t bitWidth, uint32_t *outType) noexcept;
talos_rt_status talos_rt_cached_vpi_net_delay(
    const talos_rt_context *context, talos_rt_design_cursor_v1 cursor,
    uint64_t bitOffset, uint64_t bitWidth, VPINetDelayValue *outDelay) noexcept;
talos_rt_status talos_rt_cached_vpi_relation_range(
    const talos_rt_context *context, talos_rt_design_cursor_v1 source,
    uint32_t selector, bool iterate, VPIRelationRange *outRange) noexcept;
talos_rt_status talos_rt_cached_vpi_relation_target(
    const talos_rt_context *context, uint64_t relationIndex,
    talos_rt_design_cursor_v1 *outCursor, uint32_t *outType,
    bool *outStatement) noexcept;
talos_rt_status
talos_rt_cached_vpi_relation_index(const talos_rt_context *context,
                                   talos_rt_design_cursor_v1 source,
                                   VPIRelationIndexInfo *outInfo) noexcept;
talos_rt_status talos_rt_cached_vpi_relation_index_dimension(
    const talos_rt_context *context, const VPIRelationIndexInfo &info,
    uint32_t dimension, int64_t *outLeft, int64_t *outRight) noexcept;
talos_rt_status talos_rt_cached_vpi_relation_index_key(
    const talos_rt_context *context, const VPIRelationIndexInfo &info,
    int64_t index, uint32_t *outOrdinal) noexcept;
talos_rt_status talos_rt_cached_vpi_relation_index_ordinal_key(
    const talos_rt_context *context, const VPIRelationIndexInfo &info,
    uint32_t ordinal, int64_t *outIndex) noexcept;
talos_rt_status
talos_rt_cached_vpi_array_member(const talos_rt_context *context,
                                 talos_rt_design_cursor_v1 member,
                                 VPIArrayMemberInfo *outInfo) noexcept;
talos_rt_status talos_rt_cached_vpi_statement_scope(
    const talos_rt_context *context, talos_rt_design_cursor_v1 statement,
    talos_rt_design_cursor_v1 *outScope) noexcept;
talos_rt_status talos_rt_cached_vpi_statement_enclosing_scope(
    const talos_rt_context *context, talos_rt_design_cursor_v1 statement,
    talos_rt_design_cursor_v1 *outScope, bool *outStatement) noexcept;
talos_rt_status talos_rt_cached_vpi_statement_parent(
    const talos_rt_context *context, talos_rt_design_cursor_v1 statement,
    talos_rt_design_cursor_v1 *outParent) noexcept;
talos_rt_status talos_rt_cached_vpi_statement_owner(
    const talos_rt_context *context, talos_rt_design_cursor_v1 statement,
    talos_rt_design_cursor_v1 *outOwner) noexcept;
talos_rt_status
talos_rt_cached_vpi_statement_is_scope(const talos_rt_context *context,
                                       talos_rt_design_cursor_v1 statement,
                                       bool *outIsScope) noexcept;
talos_rt_status
talos_rt_cached_vpi_statement_is_protected(const talos_rt_context *context,
                                           talos_rt_design_cursor_v1 statement,
                                           bool *outIsProtected) noexcept;

// Exact output contribution. Missing binding returns EOF. Selected bit offsets
// are checked against the physical Driver span; UINT64_MAX means no high bank.
struct VPITerminalDriverBinding {
  uint64_t lowStateOffset = 0;
  uint64_t highStateOffset = UINT64_MAX;
};
talos_rt_status
talos_rt_cached_vpi_terminal_driver(const talos_rt_context *,
                                    talos_rt_design_cursor_v1 terminal,
                                    VPITerminalDriverBinding *) noexcept;

#endif // TALOS_RUNTIME_LIB_RUNTIMEINTERNAL_H
