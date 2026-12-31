//===- ManagedHeap.cpp - Precise SystemVerilog class heap ----------------===//

#include "BitRange.h"
#include "ContainerStorageInternal.h"
#include "NativeWriterScope.h"
#include "ProcessPacking.h"
#include "RuntimeInternal.h"
#include "talos/Runtime/DescriptorMap.h"

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <shared_mutex>
#include <unordered_set>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <sys/mman.h>
#endif

struct talos_rt_object_v1 {};

struct talos_rt_random_graph_v1 {
  struct ObjectBinding {
    talos_rt_object_v1 *object = nullptr;
    const talos_rt_class_descriptor_v1 *descriptor = nullptr;
  };

  struct VariableBinding {
    talos_rt_object_v1 *object = nullptr;
    const talos_rt_random_variable_v1 *variable = nullptr;
  };

  talos_rt_context *context = nullptr;
  std::vector<ObjectBinding> objects;
  std::vector<VariableBinding> variables;
};

#if defined(__GNUC__) || defined(__clang__)
#define TALOS_MANAGED_HEAP_NOINLINE __attribute__((noinline))
#elif defined(_MSC_VER)
#define TALOS_MANAGED_HEAP_NOINLINE __declspec(noinline)
#else
#define TALOS_MANAGED_HEAP_NOINLINE
#endif

using talos::runtime::bitRangeDiffers;
using talos::runtime::clearBitRange;
using talos::runtime::copyBitRange;

namespace {

constexpr uint32_t kObjectMagic = UINT32_C(0x4f424a31);
constexpr uint64_t kRootCookie = UINT64_C(0x524f4f545f56315a);
constexpr uint64_t kProviderCookie = UINT64_C(0x50524f565f56315a);
constexpr uint64_t kChunkSize = 2 * 1024 * 1024;
constexpr uint64_t kSpanSize = 64 * 1024;
constexpr uint64_t kSmallObjectAlignment = 64;
constexpr uint64_t kSpansPerChunk = kChunkSize / kSpanSize;
constexpr uint64_t kMinimumCollectionBytes = 32 * 1024 * 1024;
/// With designated collections, pressure that reaches this multiple of the
/// threshold is reclaimed at the next opportunity inside the cycle (an
/// allocation, or under polled collection a poll or a point between
/// activations), so a long activation stays bounded.
constexpr uint64_t kDeferredCollectionFactor = 4;
constexpr uint64_t kMaximumSmallSlot = 32 * 1024;
constexpr unsigned kMinimumSlotShift = 5;
constexpr unsigned kSizeClassCount = 11; // 32 bytes through 32 KiB.
constexpr size_t kEmptyChunkCache = 2;
constexpr uint32_t kRandomVariableFlags = TALOS_RT_RANDOM_VARIABLE_FOUR_STATE |
                                          TALOS_RT_RANDOM_VARIABLE_SIGNED |
                                          TALOS_RT_RANDOM_VARIABLE_RANDC;

static_assert(kSpansPerChunk == 32);

enum class LaneState : uint32_t {
  Inactive,
  Active,
  Parked,
  Collecting,
  Destroying
};

struct Span;
struct LargeAllocation;
struct TraceHandleIndex;

using SampledClass = talos_rt_context::SampledClass;
using SampledObject = talos_rt_context::SampledObject;
using SlotKey = talos_rt_context::SampledSlotKey;

struct ObjectMetadata {
  class ManagedHeap *heap = nullptr;
  void *object = nullptr;
  const talos_rt_class_descriptor_v1 *descriptor = nullptr;
  /// The handle slots of a registered class's layout, or null when the
  /// layout must be walked.
  const TraceHandleIndex *traceHandles = nullptr;
  uint64_t traceBucketMask = UINT64_MAX;
  uint64_t identity = 0;
  // A class already has its extent in the descriptor.
  union {
    uint64_t extent = 0;
    const SampledClass *samplePlan;
  };
  uint64_t objectSize() const {
    return descriptor ? descriptor->instance_size : extent;
  }
  uint64_t allocationSize = 0;
  // The map owns this entry. Rehashing keeps its address stable and only
  // a stop-the-world collection can remove it (8.29).
  std::atomic<SampledObject *> sample{nullptr};
  std::atomic<uint32_t> pins{0};
  std::atomic<uint32_t> nextTicket{0};
  std::atomic<uint32_t> servingTicket{0};
  static constexpr uint8_t kManagedWatchDirect = 1;
  static constexpr uint8_t kManagedWatchNested = 2;
  static constexpr uint8_t kManagedWatchElement = 4;
  static constexpr uint8_t kManagedSampled = 8;
  static constexpr uint8_t kSampledContainer = 16;
  static constexpr uint8_t kManagedOverride = 32;
  static constexpr uint8_t kSampledAncestor = 64;
  std::atomic<bool> allocated{false};
  std::atomic<uint8_t> hasManagedWatch{0};
  uint8_t kind = TALOS_RT_MANAGED_INVALID;
  // The shift of a 64-bit offset fits beside the collector mark.
  uint8_t marked : 1;
  uint8_t traceBucketShift : 7;
  ObjectMetadata() : marked(0), traceBucketShift(0) {}

  // Time of allocation or of the last save. In either case another
  // write in the same time step needs no copy (16.5.1).
  std::atomic<uint64_t> sampleTime{0};

  // Caller has checked the object's extent. A bucket containing a managed
  // word still needs the full layout and referent checks, including for a
  // write overlapping only part of that word.
  bool mayWriteHandle(uint64_t offset, uint64_t size) const {
    if (traceBucketMask == UINT64_MAX || size == 0)
      return true;
    uint64_t last = (offset + size - 1) >> traceBucketShift;
    if (last >= 64)
      return true;
    return (traceBucketMask & (UINT64_MAX << (offset >> traceBucketShift)) &
            (UINT64_MAX >> (63 - last))) != 0;
  }
};

static_assert(sizeof(ObjectMetadata) <= 96,
              "small-object metadata must remain cache friendly");

struct SlotPrefix {
  // A full word on every target keeps the prefix 16 bytes on wasm32 too.
  union {
    ObjectMetadata *metadata;
    uint64_t metadataWord;
  };
  uint32_t magic;
  /// Nonzero once a watch or an override must see the object's property
  /// writes; generated code reads it at TALOS_RT_OBJECT_WRITE_HOOKS_OFFSET.
  uint32_t writeHooks;
};

static_assert(sizeof(SlotPrefix) == 16);
static_assert(offsetof(SlotPrefix, writeHooks) ==
              sizeof(SlotPrefix) + TALOS_RT_OBJECT_WRITE_HOOKS_OFFSET);

SlotPrefix *slotPrefix(void *object) {
  return reinterpret_cast<SlotPrefix *>(static_cast<uint8_t *>(object) -
                                        sizeof(SlotPrefix));
}

struct Span {
  uint8_t *memory = nullptr;
  uint32_t classIndex = UINT32_MAX;
  uint32_t slotSize = 0;
  uint32_t capacity = 0;
  uint32_t bump = 0;
  uint32_t freeHead = UINT32_MAX;
  uint32_t live = 0;
  std::unique_ptr<ObjectMetadata[]> metadata;

  bool assigned() const { return classIndex != UINT32_MAX; }
  bool hasSpace() const { return freeHead != UINT32_MAX || bump < capacity; }
};

// Drop the directory entry before releasing or reassigning its slot metadata.
void releaseSpan(Span &span) noexcept;

/// Allocate the zeroed memory of a chunk, aligned to its spans. It comes from
/// the system, not from the C++ allocator: glibc allocates an aligned block
/// only where its size plus its alignment is free, so with small blocks around
/// it the hole of a freed chunk does not take another chunk, and the process
/// would grow with every collection.
uint8_t *mapChunkMemory() {
#if defined(_WIN32)
  // The system aligns a reservation to 64 KiB.
  static_assert(kSpanSize <= 64 * 1024);
  void *memory = VirtualAlloc(nullptr, kChunkSize, MEM_RESERVE | MEM_COMMIT,
                              PAGE_READWRITE);
  if (!memory)
    talos_rt_out_of_memory();
  return static_cast<uint8_t *>(memory);
#elif defined(__EMSCRIPTEN__)
  void *memory = ::operator new(kChunkSize, std::align_val_t(kSpanSize));
  std::memset(memory, 0, kChunkSize);
  return static_cast<uint8_t *>(memory);
#else
  constexpr uint64_t mappedSize = kChunkSize + kSpanSize;
  void *mapping = mmap(nullptr, mappedSize, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (mapping == MAP_FAILED)
    talos_rt_out_of_memory();
  auto *begin = static_cast<uint8_t *>(mapping);
  uint64_t before = -reinterpret_cast<uintptr_t>(begin) & (kSpanSize - 1);
  if (before != 0)
    munmap(begin, before);
  munmap(begin + before + kChunkSize, kSpanSize - before);
  return begin + before;
#endif
}

void unmapChunkMemory(uint8_t *memory) noexcept {
#if defined(_WIN32)
  VirtualFree(memory, 0, MEM_RELEASE);
#elif defined(__EMSCRIPTEN__)
  ::operator delete(memory, std::align_val_t(kSpanSize));
#else
  munmap(memory, kChunkSize);
#endif
}

struct Chunk {
  uint8_t *memory = nullptr;
  std::array<Span, kSpansPerChunk> spans;

  Chunk() {
    memory = mapChunkMemory();
    for (size_t index = 0; index != spans.size(); ++index)
      spans[index].memory = memory + index * kSpanSize;
  }

  ~Chunk() {
    for (Span &span : spans)
      releaseSpan(span);
    unmapChunkMemory(memory);
  }

  bool empty() const {
    for (const Span &span : spans)
      if (span.live != 0)
        return false;
    return true;
  }
};

struct LargeAllocation {
  uint8_t *storage = nullptr;
  uint64_t alignment = 16;
  ObjectMetadata metadata;

  explicit LargeAllocation(uint64_t allocationSize, uint64_t alignment)
      : alignment(std::max<uint64_t>(alignment, 16)) {
    storage = static_cast<uint8_t *>(
        ::operator new(allocationSize, std::align_val_t(this->alignment)));
    std::memset(storage, 0, allocationSize);
  }

  ~LargeAllocation() {
    ::operator delete(storage, std::align_val_t(alignment));
  }
};

uint64_t roundUp(uint64_t value, uint64_t alignment) {
  return (value + alignment - 1) & ~(alignment - 1);
}

bool validPowerOfTwo(uint64_t value) {
  return value != 0 && (value & (value - 1)) == 0;
}

unsigned sizeClassFor(uint64_t size, uint32_t &classSize) {
  classSize = 1u << kMinimumSlotShift;
  unsigned index = 0;
  while (classSize < size && index + 1 < kSizeClassCount) {
    classSize <<= 1;
    ++index;
  }
  return index;
}

// A small object is in one naturally aligned span of power-of-two slots.
struct MetadataRange {
  ManagedHeap *heap = nullptr;
  ObjectMetadata *slots = nullptr;
  unsigned shift = 0;

  ObjectMetadata *slot(uintptr_t address) const {
    return shift ? slots + ((address & (kSpanSize - 1)) >> shift) : slots;
  }
};

std::shared_mutex metadataRegistryMutex;
std::unordered_map<uintptr_t, MetadataRange> registeredSpans;
std::unordered_map<const talos_rt_object_v1 *, ObjectMetadata *> largeObjects;
// Changes when cached metadata storage can disappear. Reusing a slot in a
// live span keeps its metadata, with a fresh allocation bit and exact address.
// Reclaiming an unreachable object (IEEE 1800-2023 8.29) must invalidate
// its cached lookup.
std::atomic<uint64_t> metadataEpoch{1};

void releaseSpan(Span &span) noexcept {
  if (!span.metadata)
    return;
  {
    std::unique_lock<std::shared_mutex> lock(metadataRegistryMutex);
    registeredSpans.erase(reinterpret_cast<uintptr_t>(span.memory));
    metadataEpoch.fetch_add(1, std::memory_order_release);
  }
  span.metadata.reset();
  span.classIndex = UINT32_MAX;
  span.slotSize = span.capacity = span.bump = span.live = 0;
  span.freeHead = UINT32_MAX;
}

void unregisterLargeObject(const talos_rt_object_v1 *object) {
  std::unique_lock<std::shared_mutex> lock(metadataRegistryMutex);
  largeObjects.erase(object);
  metadataEpoch.fetch_add(1, std::memory_order_release);
}

ObjectMetadata *liveSlot(ObjectMetadata *metadata,
                         const talos_rt_object_v1 *object) {
  // Unallocated slots are visible in the directory before their first use.
  // The allocation bit publishes the initialized metadata, including its
  // exact payload address. Never dereference a supplied candidate handle.
  return metadata && metadata->allocated.load(std::memory_order_acquire) &&
                 metadata->object == object
             ? metadata
             : nullptr;
}

// Caller holds the directory lock. A foreign candidate can coincide with a
// live address, so reject its heap before inspecting mutable object state.
ObjectMetadata *registeredObject(const talos_rt_object_v1 *object,
                                 const ManagedHeap *expected,
                                 MetadataRange *location = nullptr) {
  uintptr_t address = reinterpret_cast<uintptr_t>(object);
  auto span = registeredSpans.find(address & ~uintptr_t(kSpanSize - 1));
  if (span != registeredSpans.end()) {
    if (expected && span->second.heap != expected)
      return nullptr;
    if (location)
      *location = span->second;
    return liveSlot(span->second.slot(address), object);
  }
  auto large = largeObjects.find(object);
  if (large == largeObjects.end() ||
      (expected && large->second->heap != expected))
    return nullptr;
  if (location)
    *location = {large->second->heap, large->second, 0};
  return liveSlot(large->second, object);
}

struct CachedMetadataRange {
  MetadataRange range;
  uintptr_t address;
  uint64_t epoch;
};

thread_local CachedMetadataRange metadataCache[32]{};

// The directory lookup behind metadataFor's cache, kept out of line so the
// cached path needs no stack frame.
TALOS_MANAGED_HEAP_NOINLINE ObjectMetadata *
lookupMetadata(const talos_rt_object_v1 *object, const ManagedHeap *expected,
               CachedMetadataRange &entry, uint64_t epoch,
               const ManagedHeap *heldHeap) {
  uintptr_t address = reinterpret_cast<uintptr_t>(object);
  uintptr_t base = address & ~uintptr_t(kSpanSize - 1);
  std::shared_lock<std::shared_mutex> lock(metadataRegistryMutex);
  MetadataRange range;
  ObjectMetadata *metadata = registeredObject(object, expected, &range);
  if (range.heap && range.heap == heldHeap)
    entry = {range, range.shift ? base : address, epoch};
  return metadata;
}

inline ObjectMetadata *metadataFor(const talos_rt_object_v1 *object,
                                   const ManagedHeap *expected = nullptr) {
  if (!object)
    return nullptr;
  uintptr_t address = reinterpret_cast<uintptr_t>(object);
  uintptr_t base = address & ~uintptr_t(kSpanSize - 1);
  uintptr_t page = address / kSpanSize;
  auto &entry = metadataCache[(page ^ (page >> 6)) & 31];
  uint64_t epoch = metadataEpoch.load(std::memory_order_acquire);
  // The scheduler's held lane keeps its heap alive until the next safepoint.
  // Pausing for foreign code disarms the hold. Outside it, including public
  // calls from other threads, resolve the handle under the directory lock.
  SchedulerRunHold *run = armedManagedRunHold();
  ManagedHeap *heldHeap = run && run->lane ? run->heap : nullptr;
  if (heldHeap && heldHeap == entry.range.heap && entry.epoch == epoch &&
      entry.address == (entry.range.shift ? base : address)) {
    if (expected && entry.range.heap != expected)
      return nullptr;
    return liveSlot(entry.range.slot(address), object);
  }
  return lookupMetadata(object, expected, entry, epoch, heldHeap);
}

talos_rt_object_v1 *managedWordObject(talos_rt_managed_word_v1 word) noexcept {
  return talos_rt_object_from_managed_word(word);
}

bool validImmediateManagedWord(talos_rt_managed_word_v1 word) noexcept {
  if ((word & UINT64_C(3)) != UINT64_C(1))
    return false;
  uint8_t control = static_cast<uint8_t>(word);
  uint64_t length = (word >> 2) & 7;
  if ((control & UINT8_C(0xe0)) != 0 || length == 0)
    return false;
  uint64_t usedBits = 8 + length * 8;
  return usedBits == 64 || (word >> usedBits) == 0;
}

bool isCandidateSlotKind(talos_rt_managed_slot_kind_v1 kind) noexcept {
  return (kind & TALOS_RT_MANAGED_SLOT_CANDIDATE) != 0;
}

uint32_t candidateSlotMask(talos_rt_managed_slot_kind_v1 kind) noexcept {
  return kind & ~TALOS_RT_MANAGED_SLOT_CANDIDATE;
}

uint32_t managedKindMask(talos_rt_managed_kind_v1 kind) noexcept {
  switch (kind) {
  case TALOS_RT_MANAGED_CLASS:
    return TALOS_RT_MANAGED_ROOT_KIND_CLASS;
  case TALOS_RT_MANAGED_STRING:
    return TALOS_RT_MANAGED_ROOT_KIND_STRING;
  case TALOS_RT_MANAGED_CONTAINER:
    return TALOS_RT_MANAGED_ROOT_KIND_CONTAINER;
  case TALOS_RT_MANAGED_REFERENCE_PATH:
    return TALOS_RT_MANAGED_ROOT_KIND_REFERENCE_PATH;
  default:
    return 0;
  }
}

ObjectMetadata *candidateRootMetadata(ManagedHeap *heap,
                                      talos_rt_managed_word_v1 word,
                                      uint32_t allowedKinds) noexcept {
  if (allowedKinds == 0 ||
      (allowedKinds & ~TALOS_RT_MANAGED_ROOT_KIND_ALL) != 0)
    return nullptr;
  if (validImmediateManagedWord(word))
    return nullptr;
  talos_rt_object_v1 *object = managedWordObject(word);
  if (!object)
    return nullptr;
  // Candidate words are arbitrary source bits. Keep the global registry read
  // lock through every metadata inspection so a foreign heap cannot remove
  // and destroy a coincidentally addressed allocation between lookup and
  // classification. Same-heap objects remain stable after return because the
  // caller is either the owning stop-the-world collector or an active lane.
  std::shared_lock<std::shared_mutex> lock(metadataRegistryMutex);
  ObjectMetadata *metadata = registeredObject(object, heap);
  return metadata && (managedKindMask(metadata->kind) & allowedKinds)
             ? metadata
             : nullptr;
}

class ObjectLock {
public:
  explicit ObjectLock(ObjectMetadata *metadata) : metadata(metadata) {
    ticket = metadata->nextTicket.fetch_add(1, std::memory_order_relaxed);
    while (metadata->servingTicket.load(std::memory_order_acquire) != ticket)
      std::this_thread::yield();
  }

  ~ObjectLock() {
    metadata->servingTicket.store(ticket + 1, std::memory_order_release);
  }

private:
  ObjectMetadata *metadata;
  uint32_t ticket = 0;
};

bool checkedRange(uint64_t offset, uint64_t size, uint64_t extent) {
  return offset <= extent && size <= extent - offset;
}

bool rangesOverlap(uint64_t leftOffset, uint64_t leftSize, uint64_t rightOffset,
                   uint64_t rightSize) {
  return leftOffset < rightOffset + rightSize &&
         rightOffset < leftOffset + leftSize;
}

// Descriptor keys have a fixed width. Radix ordering followed by a merge
// keeps duplicate and interval checks linear even for unordered metadata.
template <typename T, typename Key>
void orderDescriptorRecords(std::vector<T> &records, Key key) {
  if (records.size() < 2)
    return;
  uint64_t varyingBits = 0;
  uint64_t first = key(records.front());
  for (const T &record : records)
    varyingBits |= key(record) ^ first;
  if (!varyingBits)
    return;
  std::vector<T> scratch(records.size());
  for (unsigned shift = 0; shift != 64; shift += 8) {
    if (((varyingBits >> shift) & 255) == 0)
      continue;
    std::array<size_t, 256> positions{};
    for (const T &record : records)
      ++positions[(key(record) >> shift) & 255];
    size_t position = 0;
    for (size_t &count : positions) {
      size_t next = position + count;
      count = position;
      position = next;
    }
    for (T &record : records) {
      size_t bucket = (key(record) >> shift) & 255;
      scratch[positions[bucket]++] = std::move(record);
    }
    records.swap(scratch);
  }
}

class TraceLayoutValidation {
public:
  bool validate(const talos_rt_trace_layout_v1 *layout,
                uint64_t containingSize) {
    if (!layout || layout->size > containingSize)
      return false;
    auto known = states.find(layout);
    if (known != states.end())
      return known->second.complete;
    struct Frame {
      const talos_rt_trace_layout_v1 *layout;
      uint64_t entry = 0;
    };
    std::vector<Frame> stack;
    auto enter = [&](const talos_rt_trace_layout_v1 *child) {
      if (child->version != TALOS_RT_VERSION || child->reserved != 0 ||
          !validPowerOfTwo(child->alignment) || child->alignment > 16 ||
          (child->entry_count == 0) != (child->entries == nullptr))
        return false;
      additions.push_back(child);
      states.emplace(child, State{});
      stack.push_back({child});
      return true;
    };
    if (!enter(layout))
      return false;
    while (!stack.empty()) {
      Frame &frame = stack.back();
      State &state = states.at(frame.layout);
      if (frame.entry == frame.layout->entry_count) {
        state.complete = true;
        stack.pop_back();
        continue;
      }
      const auto &entry = frame.layout->entries[frame.entry];
      if (entry.count == 0 || (entry.count > 1 && entry.stride == 0))
        return false;
      uint64_t elementSize = sizeof(talos_rt_managed_word_v1);
      uint64_t alignment = alignof(talos_rt_managed_word_v1);
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
        if (!entry.child_layout ||
            entry.slot_kind != TALOS_RT_MANAGED_SLOT_INVALID)
          return false;
        elementSize = entry.child_layout->size;
        alignment = entry.child_layout->alignment;
      } else {
        bool candidate = isCandidateSlotKind(entry.slot_kind);
        uint32_t mask = candidateSlotMask(entry.slot_kind);
        if ((entry.kind != TALOS_RT_TRACE_STRONG &&
             entry.kind != TALOS_RT_TRACE_WEAK) ||
            entry.child_layout ||
            (candidate
                 ? entry.kind != TALOS_RT_TRACE_STRONG || mask == 0 ||
                       (mask & ~TALOS_RT_MANAGED_ROOT_KIND_ALL) != 0
                 : entry.slot_kind < TALOS_RT_MANAGED_SLOT_CLASS ||
                       entry.slot_kind > TALOS_RT_MANAGED_SLOT_SEMAPHORE ||
                       (entry.kind == TALOS_RT_TRACE_WEAK &&
                        entry.slot_kind != TALOS_RT_MANAGED_SLOT_CLASS &&
                        entry.slot_kind !=
                            TALOS_RT_MANAGED_SLOT_REFERENCE_PATH)))
          return false;
      }
      // Validate embedded alignment before taking a remainder: malformed
      // child metadata may contain zero, independently of its parent.
      if (!validPowerOfTwo(alignment) || alignment > 16 ||
          entry.offset % alignment != 0 ||
          (entry.count > 1 && entry.stride % alignment != 0) ||
          entry.count - 1 >
              (UINT64_MAX - entry.offset) / std::max<uint64_t>(entry.stride, 1))
        return false;
      uint64_t last = entry.offset + (entry.count - 1) * entry.stride;
      if (!checkedRange(last, elementSize, frame.layout->size))
        return false;
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
        auto child = states.find(entry.child_layout);
        if (child == states.end()) {
          if (!enter(entry.child_layout))
            return false;
          continue;
        }
        if (!child->second.complete)
          return false;
        state.hasHandles |= child->second.hasHandles;
        state.hasWeakHandles |= child->second.hasWeakHandles;
      } else {
        state.hasHandles = true;
        state.hasWeakHandles |= entry.kind == TALOS_RT_TRACE_WEAK;
      }
      ++frame.entry;
    }
    return true;
  }

  bool hasHandles(const talos_rt_trace_layout_v1 *layout) const {
    return states.at(layout).hasHandles;
  }

  bool hasWeakHandles(const talos_rt_trace_layout_v1 *layout) const {
    return states.at(layout).hasWeakHandles;
  }

  void commit() { additions.clear(); }

  void rollback() {
    for (const auto *layout : additions)
      states.erase(layout);
    additions.clear();
  }

private:
  struct State {
    bool complete = false;
    bool hasHandles = false;
    bool hasWeakHandles = false;
  };
  std::unordered_map<const talos_rt_trace_layout_v1 *, State> states;
  std::vector<const talos_rt_trace_layout_v1 *> additions;
};

bool layoutHasStrongHandleAt(
    const talos_rt_trace_layout_v1 *layout, uint64_t baseOffset,
    uint64_t wantedOffset,
    talos_rt_managed_slot_kind_v1 wantedKind = TALOS_RT_MANAGED_SLOT_INVALID) {
  if (!layout)
    return false;
  for (uint64_t index = 0; index != layout->entry_count; ++index) {
    const talos_rt_trace_entry_v1 &entry = layout->entries[index];
    for (uint64_t item = 0; item != entry.count; ++item) {
      uint64_t offset = baseOffset + entry.offset + item * entry.stride;
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
        if (layoutHasStrongHandleAt(entry.child_layout, offset, wantedOffset,
                                    wantedKind))
          return true;
      } else if (entry.kind == TALOS_RT_TRACE_STRONG &&
                 offset == wantedOffset &&
                 (wantedKind == TALOS_RT_MANAGED_SLOT_INVALID ||
                  entry.slot_kind == wantedKind)) {
        return true;
      }
    }
  }
  return false;
}

struct TraceHandle {
  uint64_t offset = 0;
  talos_rt_trace_kind kind = 0;
  talos_rt_managed_slot_kind_v1 slotKind = 0;

  bool operator==(const TraceHandle &other) const {
    return offset == other.offset && kind == other.kind &&
           slotKind == other.slotKind;
  }
};

struct TraceHandleIndex {
  talos::runtime::DescriptorMap<TraceHandle> slots;
  uint64_t offset = 0;

  size_t size() const { return slots.size(); }
  bool empty() const { return slots.empty(); }
  TraceHandle first() const {
    const TraceHandle *first = slots.lowerBound(uint64_t{0} - offset);
    TraceHandle handle = *(first ? first : slots.first());
    handle.offset += offset;
    return handle;
  }
  std::optional<TraceHandle> find(uint64_t key) const {
    const TraceHandle *handle = slots.find(key - offset);
    if (!handle)
      return std::nullopt;
    TraceHandle result = *handle;
    result.offset += offset;
    return result;
  }
  /// The first slot at or after `key`, if any.
  std::optional<TraceHandle> next(uint64_t key) const {
    const TraceHandle *handle = slots.lowerBound(key - offset);
    if (!handle || handle->offset + offset < key)
      return std::nullopt;
    TraceHandle result = *handle;
    result.offset += offset;
    return result;
  }
  bool overlaps(uint64_t key, uint64_t size) const {
    uint64_t begin = key >= sizeof(talos_rt_managed_word_v1) - 1
                         ? key - (sizeof(talos_rt_managed_word_v1) - 1)
                         : 0;
    auto overlaps = [&](const TraceHandle *handle) {
      return handle && rangesOverlap(key, size, handle->offset + offset,
                                     sizeof(talos_rt_managed_word_v1));
    };
    return overlaps(slots.lowerBound(begin - offset)) ||
           overlaps(slots.first());
  }
  template <typename Visit> void forEach(Visit visit) const {
    slots.forEach([&](TraceHandle handle) {
      handle.offset += offset;
      visit(handle);
    });
  }
};

class ClassLayoutValidation {
public:
  const TraceHandleIndex *get(const talos_rt_trace_layout_v1 *layout) {
    if (!layout)
      return &empty;
    auto known = handles.find(layout);
    if (known != handles.end())
      return &known->second;
    if (!validation.validate(layout, layout->size))
      return nullptr;
    struct Frame {
      const talos_rt_trace_layout_v1 *layout;
      uint64_t entry = 0;
    };
    auto store = [&](const talos_rt_trace_layout_v1 *child,
                     TraceHandleIndex result) {
      additions.push_back(child);
      handles.emplace(child, std::move(result));
    };
    std::vector<Frame> stack{{layout}};
    while (!stack.empty()) {
      Frame &frame = stack.back();
      if (!validation.hasHandles(frame.layout)) {
        store(frame.layout, {});
        stack.pop_back();
        continue;
      }
      if (frame.entry != frame.layout->entry_count) {
        const auto &entry = frame.layout->entries[frame.entry++];
        if (entry.kind == TALOS_RT_TRACE_EMBEDDED &&
            validation.hasHandles(entry.child_layout) &&
            handles.find(entry.child_layout) == handles.end())
          stack.push_back({entry.child_layout});
        continue;
      }
      const auto *current = frame.layout;
      // Keep the largest embedded index. Appending direct fields to a base
      // allocates only bounded-width paths, instead of copying every base slot.
      uint64_t sharedEntry = current->entry_count;
      TraceHandleIndex result;
      for (uint64_t index = 0; index != current->entry_count; ++index) {
        const auto &entry = current->entries[index];
        if (entry.kind != TALOS_RT_TRACE_EMBEDDED || entry.count != 1)
          continue;
        const auto &child = handles.at(entry.child_layout);
        if (child.size() <= result.size())
          continue;
        result = child;
        result.offset += entry.offset;
        sharedEntry = index;
      }
      bool valid = true;
      auto insert = [&](TraceHandle handle) {
        if (!valid)
          return;
        if (result.overlaps(handle.offset, sizeof(talos_rt_managed_word_v1))) {
          valid = false;
          return;
        }
        // Unsigned relative keys allow entries on either side of the shared
        // origin. Translation is modular; validation bounds absolute offsets.
        handle.offset -= result.offset;
        result.slots = result.slots.set(handle.offset, handle);
      };
      for (uint64_t index = 0; index != current->entry_count; ++index) {
        if (index == sharedEntry)
          continue;
        const auto &entry = current->entries[index];
        if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
          const auto &child = handles.at(entry.child_layout);
          for (uint64_t item = 0; item != entry.count && valid; ++item) {
            uint64_t offset = entry.offset + item * entry.stride;
            child.forEach([&](TraceHandle handle) {
              handle.offset += offset;
              insert(handle);
            });
          }
        } else {
          for (uint64_t item = 0; item != entry.count && valid; ++item)
            insert({entry.offset + item * entry.stride, entry.kind,
                    entry.slot_kind});
        }
      }
      if (!valid)
        return nullptr;
      store(current, std::move(result));
      stack.pop_back();
    }
    return &handles.at(layout);
  }

  void commit() {
    validation.commit();
    additions.clear();
  }
  void rollback() {
    for (const auto *layout : additions)
      handles.erase(layout);
    additions.clear();
    validation.rollback();
  }

private:
  TraceLayoutValidation validation;
  std::unordered_map<const talos_rt_trace_layout_v1 *, TraceHandleIndex>
      handles;
  std::vector<const talos_rt_trace_layout_v1 *> additions;
  TraceHandleIndex empty;
};

class InterfaceValidation {
public:
  using Requirements = talos::runtime::DescriptorMap<uint64_t>;
  using Bindings =
      talos::runtime::DescriptorMap<const talos_rt_interface_descriptor_v1 *>;
  struct Inventory {
    talos_rt_interface_descriptor_v1 descriptor{};
    Requirements requirements;
    Bindings bindings;
    bool complete = false;
  };
  const Inventory *get(const talos_rt_interface_descriptor_v1 *interface) {
    auto equivalent = [](const auto &left, const auto &right) {
      return left.interface_id == right.interface_id &&
             left.method_signatures == right.method_signatures &&
             left.method_count == right.method_count &&
             left.bases == right.bases && left.base_count == right.base_count;
    };
    auto enter = [&](const talos_rt_interface_descriptor_v1 *current) {
      if (!current || !current->interface_id ||
          (current->method_count == 0) !=
              (current->method_signatures == nullptr) ||
          (current->base_count == 0) != (current->bases == nullptr))
        return false;
      additions.push_back(current->interface_id);
      Inventory inventory;
      inventory.descriptor = *current;
      inventory.bindings =
          inventory.bindings.set(current->interface_id, current);
      for (uint64_t ordinal = 0; ordinal != current->method_count; ++ordinal) {
        uint64_t signature = current->method_signatures[ordinal];
        if (!signature)
          return false;
        inventory.requirements =
            inventory.requirements.set(signature, signature);
      }
      states.emplace(current->interface_id, std::move(inventory));
      return true;
    };
    auto known = states.find(interface->interface_id);
    if (known != states.end())
      return known->second.complete &&
                     equivalent(known->second.descriptor, *interface)
                 ? &known->second
                 : nullptr;
    if (!enter(interface))
      return nullptr;
    struct Frame {
      const talos_rt_interface_descriptor_v1 *interface;
      uint64_t base = 0;
    };
    std::vector<Frame> stack{{interface}};
    while (!stack.empty()) {
      Frame &frame = stack.back();
      Inventory &inventory = states.at(frame.interface->interface_id);
      if (frame.base == frame.interface->base_count) {
        inventory.complete = true;
        stack.pop_back();
        continue;
      }
      const auto *base = frame.interface->bases[frame.base];
      if (!base ||
          (frame.base && frame.interface->bases[frame.base - 1]->interface_id >=
                             base->interface_id))
        return nullptr;
      auto found = states.find(base->interface_id);
      if (found == states.end()) {
        if (!enter(base))
          return nullptr;
        stack.push_back({base});
        continue;
      }
      if (!found->second.complete ||
          !equivalent(found->second.descriptor, *base))
        return nullptr;
      inventory.requirements =
          mergeRequirements(inventory.requirements, found->second.requirements);
      inventory.bindings =
          mergeBindings(inventory.bindings, found->second.bindings);
      ++frame.base;
    }
    return &states.at(interface->interface_id);
  }
  Requirements mergeRequirements(const Requirements &left,
                                 const Requirements &right) {
    return left.merge(right, requirementMerges);
  }
  Bindings mergeBindings(const Bindings &left, const Bindings &right) {
    return left.merge(right, bindingMerges);
  }
  void commit() {
    requirementMerges.commit();
    bindingMerges.commit();
    additions.clear();
  }
  void rollback() {
    requirementMerges.rollback();
    bindingMerges.rollback();
    for (uint64_t id : additions)
      states.erase(id);
    additions.clear();
  }

private:
  Requirements::MergeCache requirementMerges;
  Bindings::MergeCache bindingMerges;
  std::unordered_map<uint64_t, Inventory> states;
  std::vector<uint64_t> additions;
};

class ClassMethodValidation {
public:
  using Methods =
      talos::runtime::DescriptorMap<const talos_rt_method_descriptor_v1 *>;
  struct Inventory {
    Methods slots, signatures;
    talos::runtime::DescriptorMap<const talos_rt_class_descriptor_v1 *>
        ancestors;
    InterfaceValidation::Requirements requirements;
    InterfaceValidation::Bindings interfaces;
    size_t pure = 0, missing = 0;
  };
  const Inventory *
  lookup(const talos_rt_class_descriptor_v1 *descriptor) const {
    auto found = inventories.find(descriptor);
    return found == inventories.end() ? nullptr : &found->second;
  }
  const Inventory *get(const talos_rt_class_descriptor_v1 *descriptor) {
    if (const Inventory *known = lookup(descriptor))
      return known;
    Inventory result;
    if (descriptor->base) {
      const Inventory *base = lookup(descriptor->base);
      if (!base)
        return nullptr;
      result = *base;
    }
    result.ancestors = result.ancestors.set(descriptor->class_id, descriptor);
    constexpr uint32_t validFlags = TALOS_RT_METHOD_TASK | TALOS_RT_METHOD_PURE;
    for (uint64_t index = 0; index != descriptor->method_count; ++index) {
      const auto &method = descriptor->methods[index];
      if (!method.signature_id || method.slot >= UINT32_MAX ||
          (index && descriptor->methods[index - 1].slot >= method.slot) ||
          (method.flags & ~validFlags) != 0 ||
          (!method.native_entry && !method.native_sync_entry &&
           method.bytecode_function == TALOS_RT_METHOD_NO_BYTECODE &&
           !(method.flags & TALOS_RT_METHOD_PURE)))
        return nullptr;
      auto inherited = result.slots.find(method.slot);
      if (inherited) {
        if ((*inherited)->signature_id != method.signature_id ||
            (((*inherited)->flags ^ method.flags) & TALOS_RT_METHOD_TASK))
          return nullptr;
        result.pure -= !!((*inherited)->flags & TALOS_RT_METHOD_PURE);
      }
      result.pure += !!(method.flags & TALOS_RT_METHOD_PURE);
      result.slots = result.slots.set(method.slot, &method);
      const auto *previous = result.signatures.find(method.signature_id);
      if (!previous || (*previous)->slot >= method.slot) {
        result.signatures = result.signatures.set(method.signature_id, &method);
      }
    }
    for (uint64_t index = 0; index != descriptor->interface_count; ++index) {
      const auto &interface = descriptor->interfaces[index];
      if (index && descriptor->interfaces[index - 1].interface_id >=
                       interface.interface_id)
        return nullptr;
      const auto *inventory = interfaceValidation.get(&interface);
      if (!inventory)
        return nullptr;
      result.interfaces = interfaceValidation.mergeBindings(
          result.interfaces, inventory->bindings);
      result.requirements = interfaceValidation.mergeRequirements(
          result.requirements, inventory->requirements);
    }
    result.missing =
        result.requirements.size() -
        result.requirements.countMatches(
            result.signatures, matches,
            [](uint64_t, const auto *implementation) {
              return !(implementation->flags & TALOS_RT_METHOD_PURE);
            });
    if (!(descriptor->flags &
          (TALOS_RT_CLASS_ABSTRACT | TALOS_RT_CLASS_INTERFACE)) &&
        (result.pure || result.missing))
      return nullptr;
    additions.push_back(descriptor);
    return &inventories.emplace(descriptor, std::move(result)).first->second;
  }
  void commit() {
    interfaceValidation.commit();
    matches.commit();
    additions.clear();
  }
  void rollback() {
    matches.rollback();
    interfaceValidation.rollback();
    for (const auto *descriptor : additions)
      inventories.erase(descriptor);
    additions.clear();
  }

private:
  InterfaceValidation interfaceValidation;
  talos::runtime::DescriptorMatchCache matches;
  std::unordered_map<const talos_rt_class_descriptor_v1 *, Inventory>
      inventories;
  std::vector<const talos_rt_class_descriptor_v1 *> additions;
};

using ValidatedClasses =
    std::unordered_map<uint64_t, const talos_rt_class_descriptor_v1 *>;

talos_rt_status validateClassDescriptor(
    const talos_rt_class_descriptor_v1 *descriptor,
    const ValidatedClasses *validated = nullptr,
    std::vector<const talos_rt_class_descriptor_v1 *> *pending = nullptr,
    ClassLayoutValidation *sharedLayouts = nullptr,
    ClassMethodValidation *sharedMethods = nullptr);

bool validateRandomLayout(const talos_rt_class_descriptor_v1 *descriptor,
                          const TraceHandleIndex &handles) {
  const auto *random = descriptor->random_layout;
  if (!random)
    return true;
  if (random->version != TALOS_RT_VERSION || random->reserved != 0 ||
      (random->edge_count == 0) != (random->edges == nullptr) ||
      (random->variable_count == 0) != (random->variables == nullptr) ||
      (random->edge_count == 0 && random->variable_count == 0))
    return false;
  struct Range {
    uint64_t offset = 0;
    uint64_t size = 0;
  };
  struct Mode {
    uint64_t offset = 0;
    uint64_t mask = 0;
  };
  std::vector<Range> ranges;
  std::vector<Mode> modes;
  std::vector<uint64_t> edges;
  for (uint64_t index = 0; index != random->edge_count; ++index) {
    const auto &edge = random->edges[index];
    if (edge.handle_offset % alignof(talos_rt_managed_word_v1) != 0 ||
        edge.mode_offset % alignof(uint64_t) != 0 ||
        !checkedRange(edge.handle_offset, sizeof(talos_rt_managed_word_v1),
                      descriptor->instance_size) ||
        !checkedRange(edge.mode_offset, sizeof(uint64_t),
                      descriptor->instance_size) ||
        !validPowerOfTwo(edge.mode_mask))
      return false;
    edges.push_back(edge.handle_offset);
    modes.push_back({edge.mode_offset, edge.mode_mask});
  }
  orderDescriptorRecords(edges, [](uint64_t offset) { return offset; });
  for (size_t index = 0; index != edges.size(); ++index) {
    if (index != 0 && edges[index - 1] == edges[index])
      return false;
    auto handle = handles.find(edges[index]);
    if (!handle || handle->kind != TALOS_RT_TRACE_STRONG ||
        handle->slotKind != TALOS_RT_MANAGED_SLOT_CLASS)
      return false;
  }
  for (uint64_t index = 0; index != random->variable_count; ++index) {
    const auto &variable = random->variables[index];
    bool isRandC = (variable.flags & TALOS_RT_RANDOM_VARIABLE_RANDC) != 0;
    uint64_t valueSize = (uint64_t(variable.bit_width) + 7) / 8;
    uint64_t storageSize =
        (variable.flags & TALOS_RT_RANDOM_VARIABLE_FOUR_STATE) != 0
            ? valueSize * 2
            : valueSize;
    if (variable.bit_width == 0 ||
        (variable.flags & ~kRandomVariableFlags) != 0 ||
        variable.value_offset < sizeof(void *) ||
        variable.mode_offset < sizeof(void *) ||
        variable.mode_offset % alignof(uint64_t) != 0 ||
        !checkedRange(variable.value_offset, storageSize,
                      descriptor->instance_size) ||
        !checkedRange(variable.mode_offset, sizeof(uint64_t),
                      descriptor->instance_size) ||
        !validPowerOfTwo(variable.mode_mask) ||
        rangesOverlap(variable.value_offset, storageSize, variable.mode_offset,
                      sizeof(uint64_t)) ||
        (isRandC != (variable.randc_key_offset != UINT64_MAX)) ||
        (isRandC != (variable.randc_position_offset != UINT64_MAX)))
      return false;
    ranges.push_back({variable.value_offset, storageSize});
    modes.push_back({variable.mode_offset, variable.mode_mask});
    if (isRandC) {
      if (variable.randc_key_offset < sizeof(void *) ||
          variable.randc_position_offset < sizeof(void *) ||
          variable.randc_key_offset % alignof(uint64_t) != 0 ||
          variable.randc_position_offset % alignof(uint64_t) != 0 ||
          !checkedRange(variable.randc_key_offset, sizeof(uint64_t),
                        descriptor->instance_size) ||
          !checkedRange(variable.randc_position_offset, sizeof(uint64_t),
                        descriptor->instance_size) ||
          rangesOverlap(variable.mode_offset, sizeof(uint64_t),
                        variable.randc_key_offset, sizeof(uint64_t)) ||
          rangesOverlap(variable.mode_offset, sizeof(uint64_t),
                        variable.randc_position_offset, sizeof(uint64_t)))
        return false;
      ranges.push_back({variable.randc_key_offset, sizeof(uint64_t)});
      ranges.push_back({variable.randc_position_offset, sizeof(uint64_t)});
    }
  }
  for (const Range &range : ranges)
    if (handles.overlaps(range.offset, range.size))
      return false;
  orderDescriptorRecords(ranges,
                         [](const Range &range) { return range.offset; });
  for (size_t index = 1; index < ranges.size(); ++index)
    if (ranges[index].offset - ranges[index - 1].offset <
        ranges[index - 1].size)
      return false;
  orderDescriptorRecords(modes, [](const Mode &mode) { return mode.offset; });
  uint64_t modeOffset = UINT64_MAX;
  uint64_t modeMask = 0;
  for (const Mode &mode : modes) {
    if (mode.offset != modeOffset) {
      modeOffset = mode.offset;
      modeMask = 0;
    }
    if ((modeMask & mode.mask) != 0)
      return false;
    modeMask |= mode.mask;
  }
  return true;
}

// Whether `word` may be stored in a handle slot of `slotKind`: null, a
// candidate, an immediate string, or an object of this heap of the slot's
// kind. Admitted referents are appended to `referents` when given.
bool validateHandleWord(talos_rt_managed_slot_kind_v1 slotKind,
                        talos_rt_managed_word_v1 word, ManagedHeap *heap,
                        std::vector<talos_rt_object_v1 *> *referents) {
  if (word == 0)
    return true;
  if (isCandidateSlotKind(slotKind)) {
    if (ObjectMetadata *candidate =
            candidateRootMetadata(heap, word, candidateSlotMask(slotKind));
        candidate && referents)
      referents->push_back(
          static_cast<talos_rt_object_v1 *>(candidate->object));
    return true;
  }
  if (slotKind == TALOS_RT_MANAGED_SLOT_STRING &&
      validImmediateManagedWord(word))
    return true;
  talos_rt_object_v1 *referent = managedWordObject(word);
  ObjectMetadata *referentMetadata = metadataFor(referent);
  talos_rt_managed_kind_v1 expectedKind =
      slotKind == TALOS_RT_MANAGED_SLOT_CLASS
          ? TALOS_RT_MANAGED_CLASS
          : (slotKind == TALOS_RT_MANAGED_SLOT_STRING
                 ? TALOS_RT_MANAGED_STRING
                 : (slotKind == TALOS_RT_MANAGED_SLOT_CONTAINER
                        ? TALOS_RT_MANAGED_CONTAINER
                        : TALOS_RT_MANAGED_REFERENCE_PATH));
  bool builtinSlot = slotKind == TALOS_RT_MANAGED_SLOT_MAILBOX ||
                     slotKind == TALOS_RT_MANAGED_SLOT_SEMAPHORE;
  if (!referentMetadata || referentMetadata->heap != heap)
    return false;
  if (builtinSlot) {
    BuiltinClassKind expected = slotKind == TALOS_RT_MANAGED_SLOT_MAILBOX
                                    ? BuiltinClassKind::Mailbox
                                    : BuiltinClassKind::Semaphore;
    if (talos_rt_builtin_class_kind_unlocked(referent) != expected)
      return false;
  } else if (referentMetadata->kind != expectedKind) {
    return false;
  }
  if (referents)
    referents->push_back(referent);
  return true;
}

bool validateLayoutHandleWrite(
    const talos_rt_trace_layout_v1 *layout, uint64_t baseOffset,
    uint64_t offset, uint64_t size, const uint8_t *data, ManagedHeap *heap,
    std::vector<talos_rt_object_v1 *> *referents = nullptr) {
  if (!layout)
    return true;
  uint64_t end = offset + size;
  for (uint64_t index = 0; index != layout->entry_count; ++index) {
    const talos_rt_trace_entry_v1 &entry = layout->entries[index];
    for (uint64_t item = 0; item != entry.count; ++item) {
      uint64_t fieldOffset = baseOffset + entry.offset + item * entry.stride;
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
        if (!validateLayoutHandleWrite(entry.child_layout, fieldOffset, offset,
                                       size, data, heap, referents))
          return false;
        continue;
      }
      uint64_t fieldEnd = fieldOffset + sizeof(talos_rt_managed_word_v1);
      if (offset >= fieldEnd || fieldOffset >= end)
        continue;
      // Never admit a torn managed pointer, even from a trusted generated
      // aggregate store.
      if (fieldOffset < offset || fieldEnd > end)
        return false;
      talos_rt_managed_word_v1 word = 0;
      std::memcpy(&word, data + fieldOffset - offset, sizeof(word));
      if (!validateHandleWord(entry.slot_kind, word, heap, referents))
        return false;
    }
  }
  return true;
}

// A class write is checked against the class's handle index when it stores one
// managed word: either exactly into a handle slot, or clear of every slot.
bool validateObjectHandleWrite(const ObjectMetadata &metadata, uint64_t offset,
                               uint64_t size, const uint8_t *data) {
  if (!metadata.mayWriteHandle(offset, size))
    return true;
  if (metadata.traceHandles && size == sizeof(talos_rt_managed_word_v1)) {
    if (std::optional<TraceHandle> handle =
            metadata.traceHandles->find(offset)) {
      talos_rt_managed_word_v1 word = 0;
      std::memcpy(&word, data, sizeof(word));
      return validateHandleWord(handle->slotKind, word, metadata.heap, nullptr);
    }
    return !metadata.traceHandles->overlaps(offset, size);
  }
  return validateLayoutHandleWrite(metadata.descriptor->layout, 0, offset, size,
                                   data, metadata.heap);
}

} // namespace

// The runtime ABI makes registered descriptors and their reachable layouts
// immutable. Share validation and trace indexes for the context's lifetime.
struct ManagedClassValidationCache {
  ValidatedClasses classes;
  ClassLayoutValidation layouts;
  ClassMethodValidation methods;
};


struct talos_rt_gc_lane_v1 {
  ManagedHeap *heap = nullptr;
  talos_rt_context *context = nullptr;
  std::atomic<uintptr_t> owner{0};
  std::atomic<LaneState> state{LaneState::Inactive};
  std::atomic<talos_rt_gc_root_v1 *> roots{nullptr};
  std::atomic<talos_rt_gc_root_range_v1 *> rootRanges{nullptr};
  std::atomic<talos_rt_gc_managed_root_v1 *> managedRoots{nullptr};
  std::atomic<talos_rt_gc_managed_root_range_v1 *> managedRootRanges{nullptr};
  std::atomic<ManagedRootProvider *> providers{nullptr};
  /// Open execution scopes (activations and runtime entries) on the owning
  /// thread; only that thread reads or writes it. An active lane with no open
  /// scope is held across a scheduler run between activations, where this
  /// thread holds no unregistered managed value.
  uint32_t scopeDepth = 0;
};

namespace {

struct ThreadAllocationCache {
  ManagedHeap *heap = nullptr;
  uint64_t heapID = 0;
  uint64_t epoch = 0;
  std::array<Span *, kSizeClassCount> spans{};
  struct ValidatedClass {
    const talos_rt_class_descriptor_v1 *descriptor = nullptr;
    const TraceHandleIndex *traceHandles = nullptr;
    uint64_t traceBucketMask = UINT64_MAX;
    uint8_t traceBucketShift = 0;
    const SampledClass *sampled = nullptr;
  };
  std::array<ValidatedClass, 8> validatedDescriptors{};
  uint32_t nextValidatedDescriptor = 0;
};

thread_local std::vector<ThreadAllocationCache> allocationCaches;
thread_local const char laneOwnerToken = 0;
std::atomic<uint64_t> nextHeapID{1};

uintptr_t currentLaneOwnerToken() {
  return reinterpret_cast<uintptr_t>(&laneOwnerToken);
}

std::optional<uint64_t>
acquireMonotonicIdentity(std::atomic<uint64_t> &source) {
  uint64_t current = source.load(std::memory_order_relaxed);
  while (current != 0) {
    uint64_t next =
        current == std::numeric_limits<uint64_t>::max() ? 0 : current + 1;
    if (source.compare_exchange_weak(current, next, std::memory_order_relaxed))
      return current;
  }
  return std::nullopt;
}

uint64_t acquireHeapIdentity() {
  std::optional<uint64_t> identity = acquireMonotonicIdentity(nextHeapID);
  if (!identity)
    talos_rt_out_of_memory();
  return *identity;
}

ThreadAllocationCache &allocationCache(ManagedHeap *heap, uint64_t heapID,
                                       uint64_t epoch) {
  for (ThreadAllocationCache &cache : allocationCaches) {
    if (cache.heap != heap || cache.heapID != heapID)
      continue;
    if (cache.epoch != epoch) {
      cache.epoch = epoch;
      cache.spans.fill(nullptr);
    }
    return cache;
  }
  allocationCaches.push_back({});
  ThreadAllocationCache &cache = allocationCaches.back();
  cache.heap = heap;
  cache.heapID = heapID;
  cache.epoch = epoch;
  return cache;
}

} // namespace

class ManagedHeap {
public:
  explicit ManagedHeap(talos_rt_context *context)
      : context(context), id(acquireHeapIdentity()) {}

  ~ManagedHeap() {
    for (const auto &large : largeAllocations)
      unregisterLargeObject(
          static_cast<const talos_rt_object_v1 *>(large->metadata.object));
    chunks.clear();
    for (talos_rt_gc_lane_v1 *lane : lanes)
      delete lane;
  }

  talos_rt_status createLane(talos_rt_gc_lane_v1 **outLane) {
    if (!outLane)
      return TALOS_RT_INVALID_ARGUMENT;
    *outLane = nullptr;
    auto lane = std::make_unique<talos_rt_gc_lane_v1>();
    lane->heap = this;
    lane->context = context;
    {
      std::lock_guard<std::mutex> worldLock(worldMutex);
      std::lock_guard<std::mutex> laneLock(laneMutex);
      lanes.push_back(lane.get());
    }
    *outLane = lane.release();
    return TALOS_RT_OK;
  }

  talos_rt_status destroyLane(talos_rt_gc_lane_v1 *lane) {
    if (!owns(lane))
      return TALOS_RT_INVALID_ARGUMENT;
    LaneState expected = LaneState::Inactive;
    if (!lane->state.compare_exchange_strong(expected, LaneState::Destroying,
                                             std::memory_order_acq_rel))
      return TALOS_RT_INVALID_LIFECYCLE;
    if (lane->roots.load(std::memory_order_acquire) ||
        lane->rootRanges.load(std::memory_order_acquire) ||
        lane->managedRoots.load(std::memory_order_acquire) ||
        lane->managedRootRanges.load(std::memory_order_acquire) ||
        lane->providers.load(std::memory_order_acquire)) {
      lane->state.store(LaneState::Inactive, std::memory_order_release);
      return TALOS_RT_INVALID_LIFECYCLE;
    }
    {
      std::lock_guard<std::mutex> worldLock(worldMutex);
      std::lock_guard<std::mutex> laneLock(laneMutex);
      auto found = std::find(lanes.begin(), lanes.end(), lane);
      if (found == lanes.end()) {
        lane->state.store(LaneState::Inactive, std::memory_order_release);
        return TALOS_RT_INVALID_ARGUMENT;
      }
      lanes.erase(found);
    }
    delete lane;
    return TALOS_RT_OK;
  }

  talos_rt_status enter(talos_rt_gc_lane_v1 *lane) {
    if (!owns(lane))
      return TALOS_RT_INVALID_ARGUMENT;
    LaneState expected = LaneState::Inactive;
    if (!lane->state.compare_exchange_strong(expected, LaneState::Active,
                                             std::memory_order_seq_cst))
      return TALOS_RT_INVALID_LIFECYCLE;
    lane->owner.store(currentLaneOwnerToken(), std::memory_order_release);
    // The same pairing as leave(): with the Active store and this load
    // sequentially consistent against the collector's request store and its
    // lane-state loads, either the collector sees this lane active (and
    // waits for it to park) or this load sees the request and parks. Weaker
    // orders let both miss each other on targets whose acquire loads may pass
    // earlier stores.
    if (!collectionRequested.load(std::memory_order_seq_cst))
      return TALOS_RT_OK;
    parkForCollection(lane);
    return TALOS_RT_OK;
  }

  talos_rt_status leave(talos_rt_gc_lane_v1 *lane) {
    if (!activeOwner(lane))
      return TALOS_RT_INVALID_LIFECYCLE;
    if (collectionRequested.load(std::memory_order_acquire))
      parkForCollection(lane);
    if (lane->roots.load(std::memory_order_acquire) ||
        lane->rootRanges.load(std::memory_order_acquire) ||
        lane->managedRoots.load(std::memory_order_acquire) ||
        lane->managedRootRanges.load(std::memory_order_acquire) ||
        lane->providers.load(std::memory_order_acquire))
      return TALOS_RT_INVALID_LIFECYCLE;
    // A collector requests the world (collectionRequested, sequentially
    // consistent) and then evaluates lane states under worldMutex until none
    // is active. Publishing this lane's state before reading the request,
    // both sequentially consistent, means either the collector's evaluation
    // sees the lane inactive or this load sees the request; only then can a
    // collector be waiting, and the notification is sent under worldMutex so
    // it cannot fall between the collector's evaluation and its wait. Leaving
    // with no collection requested takes no lock (two-tier B2 Q3).
    lane->owner.store(0, std::memory_order_release);
    lane->state.store(LaneState::Inactive, std::memory_order_seq_cst);
    if (collectionRequested.load(std::memory_order_seq_cst)) {
      {
        std::lock_guard<std::mutex> lock(worldMutex);
      }
      worldCondition.notify_all();
    }
    return TALOS_RT_OK;
  }

  talos_rt_status safepoint(talos_rt_gc_lane_v1 *lane) {
    if (!activeOwner(lane))
      return TALOS_RT_INVALID_LIFECYCLE;
    if (collectionRequested.load(std::memory_order_acquire))
      parkForCollection(lane);
    return TALOS_RT_OK;
  }

  /// Parks `lane`, active and owned by this thread, until a requested
  /// collection finishes. Out of line so that enter, leave and safepoint keep
  /// a small inline body.
  TALOS_MANAGED_HEAP_NOINLINE void
  parkForCollection(talos_rt_gc_lane_v1 *lane) {
    std::unique_lock<std::mutex> lock(worldMutex);
    if (!collectionRequested.load(std::memory_order_acquire))
      return;
    lane->state.store(LaneState::Parked, std::memory_order_release);
    worldCondition.notify_all();
    worldCondition.wait(lock, [&] {
      return !collectionRequested.load(std::memory_order_acquire);
    });
    lane->state.store(LaneState::Active, std::memory_order_release);
  }

  talos_rt_status pushRoot(talos_rt_gc_lane_v1 *lane, talos_rt_gc_root_v1 *root,
                           talos_rt_object_v1 **slot) {
    if (!activeOwner(lane) || !root || !slot || root->cookie != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    root->slot = slot;
    root->previous = lane->roots.load(std::memory_order_relaxed);
    root->cookie = kRootCookie ^ reinterpret_cast<uintptr_t>(lane);
    lane->roots.store(root, std::memory_order_release);
    return TALOS_RT_OK;
  }

  talos_rt_status popRoot(talos_rt_gc_lane_v1 *lane,
                          talos_rt_gc_root_v1 *root) {
    if (!activeOwner(lane) || !root ||
        root->cookie != (kRootCookie ^ reinterpret_cast<uintptr_t>(lane)) ||
        lane->roots.load(std::memory_order_acquire) != root)
      return TALOS_RT_INVALID_LIFECYCLE;
    lane->roots.store(root->previous, std::memory_order_release);
    root->slot = nullptr;
    root->previous = nullptr;
    root->cookie = 0;
    return TALOS_RT_OK;
  }

  talos_rt_status pushRootRange(talos_rt_gc_lane_v1 *lane,
                                talos_rt_gc_root_range_v1 *range,
                                talos_rt_object_v1 **slots, uint64_t count) {
    if (!activeOwner(lane) || !range || (!slots && count != 0) ||
        range->cookie != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    range->slots = slots;
    range->count = count;
    range->previous = lane->rootRanges.load(std::memory_order_relaxed);
    range->cookie = kRootCookie ^ reinterpret_cast<uintptr_t>(lane) ^
                    reinterpret_cast<uintptr_t>(range);
    lane->rootRanges.store(range, std::memory_order_release);
    return TALOS_RT_OK;
  }

  talos_rt_status popRootRange(talos_rt_gc_lane_v1 *lane,
                               talos_rt_gc_root_range_v1 *range) {
    if (!activeOwner(lane) || !range ||
        range->cookie != (kRootCookie ^ reinterpret_cast<uintptr_t>(lane) ^
                          reinterpret_cast<uintptr_t>(range)) ||
        lane->rootRanges.load(std::memory_order_acquire) != range)
      return TALOS_RT_INVALID_LIFECYCLE;
    lane->rootRanges.store(range->previous, std::memory_order_release);
    range->slots = nullptr;
    range->count = 0;
    range->previous = nullptr;
    range->cookie = 0;
    return TALOS_RT_OK;
  }

  bool validManagedRootWord(talos_rt_managed_word_v1 word) const {
    if (word == 0 || validImmediateManagedWord(word))
      return true;
    talos_rt_object_v1 *object = managedWordObject(word);
    return metadataFor(object, this) != nullptr;
  }

  talos_rt_status pushManagedRoot(talos_rt_gc_lane_v1 *lane,
                                  talos_rt_gc_managed_root_v1 *root,
                                  talos_rt_managed_word_v1 *slot) {
    if (!activeOwner(lane) || !root || !slot || root->cookie != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    if (!validManagedRootWord(*slot))
      return TALOS_RT_INVALID_HANDLE;
    root->slot = slot;
    root->previous = lane->managedRoots.load(std::memory_order_relaxed);
    root->cookie = kRootCookie ^ reinterpret_cast<uintptr_t>(lane) ^
                   UINT64_C(0x4d414e41474544);
    lane->managedRoots.store(root, std::memory_order_release);
    return TALOS_RT_OK;
  }

  talos_rt_status popManagedRoot(talos_rt_gc_lane_v1 *lane,
                                 talos_rt_gc_managed_root_v1 *root) {
    if (!activeOwner(lane) || !root ||
        root->cookie != (kRootCookie ^ reinterpret_cast<uintptr_t>(lane) ^
                         UINT64_C(0x4d414e41474544)) ||
        lane->managedRoots.load(std::memory_order_acquire) != root)
      return TALOS_RT_INVALID_LIFECYCLE;
    lane->managedRoots.store(root->previous, std::memory_order_release);
    root->slot = nullptr;
    root->previous = nullptr;
    root->cookie = 0;
    return TALOS_RT_OK;
  }

  talos_rt_status pushManagedRootRange(talos_rt_gc_lane_v1 *lane,
                                       talos_rt_gc_managed_root_range_v1 *range,
                                       talos_rt_managed_word_v1 *slots,
                                       uint64_t count) {
    if (!activeOwner(lane) || !range || (!slots && count != 0) ||
        range->cookie != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    for (uint64_t index = 0; index != count; ++index)
      if (!validManagedRootWord(slots[index]))
        return TALOS_RT_INVALID_HANDLE;
    range->slots = slots;
    range->count = count;
    range->previous = lane->managedRootRanges.load(std::memory_order_relaxed);
    range->cookie = kRootCookie ^ reinterpret_cast<uintptr_t>(lane) ^
                    reinterpret_cast<uintptr_t>(range) ^
                    UINT64_C(0x4d414e41474544);
    lane->managedRootRanges.store(range, std::memory_order_release);
    return TALOS_RT_OK;
  }

  talos_rt_status
  popManagedRootRange(talos_rt_gc_lane_v1 *lane,
                      talos_rt_gc_managed_root_range_v1 *range) {
    if (!activeOwner(lane) || !range ||
        range->cookie !=
            (kRootCookie ^ reinterpret_cast<uintptr_t>(lane) ^
             reinterpret_cast<uintptr_t>(range) ^ UINT64_C(0x4d414e41474544)) ||
        lane->managedRootRanges.load(std::memory_order_acquire) != range)
      return TALOS_RT_INVALID_LIFECYCLE;
    lane->managedRootRanges.store(range->previous, std::memory_order_release);
    range->slots = nullptr;
    range->count = 0;
    range->previous = nullptr;
    range->cookie = 0;
    return TALOS_RT_OK;
  }

  talos_rt_status pushProvider(talos_rt_gc_lane_v1 *lane,
                               ManagedRootProvider *provider,
                               ManagedRootEnumerate enumerate,
                               void *environment) {
    if (!activeOwner(lane) || !provider || !enumerate || provider->previous ||
        provider->cookie != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    provider->enumerate = enumerate;
    provider->environment = environment;
    provider->previous = lane->providers.load(std::memory_order_relaxed);
    provider->cookie = kProviderCookie ^ reinterpret_cast<uintptr_t>(lane);
    lane->providers.store(provider, std::memory_order_release);
    return TALOS_RT_OK;
  }

  talos_rt_status popProvider(talos_rt_gc_lane_v1 *lane,
                              ManagedRootProvider *provider) {
    if (!activeOwner(lane) || !provider ||
        provider->cookie !=
            (kProviderCookie ^ reinterpret_cast<uintptr_t>(lane)) ||
        lane->providers.load(std::memory_order_acquire) != provider)
      return TALOS_RT_INVALID_LIFECYCLE;
    lane->providers.store(provider->previous, std::memory_order_release);
    provider->enumerate = nullptr;
    provider->environment = nullptr;
    provider->previous = nullptr;
    provider->cookie = 0;
    return TALOS_RT_OK;
  }

  talos_rt_status registerStatic(talos_rt_object_v1 **slot, bool activeCaller) {
    if (!slot)
      return TALOS_RT_INVALID_ARGUMENT;
    std::unique_lock<std::mutex> worldLock(worldMutex, std::defer_lock);
    if (!activeCaller)
      worldLock.lock();
    std::lock_guard<std::mutex> rootLock(rootMutex);
    if (std::find(staticRoots.begin(), staticRoots.end(), slot) !=
        staticRoots.end())
      return TALOS_RT_INVALID_LIFECYCLE;
    staticRoots.push_back(slot);
    return TALOS_RT_OK;
  }

  talos_rt_status registerCandidateStatic(talos_rt_managed_word_v1 *slot,
                                          uint32_t allowedKinds,
                                          bool activeCaller) {
    if (!slot || allowedKinds == 0 ||
        (allowedKinds & ~TALOS_RT_MANAGED_ROOT_KIND_ALL) != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    std::unique_lock<std::mutex> worldLock(worldMutex, std::defer_lock);
    if (!activeCaller)
      worldLock.lock();
    std::lock_guard<std::mutex> rootLock(rootMutex);
    if (std::any_of(
            candidateStaticRoots.begin(), candidateStaticRoots.end(),
            [&](const CandidateStaticRoot &root) { return root.slot == slot; }))
      return TALOS_RT_INVALID_LIFECYCLE;
    candidateStaticRoots.push_back({slot, allowedKinds});
    return TALOS_RT_OK;
  }

  talos_rt_status registerDesignCandidate(size_t word, uint32_t allowedKinds,
                                          bool activeCaller) {
    if (allowedKinds == 0 ||
        (allowedKinds & ~TALOS_RT_MANAGED_ROOT_KIND_ALL) != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    std::unique_lock<std::mutex> worldLock(worldMutex, std::defer_lock);
    if (!activeCaller)
      worldLock.lock();
    std::lock_guard<std::mutex> rootLock(rootMutex);
    if (std::any_of(
            designCandidateRoots.begin(), designCandidateRoots.end(),
            [&](const DesignCandidateRoot &root) { return root.word == word; }))
      return TALOS_RT_INVALID_LIFECYCLE;
    designCandidateRoots.push_back({word, allowedKinds});
    return TALOS_RT_OK;
  }

  talos_rt_status unregisterStatic(talos_rt_object_v1 **slot,
                                   bool activeCaller) {
    if (!slot)
      return TALOS_RT_INVALID_ARGUMENT;
    std::unique_lock<std::mutex> worldLock(worldMutex, std::defer_lock);
    if (!activeCaller)
      worldLock.lock();
    std::lock_guard<std::mutex> rootLock(rootMutex);
    auto found = std::find(staticRoots.begin(), staticRoots.end(), slot);
    if (found == staticRoots.end())
      return TALOS_RT_INVALID_ARGUMENT;
    staticRoots.erase(found);
    return TALOS_RT_OK;
  }

  talos_rt_status pin(talos_rt_object_v1 *object, bool activeCaller) {
    // Pins are external roots. Serialize their publication with the
    // stop-the-world snapshot so a successful pin is either visible to the
    // current collection or begins after that collection has completed. An
    // active lane already excludes the collector until its next safepoint and
    // must not acquire worldMutex while the collector may be waiting for it.
    std::unique_lock<std::mutex> worldLock(worldMutex, std::defer_lock);
    if (!activeCaller)
      worldLock.lock();
    ObjectMetadata *metadata = metadataFor(object, this);
    if (!metadata)
      return TALOS_RT_INVALID_HANDLE;
    uint32_t current = metadata->pins.load(std::memory_order_relaxed);
    do {
      if (current == UINT32_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
    } while (!metadata->pins.compare_exchange_weak(current, current + 1,
                                                   std::memory_order_acq_rel));
    return TALOS_RT_OK;
  }

  talos_rt_status unpin(talos_rt_object_v1 *object, bool activeCaller) {
    std::unique_lock<std::mutex> worldLock(worldMutex, std::defer_lock);
    if (!activeCaller)
      worldLock.lock();
    ObjectMetadata *metadata = metadataFor(object, this);
    if (!metadata)
      return TALOS_RT_INVALID_HANDLE;
    uint32_t current = metadata->pins.load(std::memory_order_relaxed);
    do {
      if (current == 0)
        return TALOS_RT_INVALID_LIFECYCLE;
    } while (!metadata->pins.compare_exchange_weak(current, current - 1,
                                                   std::memory_order_acq_rel));
    return TALOS_RT_OK;
  }

  talos_rt_status allocate(talos_rt_gc_lane_v1 *lane,
                           const talos_rt_class_descriptor_v1 *descriptor,
                           talos_rt_object_v1 **outObject) noexcept {
    return guarded(context, [&] {
      if (!descriptor)
        return TALOS_RT_INVALID_ARGUMENT;
      uint64_t currentEpoch = allocatorEpoch.load(std::memory_order_acquire);
      ThreadAllocationCache &validationCache =
          allocationCache(this, id, currentEpoch);
      auto &entries = validationCache.validatedDescriptors;
      auto entry =
          std::find_if(entries.begin(), entries.end(), [&](const auto &item) {
            return item.descriptor == descriptor;
          });
      if (entry == entries.end()) {
        bool registered = false;
        const SampledClass *sampled = nullptr;
        const TraceHandleIndex *traceHandles = nullptr;
        uint64_t traceBucketMask = UINT64_MAX;
        uint8_t traceBucketShift = 0;
        {
          std::lock_guard<TalosContextMutex> lock(context->mutex);
          if (context->managedClassValidation) {
            const auto &classes = context->managedClassValidation->classes;
            auto found = classes.find(descriptor->class_id);
            registered = found != classes.end() && found->second == descriptor;
            if (registered) {
              auto plan = context->sampledClasses.find(descriptor);
              if (plan != context->sampledClasses.end())
                sampled = &plan->second;
              auto *handles = context->managedClassValidation->layouts.get(
                  descriptor->layout);
              if (!handles)
                return TALOS_RT_INVALID_DESIGN;
              // Registration committed this index; it lives as long as the
              // context's validation cache.
              traceHandles = handles;
              uint64_t lastByte = descriptor->instance_size - 1;
              while ((lastByte >> traceBucketShift) >= 64)
                ++traceBucketShift;
              uint64_t bucketSize = uint64_t{1} << traceBucketShift;
              traceBucketMask = 0;
              for (uint64_t bucket = 0;
                   bucket <= (lastByte >> traceBucketShift); ++bucket) {
                uint64_t start = bucket << traceBucketShift;
                if (handles->overlaps(
                        start, std::min(bucketSize,
                                        descriptor->instance_size - start)))
                  traceBucketMask |= uint64_t{1} << bucket;
              }
            }
          }
        }
        if (!registered) {
          talos_rt_status status = talos_rt_v1_class_validate(descriptor);
          if (status != TALOS_RT_OK)
            return status == TALOS_RT_INVALID_DESIGN ? TALOS_RT_INVALID_ARGUMENT
                                                     : status;
        }
        entry = entries.begin() + validationCache.nextValidatedDescriptor;
        *entry = {descriptor, traceHandles, traceBucketMask, traceBucketShift,
                  sampled};
        validationCache.nextValidatedDescriptor =
            (validationCache.nextValidatedDescriptor + 1) %
            validationCache.validatedDescriptors.size();
      }
      if ((descriptor->flags &
           (TALOS_RT_CLASS_ABSTRACT | TALOS_RT_CLASS_INTERFACE)) != 0)
        return TALOS_RT_INVALID_LIFECYCLE;
      return allocateImpl(lane, TALOS_RT_MANAGED_CLASS,
                          descriptor->instance_size,
                          descriptor->instance_alignment, descriptor, outObject,
                          entry->traceHandles, entry->traceBucketMask,
                          entry->traceBucketShift, entry->sampled);
    });
  }

  talos_rt_status allocateManaged(talos_rt_gc_lane_v1 *lane,
                                  talos_rt_managed_kind_v1 kind,
                                  uint64_t extent, uint64_t alignment,
                                  const void *runtimeDescriptor,
                                  talos_rt_object_v1 **outObject) noexcept {
    return guarded(context, [&] {
      if (kind <= TALOS_RT_MANAGED_CLASS ||
          kind > TALOS_RT_MANAGED_REFERENCE_PATH || !runtimeDescriptor ||
          extent < sizeof(void *) || !validPowerOfTwo(alignment) ||
          alignment > UINT32_MAX)
        return TALOS_RT_INVALID_ARGUMENT;
      return allocateImpl(lane, kind, extent, alignment, runtimeDescriptor,
                          outObject);
    });
  }

  TALOS_RT_FEATURE_TEXT talos_rt_status allocateManagedWithoutSafepoint(
      talos_rt_gc_lane_v1 *lane, talos_rt_managed_kind_v1 kind, uint64_t extent,
      uint64_t alignment, const void *runtimeDescriptor,
      talos_rt_object_v1 **outObject) noexcept;

private:
  static uint64_t deferredLimit(uint64_t threshold) {
    return threshold > std::numeric_limits<uint64_t>::max() /
                           kDeferredCollectionFactor
               ? std::numeric_limits<uint64_t>::max()
               : threshold * kDeferredCollectionFactor;
  }

  talos_rt_status allocateImpl(talos_rt_gc_lane_v1 *lane,
                               talos_rt_managed_kind_v1 kind, uint64_t extent,
                               uint64_t alignment,
                               const void *runtimeDescriptor,
                               talos_rt_object_v1 **outObject,
                               const TraceHandleIndex *traceHandles = nullptr,
                               uint64_t traceBucketMask = UINT64_MAX,
                               uint8_t traceBucketShift = 0,
                               const SampledClass *sampled = nullptr) {
    if (!outObject)
      return TALOS_RT_INVALID_ARGUMENT;
    *outObject = nullptr;
    if (!activeOwner(lane))
      return TALOS_RT_INVALID_ARGUMENT;
    uint64_t objectOffset = roundUp(sizeof(SlotPrefix), alignment);
    uint64_t allocationAlignment = std::max<uint64_t>(16, alignment);
    if (extent > std::numeric_limits<uint64_t>::max() - objectOffset ||
        objectOffset + extent >
            std::numeric_limits<uint64_t>::max() - allocationAlignment + 1)
      return TALOS_RT_OUT_OF_RESOURCES;

    // Under polled collection the caller's managed values are registered
    // only at polls, so allocation neither parks nor collects: it records
    // pressure for the next poll or point between activations.
    bool polledCollection = polled.load(std::memory_order_acquire);
    talos_rt_status status = polledCollection ? TALOS_RT_OK : safepoint(lane);
    if (status != TALOS_RT_OK)
      return status;
    uint64_t allocated =
        allocatedSinceCollection.load(std::memory_order_relaxed);
    uint64_t threshold = nextCollectionBytes.load(std::memory_order_relaxed);
    if (allocated >= threshold) {
      // Once collections are designated the schedule reclaims at its own
      // collection points; leave the work to them unless pressure runs far
      // ahead of the next one.
      if (polledCollection || (designated.load(std::memory_order_acquire) &&
                               allocated < deferredLimit(threshold))) {
        collectionPending.store(true, std::memory_order_release);
      } else {
        status = collect(lane);
        if (status != TALOS_RT_OK)
          return status;
      }
    }

    uint64_t allocationSize =
        roundUp(objectOffset + extent, allocationAlignment);
    std::optional<uint64_t> objectIdentity = acquireObjectIdentity();
    if (!objectIdentity)
      return TALOS_RT_OUT_OF_RESOURCES;
    // A safepoint above may have participated in a collection, invalidating
    // every cached span. Reacquire the TLS cache at the post-safepoint epoch
    // before dereferencing a span pointer.
    uint64_t currentEpoch = allocatorEpoch.load(std::memory_order_acquire);
    ThreadAllocationCache &cache = allocationCache(this, id, currentEpoch);
    ObjectMetadata *metadata = nullptr;
    uint8_t *slotMemory = nullptr;
    if (allocationSize <= kMaximumSmallSlot &&
        allocationAlignment <= kSmallObjectAlignment) {
      uint32_t classSize = 0;
      unsigned classIndex = sizeClassFor(allocationSize, classSize);
      Span *span = cache.spans[classIndex];
      if (!span || !span->hasSpace()) {
        span = acquireSpan(classIndex, classSize);
        cache.spans[classIndex] = span;
      }

      uint32_t slot = 0;
      if (span->freeHead != UINT32_MAX) {
        slot = span->freeHead;
        uint8_t *freeMemory = span->memory + uint64_t(slot) * span->slotSize;
        std::memcpy(&span->freeHead, freeMemory, sizeof(span->freeHead));
      } else {
        slot = span->bump++;
      }
      slotMemory = span->memory + uint64_t(slot) * span->slotSize;
      metadata = &span->metadata[slot];
      metadata->heap = this;
      ++span->live;
    } else {
      metadata = acquireLargeSlot(allocationSize, allocationAlignment,
                                  objectOffset, slotMemory);
    }

    std::memset(slotMemory, 0, allocationSize);
    auto *object =
        reinterpret_cast<talos_rt_object_v1 *>(slotMemory + objectOffset);
    auto *prefix = reinterpret_cast<SlotPrefix *>(
        reinterpret_cast<uint8_t *>(object) - sizeof(SlotPrefix));
    prefix->metadata = metadata;
    prefix->magic = kObjectMagic;
    metadata->object = object;
    metadata->traceHandles = traceHandles;
    metadata->traceBucketMask = traceBucketMask;
    metadata->traceBucketShift = traceBucketShift;
    metadata->descriptor =
        kind == TALOS_RT_MANAGED_CLASS
            ? static_cast<const talos_rt_class_descriptor_v1 *>(
                  runtimeDescriptor)
            : nullptr;
    metadata->identity = *objectIdentity;
    if (kind == TALOS_RT_MANAGED_CLASS)
      metadata->samplePlan = sampled;
    else
      metadata->extent = extent;
    metadata->allocationSize = allocationSize;
    metadata->kind = kind;
    metadata->pins.store(0, std::memory_order_relaxed);
    metadata->nextTicket.store(0, std::memory_order_relaxed);
    metadata->servingTicket.store(0, std::memory_order_relaxed);
    metadata->marked = false;
    std::memcpy(object, &runtimeDescriptor, sizeof(runtimeDescriptor));
    if (sampled) {
      metadata->sample.store(nullptr, std::memory_order_relaxed);
      metadata->sampleTime.store(context->schedulerTime,
                                 std::memory_order_relaxed);
      prefix->writeHooks = 1;
    }
    metadata->hasManagedWatch.store(sampled ? ObjectMetadata::kManagedSampled
                                            : 0,
                                    std::memory_order_relaxed);
    metadata->allocated.store(true, std::memory_order_release);

    allocatedObjects.fetch_add(1, std::memory_order_relaxed);
    allocatedSinceCollection.fetch_add(allocationSize,
                                       std::memory_order_relaxed);
    liveObjects.fetch_add(1, std::memory_order_relaxed);
    liveBytes.fetch_add(allocationSize, std::memory_order_relaxed);
    *outObject = object;
    return TALOS_RT_OK;
  }

public:
  talos_rt_status collect(talos_rt_gc_lane_v1 *requester) {
    if (!activeOwner(requester))
      return TALOS_RT_INVALID_LIFECYCLE;

    // An active lane must not block behind another collector: the current
    // collector is waiting for every active lane to park. Poll the safepoint
    // protocol while contending for collector ownership instead.
    while (!collectorMutex.try_lock()) {
      talos_rt_status status = safepoint(requester);
      if (status != TALOS_RT_OK)
        return status;
      std::this_thread::yield();
    }
    std::unique_lock<std::mutex> collectorLock(collectorMutex, std::adopt_lock);
    std::unique_lock<std::mutex> worldLock(worldMutex);
    // Sequentially consistent with the lane-state store and request load in
    // leave(): a lane leaving concurrently either is seen inactive here or
    // sees the request and notifies under worldMutex.
    collectionRequested.store(true, std::memory_order_seq_cst);
    requester->state.store(LaneState::Collecting, std::memory_order_release);
    worldCondition.notify_all();
    worldCondition.wait(worldLock, [&] {
      for (talos_rt_gc_lane_v1 *lane : lanes) {
        if (lane == requester)
          continue;
        LaneState state = lane->state.load(std::memory_order_seq_cst);
        if (state == LaneState::Active || state == LaneState::Collecting)
          return false;
      }
      return true;
    });

    talos_rt_status status = TALOS_RT_OK;
    TALOS_RT_TRY {
      std::lock_guard<std::mutex> allocatorLock(allocatorMutex);
      markAndSweep();
    }
    TALOS_RT_CATCH(const std::bad_alloc &) {
      status = TALOS_RT_OUT_OF_MEMORY;
      std::lock_guard<std::mutex> allocatorLock(allocatorMutex);
      clearMarks();
    }
    TALOS_RT_CATCH_ALL {
      status = TALOS_RT_IO_ERROR;
      std::lock_guard<std::mutex> allocatorLock(allocatorMutex);
      clearMarks();
    }

    allocatorEpoch.fetch_add(1, std::memory_order_acq_rel);
    collectionPending.store(false, std::memory_order_release);
    collectionRequested.store(false, std::memory_order_release);
    requester->state.store(LaneState::Active, std::memory_order_release);
    worldLock.unlock();
    worldCondition.notify_all();
    return status;
  }

  /// Once a schedule designates its collection points, allocation only
  /// records pressure and the heap reclaims at those points. IEEE 1800-2023
  /// 8.29 leaves the timing of reclamation to the implementation.
  void designateCollections() {
    designated.store(true, std::memory_order_release);
  }
  /// The executing code roots its managed values only at polls and calls
  /// that may reach one (TALOS_RT_EXECUTION_POLLED_COLLECTION).
  void pollCollections() { polled.store(true, std::memory_order_release); }
  bool collectionsPolled() const {
    return polled.load(std::memory_order_acquire);
  }
  /// Whether pending pressure should be reclaimed at an opportunity the
  /// schedule did not designate: always without designated points, otherwise
  /// only once pressure runs far ahead of them.
  bool undesignatedCollectionDue() const {
    if (!collectionPending.load(std::memory_order_acquire))
      return false;
    if (!designated.load(std::memory_order_acquire))
      return true;
    return allocatedSinceCollection.load(std::memory_order_relaxed) >=
           deferredLimit(nextCollectionBytes.load(std::memory_order_relaxed));
  }
  /// A compiled poll: every managed value of the calling activations is
  /// registered, so the lane may park for another collector and reclaim
  /// pending pressure itself.
  talos_rt_status poll(talos_rt_gc_lane_v1 *lane) {
    talos_rt_status status = safepoint(lane);
    if (status != TALOS_RT_OK || !undesignatedCollectionDue())
      return status;
    return collect(lane);
  }
  bool collectionsDesignated() const {
    return designated.load(std::memory_order_acquire);
  }
  bool collectionIsPending() const {
    return collectionPending.load(std::memory_order_acquire);
  }
  /// Whether a collector waits for the active lanes to park.
  bool collectionIsRequested() const {
    return collectionRequested.load(std::memory_order_acquire);
  }
  /// Collections made at designated collection points.
  std::atomic<uint64_t> designatedCollections{0};

  talos_rt_status setThreshold(uint64_t bytes) {
    if (bytes == 0)
      return TALOS_RT_INVALID_ARGUMENT;
    configuredThreshold.store(bytes, std::memory_order_relaxed);
    nextCollectionBytes.store(bytes, std::memory_order_relaxed);
    return TALOS_RT_OK;
  }

  void statistics(talos_rt_gc_statistics_v1 &statistics) {
    statistics.live_objects = liveObjects.load(std::memory_order_relaxed);
    statistics.live_bytes = liveBytes.load(std::memory_order_relaxed);
    statistics.allocated_objects =
        allocatedObjects.load(std::memory_order_relaxed);
    statistics.reclaimed_objects =
        reclaimedObjects.load(std::memory_order_relaxed);
    statistics.collection_count =
        collectionCount.load(std::memory_order_relaxed);
    statistics.chunk_allocation_count =
        chunkAllocationCount.load(std::memory_order_relaxed);
    statistics.large_allocation_count =
        largeAllocationCount.load(std::memory_order_relaxed);
    statistics.cached_empty_chunks =
        cachedEmptyChunks.load(std::memory_order_relaxed);
    statistics.next_collection_bytes =
        nextCollectionBytes.load(std::memory_order_relaxed);
  }

  bool owns(talos_rt_gc_lane_v1 *lane) const {
    return lane && lane->heap == this;
  }

  bool activeOwner(talos_rt_gc_lane_v1 *lane) const {
    return owns(lane) &&
           lane->owner.load(std::memory_order_acquire) ==
               currentLaneOwnerToken() &&
           lane->state.load(std::memory_order_acquire) == LaneState::Active;
  }

  bool hasActiveCaller() {
    std::lock_guard<std::mutex> laneLock(laneMutex);
    return std::any_of(lanes.begin(), lanes.end(),
                       [&](talos_rt_gc_lane_v1 *lane) {
                         return lane->owner.load(std::memory_order_acquire) ==
                                    currentLaneOwnerToken() &&
                                lane->state.load(std::memory_order_acquire) ==
                                    LaneState::Active;
                       });
  }

  talos_rt_status retainScheduled(talos_rt_gc_lane_v1 *lane,
                                  talos_rt_object_v1 *object) {
    // The active lane keeps the object alive until this increment is
    // published: a collector cannot pass that lane before its next safepoint.
    // This avoids taking worldMutex while the scheduler transaction lock is
    // held and therefore preserves the global GC/context lock order.
    if (!activeOwner(lane))
      return TALOS_RT_INVALID_LIFECYCLE;
    ObjectMetadata *metadata = metadataFor(object, this);
    if (!metadata)
      return TALOS_RT_INVALID_HANDLE;
    uint32_t current = metadata->pins.load(std::memory_order_relaxed);
    do {
      if (current == UINT32_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
    } while (!metadata->pins.compare_exchange_weak(current, current + 1,
                                                   std::memory_order_release,
                                                   std::memory_order_relaxed));
    return TALOS_RT_OK;
  }

  talos_rt_status releaseScheduled(talos_rt_object_v1 *object) {
    ObjectMetadata *metadata = metadataFor(object, this);
    if (!metadata)
      return TALOS_RT_INVALID_HANDLE;
    uint32_t current = metadata->pins.load(std::memory_order_relaxed);
    do {
      if (current == 0)
        return TALOS_RT_INVALID_LIFECYCLE;
    } while (!metadata->pins.compare_exchange_weak(current, current - 1,
                                                   std::memory_order_release,
                                                   std::memory_order_relaxed));
    return TALOS_RT_OK;
  }

  uint64_t identity() const { return id; }
  talos_rt_context *ownerContext() const { return context; }

  // Process class objects use scheduler tokens rather than heap allocations,
  // but their public object identities share this namespace.
  std::optional<uint64_t> acquireObjectIdentity() {
    return acquireMonotonicIdentity(nextObjectID);
  }

private:
  ObjectMetadata *acquireLargeSlot(uint64_t allocationSize, uint64_t alignment,
                                   uint64_t objectOffset,
                                   uint8_t *&slotMemory) {
    auto large = std::make_unique<LargeAllocation>(allocationSize, alignment);
    slotMemory = large->storage;
    auto *object =
        reinterpret_cast<talos_rt_object_v1 *>(slotMemory + objectOffset);
    auto *metadata = &large->metadata;
    metadata->heap = this;
    // The entry remains invisible to lookup until the caller publishes the
    // initialized metadata. Roll back the directory on allocation failure.
    {
      std::unique_lock<std::shared_mutex> lock(metadataRegistryMutex);
      largeObjects.emplace(object, metadata);
    }
    TALOS_RT_TRY {
      std::lock_guard<std::mutex> lock(allocatorMutex);
      largeAllocations.push_back(std::move(large));
    }
    TALOS_RT_CATCH_ALL {
      unregisterLargeObject(object);
      TALOS_RT_RETHROW;
    }
    largeAllocationCount.fetch_add(1, std::memory_order_relaxed);
    return metadata;
  }

  Span *acquireSpan(unsigned classIndex, uint32_t classSize) {
    std::lock_guard<std::mutex> lock(allocatorMutex);
    auto &available = availableSpans[classIndex];
    while (!available.empty()) {
      Span *span = available.back();
      available.pop_back();
      if (span->hasSpace())
        return span;
    }

    Span *unassigned = nullptr;
    for (const auto &chunk : chunks) {
      for (Span &span : chunk->spans) {
        if (!span.assigned()) {
          unassigned = &span;
          break;
        }
      }
      if (unassigned)
        break;
    }
    if (!unassigned) {
      auto chunk = std::make_unique<Chunk>();
      unassigned = &chunk->spans.front();
      chunks.push_back(std::move(chunk));
      chunkAllocationCount.fetch_add(1, std::memory_order_relaxed);
    }

    uint32_t capacity = static_cast<uint32_t>(kSpanSize / classSize);
    auto metadata = std::make_unique<ObjectMetadata[]>(capacity);
    {
      std::unique_lock<std::shared_mutex> directory(metadataRegistryMutex);
      registeredSpans.emplace(
          reinterpret_cast<uintptr_t>(unassigned->memory),
          MetadataRange{this, metadata.get(), kMinimumSlotShift + classIndex});
    }
    unassigned->classIndex = classIndex;
    unassigned->slotSize = classSize;
    unassigned->capacity = capacity;
    unassigned->bump = 0;
    unassigned->freeHead = UINT32_MAX;
    unassigned->live = 0;
    unassigned->metadata = std::move(metadata);
    return unassigned;
  }

  void clearMarks() noexcept {
    for (const auto &chunk : chunks)
      for (Span &span : chunk->spans)
        for (uint32_t slot = 0; slot != span.bump; ++slot)
          span.metadata[slot].marked = false;
    for (const auto &large : largeAllocations)
      large->metadata.marked = false;
  }

  void mark(ObjectMetadata *metadata, std::vector<ObjectMetadata *> &pending) {
    if (!metadata || metadata->heap != this ||
        !metadata->allocated.load(std::memory_order_acquire) ||
        metadata->marked)
      return;
    metadata->marked = true;
    pending.push_back(metadata);
  }

  void markObject(talos_rt_object_v1 *object,
                  std::vector<ObjectMetadata *> &pending) {
    mark(metadataFor(object, this), pending);
  }

  struct WeakSlot {
    ObjectMetadata *owner;
    talos_rt_managed_word_v1 *slot;
  };

  void traceLayout(uint8_t *base, const talos_rt_trace_layout_v1 *layout,
                   ObjectMetadata *owner,
                   std::vector<ObjectMetadata *> &pending,
                   std::vector<WeakSlot> &weakSlots) {
    if (!layout)
      return;
    for (uint64_t index = 0; index != layout->entry_count; ++index) {
      const talos_rt_trace_entry_v1 &entry = layout->entries[index];
      for (uint64_t item = 0; item != entry.count; ++item) {
        uint8_t *address = base + entry.offset + item * entry.stride;
        if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
          traceLayout(address, entry.child_layout, owner, pending, weakSlots);
          continue;
        }
        if (entry.kind == TALOS_RT_TRACE_WEAK)
          weakSlots.push_back(
              {owner, reinterpret_cast<talos_rt_managed_word_v1 *>(address)});
        else {
          talos_rt_managed_word_v1 word = 0;
          std::memcpy(&word, address, sizeof(word));
          if (isCandidateSlotKind(entry.slot_kind))
            mark(candidateRootMetadata(this, word,
                                       candidateSlotMask(entry.slot_kind)),
                 pending);
          else
            markObject(managedWordObject(word), pending);
        }
      }
    }
  }

  void enumerateAllocated(const std::function<void(ObjectMetadata *)> &visit) {
    for (const auto &chunk : chunks)
      for (Span &span : chunk->spans)
        for (uint32_t slot = 0; slot != span.bump; ++slot)
          if (span.metadata[slot].allocated.load(std::memory_order_acquire))
            visit(&span.metadata[slot]);
    for (const auto &large : largeAllocations)
      if (large->metadata.allocated.load(std::memory_order_acquire))
        visit(&large->metadata);
  }

  void markAndSweep() {
    std::vector<ObjectMetadata *> pending;
    std::vector<WeakSlot> weakSlots;
    pending.reserve(
        static_cast<size_t>(liveObjects.load(std::memory_order_relaxed)));
    std::array<size_t, kSizeClassCount> assignedSpans{};
    for (const auto &chunk : chunks)
      for (const Span &span : chunk->spans)
        if (span.assigned())
          ++assignedSpans[span.classIndex];
    for (size_t index = 0; index != availableSpans.size(); ++index)
      availableSpans[index].reserve(assignedSpans[index]);

    for (talos_rt_gc_lane_v1 *lane : lanes)
      for (talos_rt_gc_root_v1 *root =
               lane->roots.load(std::memory_order_acquire);
           root; root = root->previous)
        markObject(root->slot ? *root->slot : nullptr, pending);
    for (talos_rt_gc_lane_v1 *lane : lanes)
      for (talos_rt_gc_root_range_v1 *range =
               lane->rootRanges.load(std::memory_order_acquire);
           range; range = range->previous)
        for (uint64_t index = 0; index != range->count; ++index)
          markObject(range->slots ? range->slots[index] : nullptr, pending);
    for (talos_rt_gc_lane_v1 *lane : lanes)
      for (talos_rt_gc_managed_root_v1 *root =
               lane->managedRoots.load(std::memory_order_acquire);
           root; root = root->previous)
        markObject(root->slot ? managedWordObject(*root->slot) : nullptr,
                   pending);
    for (talos_rt_gc_lane_v1 *lane : lanes)
      for (talos_rt_gc_managed_root_range_v1 *range =
               lane->managedRootRanges.load(std::memory_order_acquire);
           range; range = range->previous)
        for (uint64_t index = 0; index != range->count; ++index)
          markObject(range->slots ? managedWordObject(range->slots[index])
                                  : nullptr,
                     pending);
    struct ProviderVisitor {
      ManagedHeap *heap;
      std::vector<ObjectMetadata *> *pending;
    } providerVisitor{this, &pending};
    auto visitProviderRoot = [](void *environment, talos_rt_object_v1 **slot) {
      auto *visitor = static_cast<ProviderVisitor *>(environment);
      visitor->heap->markObject(slot ? *slot : nullptr, *visitor->pending);
    };
    for (talos_rt_gc_lane_v1 *lane : lanes)
      for (ManagedRootProvider *provider =
               lane->providers.load(std::memory_order_acquire);
           provider; provider = provider->previous)
        if (provider->enumerate)
          provider->enumerate(provider->environment, visitProviderRoot,
                              &providerVisitor);
    {
      std::lock_guard<std::mutex> rootLock(rootMutex);
      auto designWordIndex = [&](const void *slot) -> std::optional<size_t> {
        if (!slot || !context || context->stateValue.empty())
          return std::nullopt;
        uintptr_t begin =
            reinterpret_cast<uintptr_t>(context->stateValue.data());
        uintptr_t address = reinterpret_cast<uintptr_t>(slot);
        uint64_t bytes = context->stateValue.size() * sizeof(uint64_t);
        if (address < begin || address - begin >= bytes ||
            (address - begin) % sizeof(uint64_t) != 0)
          return std::nullopt;
        return static_cast<size_t>((address - begin) / sizeof(uint64_t));
      };
      // The values that a release of the word shows again (IEEE 1800-2023
      // 10.6): that of a procedural assign beneath a force, and that of the
      // continuous assignment beneath either.
      auto visitHidden = [&](size_t word, auto &&visit) {
        auto active = [&](const auto &mask) {
          return word < mask.size() && mask[word] == UINT64_MAX;
        };
        bool assigned = active(context->assignMask);
        if (assigned && word < context->assignValue.size())
          visit(talos_rt_managed_word_v1{context->assignValue[word]});
        if ((assigned || active(context->forceMask)) &&
            active(context->continuousMask) &&
            word < context->continuousValue.size())
          visit(talos_rt_managed_word_v1{context->continuousValue[word]});
      };
      for (talos_rt_object_v1 **slot : staticRoots) {
        markObject(slot ? *slot : nullptr, pending);
        std::optional<size_t> word = designWordIndex(slot);
        if (word)
          visitHidden(*word, [&](talos_rt_managed_word_v1 hidden) {
            markObject(managedWordObject(hidden), pending);
          });
      }
      for (const CandidateStaticRoot &root : candidateStaticRoots) {
        talos_rt_managed_word_v1 word = root.slot ? *root.slot : 0;
        mark(candidateRootMetadata(this, word, root.allowedKinds), pending);
        std::optional<size_t> index = designWordIndex(root.slot);
        if (index)
          visitHidden(*index, [&](talos_rt_managed_word_v1 hidden) {
            mark(candidateRootMetadata(this, hidden, root.allowedKinds),
                 pending);
          });
      }
      for (const DesignCandidateRoot &root : designCandidateRoots) {
        mark(candidateRootMetadata(this, context->stateValue[root.word],
                                   root.allowedKinds),
             pending);
        visitHidden(root.word, [&](talos_rt_managed_word_v1 hidden) {
          mark(candidateRootMetadata(this, hidden, root.allowedKinds), pending);
        });
      }
    }
    // A waiting $monitor compares words of the state with what they were
    // (MonitorWaits.cpp). An object that such a word names keeps its address,
    // so that no later one is taken for it.
    if (context)
      for (const MonitorWaiter &waiter : context->monitorWaiters)
        for (const MonitorWord &word : waiter.words)
          if (word.mask == UINT64_MAX && word.unknown == 0)
            mark(candidateRootMetadata(this, word.value,
                                       TALOS_RT_MANAGED_ROOT_KIND_ALL),
                 pending);
    talos_rt_enumerate_design_managed_roots(context, visitProviderRoot,
                                            &providerVisitor);
    enumerateAllocated([&](ObjectMetadata *metadata) {
      if (metadata->pins.load(std::memory_order_acquire) != 0)
        mark(metadata, pending);
    });

    while (!pending.empty()) {
      ObjectMetadata *metadata = pending.back();
      pending.pop_back();
      if (metadata->kind == TALOS_RT_MANAGED_CLASS) {
        {
          ObjectLock lock(metadata);
          traceLayout(static_cast<uint8_t *>(metadata->object),
                      metadata->descriptor->layout, metadata, pending,
                      weakSlots);
        }
        // Sampled properties are valid only during their time step (8.29,
        // 16.5.1). Cached container copies stay for later writes.
        if (context &&
            (metadata->hasManagedWatch.load(std::memory_order_relaxed) &
             ObjectMetadata::kManagedSampled)) {
          std::lock_guard<TalosContextMutex> contextLock(context->mutex);
          auto *sample = metadata->sample.load(std::memory_order_acquire);
          if (!sample)
            continue;
          bool packed =
              metadata->samplePlan && metadata->samplePlan->packedSize;
          // Cloning one container can collect its cached siblings.
          for (const auto &slot : sample->containerSlots)
            markObject(slot.snapshotObject, pending);
          if (metadata->sampleTime.load(std::memory_order_relaxed) ==
              context->schedulerTime) {
            markObject(sample->before, pending);
            if (!packed && !sample->saved.empty())
              traceLayout(sample->saved.data(), metadata->descriptor->layout,
                          metadata, pending, weakSlots);
          } else if (packed || !sample->containerSlots.empty()) {
            // The next save overwrites every selected byte. Leave the
            // buffer with its live owner, without tracing expired words.
            sample->before = nullptr;
          } else {
            metadata->sample.store(nullptr, std::memory_order_relaxed);
            context->sampledObjects.erase(metadata->identity);
          }
        }
      } else {
        ObjectLock lock(metadata);
        struct RuntimeTraceVisitor {
          ManagedHeap *heap;
          std::vector<ObjectMetadata *> *pending;
        } visitor{this, &pending};
        auto visit = [](void *environment, talos_rt_object_v1 *object) {
          auto *visitor = static_cast<RuntimeTraceVisitor *>(environment);
          talos_rt_managed_word_v1 word =
              static_cast<uint64_t>(reinterpret_cast<uintptr_t>(object));
          visitor->heap->markObject(managedWordObject(word), *visitor->pending);
        };
        talos_rt_managed_trace_runtime_object(
            metadata->kind, static_cast<uint8_t *>(metadata->object),
            metadata->extent, visit, &visitor);
      }
    }

    for (const WeakSlot &weak : weakSlots) {
      ObjectLock lock(weak.owner);
      ObjectMetadata *referent = metadataFor(managedWordObject(*weak.slot));
      if (referent && referent->heap == this && !referent->marked)
        *weak.slot = 0;
    }

    uint64_t currentLiveObjects = 0;
    uint64_t currentLiveBytes = 0;
    uint64_t reclaimed = 0;
    bool prunedDirtySampledContainers = false;
    // Drops what the context keeps for an object that dies. An identity and a
    // watch token are never used again, so a wait that still names one stays
    // unaware of a new object in the same slot.
    auto forgetObjectUnlocked = [&](const ObjectMetadata &metadata) {
      context->managedOverrides.erase(metadata.identity);
      if (metadata.hasManagedWatch.load(std::memory_order_relaxed) &
          ObjectMetadata::kManagedSampled) {
        auto it = context->sampledObjects.find(metadata.identity);
        if (it != context->sampledObjects.end()) {
          auto &slots = it->second.containerSlots;
          for (size_t i = 0; i < slots.size(); ++i) {
            prunedDirtySampledContainers |= slots[i].dirty;
            talos_rt_sampled_container_watch(context, {metadata.identity, i},
                                             slots[i], slots[i].liveIdentity,
                                             nullptr);
          }
          context->sampledObjects.erase(it);
        }
      }
      if (metadata.hasManagedWatch.load(std::memory_order_relaxed) &
          ObjectMetadata::kManagedWatchDirect) {
        if (context->lastManagedWatchIdentity == metadata.identity) {
          context->lastManagedWatchIdentity = 0;
          context->lastManagedWatchToken = 0;
        }
        auto it = context->managedWatchTokens.find(metadata.identity);
        if (it != context->managedWatchTokens.end()) {
          uint64_t removed = it->second.count(UINT64_MAX) +
                             it->second.count(UINT64_MAX - 1);
          if (removed)
            context->containerWatchCount.fetch_sub(removed,
                                                   std::memory_order_relaxed);
          context->managedWatchTokens.erase(it);
        }
      }
    };
    auto forgetObject = [&](const ObjectMetadata &metadata) {
      if (!context || metadata.identity == 0)
        return;
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      forgetObjectUnlocked(metadata);
    };
    for (auto &pool : availableSpans)
      pool.clear();

    for (const auto &chunk : chunks) {
      for (Span &span : chunk->spans) {
        if (!span.assigned())
          continue;
        uint32_t oldFreeHead = span.freeHead;
        {
          std::unique_lock<std::shared_mutex> directory(metadataRegistryMutex,
                                                        std::defer_lock);
          for (uint32_t slot = 0; slot != span.bump; ++slot) {
            ObjectMetadata &metadata = span.metadata[slot];
            if (!metadata.allocated.load(std::memory_order_acquire))
              continue;
            if (metadata.marked) {
              metadata.marked = false;
              ++currentLiveObjects;
              currentLiveBytes += metadata.allocationSize;
              continue;
            }
            // An unowned probe holds the directory read lock while checking
            // the slot. Retire all dead slots here before they can be reused.
            if (!directory.owns_lock())
              directory.lock();
            metadata.allocated.store(false, std::memory_order_release);
            auto *prefix = reinterpret_cast<SlotPrefix *>(
                static_cast<uint8_t *>(metadata.object) - sizeof(SlotPrefix));
            prefix->magic = 0;
            std::memcpy(span.memory + uint64_t(slot) * span.slotSize,
                        &span.freeHead, sizeof(span.freeHead));
            span.freeHead = slot;
            --span.live;
            ++reclaimed;
          }
        }
        if (context && span.freeHead != oldFreeHead) {
          std::lock_guard<TalosContextMutex> lock(context->mutex);
          if (!context->managedOverrides.empty() ||
              !context->sampledObjects.empty() ||
              !context->managedWatchTokens.empty())
            for (uint32_t slot = span.freeHead; slot != oldFreeHead;) {
              forgetObjectUnlocked(span.metadata[slot]);
              std::memcpy(&slot, span.memory + uint64_t(slot) * span.slotSize,
                          sizeof(slot));
            }
        }
        if (span.hasSpace())
          availableSpans[span.classIndex].push_back(&span);
      }
    }

    for (auto it = largeAllocations.begin(); it != largeAllocations.end();) {
      ObjectMetadata &metadata = (*it)->metadata;
      if (metadata.marked) {
        metadata.marked = false;
        ++currentLiveObjects;
        currentLiveBytes += metadata.allocationSize;
        ++it;
        continue;
      }
      metadata.allocated.store(false, std::memory_order_release);
      forgetObject(metadata);
      unregisterLargeObject(
          static_cast<const talos_rt_object_v1 *>(metadata.object));
      ++reclaimed;
      it = largeAllocations.erase(it);
    }

    if (prunedDirtySampledContainers && context) {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      auto &dirty = context->dirtySampledContainers;
      dirty.erase(std::remove_if(dirty.begin(), dirty.end(),
                                 [&](const auto &key) {
                                   return !context->sampledObjects.count(
                                       key.first);
                                 }),
                  dirty.end());
      if (dirty.empty()) {
        if (dirty.capacity() > 64)
          std::vector<talos_rt_context::SampledSlotKey>().swap(dirty);
        if (!context->execution ||
            !(context->execution->flags & TALOS_RT_EXECUTION_PREPONED_SNAPSHOT))
          context->preponedSlotHooks &= ~kPreponedSnapshotSlotHook;
      }
    }

    // Keep two completely empty chunks hot. Removing excess chunks also
    // removes their spans from the just-built availability pools, so rebuild
    // the pools after the compacting erase. Reset kept empty chunks to
    // unassigned spans so churn in one size class cannot strand the cache when
    // a later phase allocates a different object size.
    size_t keptEmpty = 0;
    for (auto it = chunks.begin(); it != chunks.end();) {
      if (!(*it)->empty() || keptEmpty++ < kEmptyChunkCache) {
        ++it;
        continue;
      }
      it = chunks.erase(it);
    }
    for (auto &pool : availableSpans)
      pool.clear();
    size_t emptyChunks = 0;
    for (const auto &chunk : chunks) {
      bool empty = chunk->empty();
      emptyChunks += empty ? 1 : 0;
      if (empty)
        for (Span &span : chunk->spans)
          releaseSpan(span);
      for (Span &span : chunk->spans)
        if (span.assigned() && span.hasSpace())
          availableSpans[span.classIndex].push_back(&span);
    }

    liveObjects.store(currentLiveObjects, std::memory_order_relaxed);
    liveBytes.store(currentLiveBytes, std::memory_order_relaxed);
    reclaimedObjects.fetch_add(reclaimed, std::memory_order_relaxed);
    collectionCount.fetch_add(1, std::memory_order_relaxed);
    cachedEmptyChunks.store(emptyChunks, std::memory_order_relaxed);
    allocatedSinceCollection.store(0, std::memory_order_relaxed);
    uint64_t configured = configuredThreshold.load(std::memory_order_relaxed);
    uint64_t dynamic =
        currentLiveBytes > std::numeric_limits<uint64_t>::max() / 2
            ? std::numeric_limits<uint64_t>::max()
            : currentLiveBytes * 2;
    nextCollectionBytes.store(
        configured ? configured : std::max(kMinimumCollectionBytes, dynamic),
        std::memory_order_relaxed);
  }

  talos_rt_context *context;
  const uint64_t id;
  std::mutex allocatorMutex;
  std::mutex collectorMutex;
  std::mutex worldMutex;
  std::mutex laneMutex;
  std::mutex rootMutex;
  std::condition_variable worldCondition;
  std::atomic<bool> collectionRequested{false};
  /// Allocation pressure deferred to a designated collection point.
  std::atomic<bool> collectionPending{false};
  std::atomic<bool> designated{false};
  std::atomic<bool> polled{false};
  std::vector<talos_rt_gc_lane_v1 *> lanes;
  std::vector<talos_rt_object_v1 **> staticRoots;
  struct CandidateStaticRoot {
    talos_rt_managed_word_v1 *slot;
    uint32_t allowedKinds;
  };
  std::vector<CandidateStaticRoot> candidateStaticRoots;
  /// A word of the canonical value plane. The plane can move after
  /// registration, as when it joins or leaves the generated state image.
  struct DesignCandidateRoot {
    size_t word;
    uint32_t allowedKinds;
  };
  std::vector<DesignCandidateRoot> designCandidateRoots;
  std::vector<std::unique_ptr<Chunk>> chunks;
  std::vector<std::unique_ptr<LargeAllocation>> largeAllocations;
  std::array<std::vector<Span *>, kSizeClassCount> availableSpans;
  std::atomic<uint64_t> allocatorEpoch{1};
  std::atomic<uint64_t> nextObjectID{1};
  std::atomic<uint64_t> allocatedSinceCollection{0};
  std::atomic<uint64_t> configuredThreshold{0};
  std::atomic<uint64_t> nextCollectionBytes{kMinimumCollectionBytes};
  std::atomic<uint64_t> liveObjects{0};
  std::atomic<uint64_t> liveBytes{0};
  std::atomic<uint64_t> allocatedObjects{0};
  std::atomic<uint64_t> reclaimedObjects{0};
  std::atomic<uint64_t> collectionCount{0};
  std::atomic<uint64_t> chunkAllocationCount{0};
  std::atomic<uint64_t> largeAllocationCount{0};
  std::atomic<uint64_t> cachedEmptyChunks{0};
};

TALOS_RT_FEATURE_TEXT talos_rt_status
ManagedHeap::allocateManagedWithoutSafepoint(
    talos_rt_gc_lane_v1 *lane, talos_rt_managed_kind_v1 kind, uint64_t extent,
    uint64_t alignment, const void *runtimeDescriptor,
    talos_rt_object_v1 **outObject) noexcept {
  // Keep this implementation in the named feature section without a closure.
  // GCC emits inline members and closure call operators as COMDAT functions
  // and cannot mix them with ordinary functions in one explicitly named ELF
  // section.
  TALOS_RT_TRY {
    if (kind <= TALOS_RT_MANAGED_CLASS ||
        kind > TALOS_RT_MANAGED_REFERENCE_PATH || !runtimeDescriptor ||
        extent < sizeof(void *) || !validPowerOfTwo(alignment) ||
        alignment > UINT32_MAX)
      return TALOS_RT_INVALID_ARGUMENT;
    if (!outObject)
      return TALOS_RT_INVALID_ARGUMENT;
    *outObject = nullptr;
    if (!activeOwner(lane))
      return TALOS_RT_INVALID_ARGUMENT;
    uint64_t objectOffset = roundUp(sizeof(SlotPrefix), alignment);
    uint64_t allocationAlignment = std::max<uint64_t>(16, alignment);
    if (extent > std::numeric_limits<uint64_t>::max() - objectOffset ||
        objectOffset + extent >
            std::numeric_limits<uint64_t>::max() - allocationAlignment + 1)
      return TALOS_RT_OUT_OF_RESOURCES;

    uint64_t allocationSize =
        roundUp(objectOffset + extent, allocationAlignment);
    std::optional<uint64_t> objectIdentity = acquireObjectIdentity();
    if (!objectIdentity)
      return TALOS_RT_OUT_OF_RESOURCES;
    uint64_t currentEpoch = allocatorEpoch.load(std::memory_order_acquire);
    ThreadAllocationCache &cache = allocationCache(this, id, currentEpoch);
    ObjectMetadata *metadata = nullptr;
    uint8_t *slotMemory = nullptr;
    if (allocationSize <= kMaximumSmallSlot &&
        allocationAlignment <= kSmallObjectAlignment) {
      uint32_t classSize = 0;
      unsigned classIndex = sizeClassFor(allocationSize, classSize);
      Span *span = cache.spans[classIndex];
      if (!span || !span->hasSpace()) {
        span = acquireSpan(classIndex, classSize);
        cache.spans[classIndex] = span;
      }

      uint32_t slot = 0;
      if (span->freeHead != UINT32_MAX) {
        slot = span->freeHead;
        uint8_t *freeMemory = span->memory + uint64_t(slot) * span->slotSize;
        std::memcpy(&span->freeHead, freeMemory, sizeof(span->freeHead));
      } else {
        slot = span->bump++;
      }
      slotMemory = span->memory + uint64_t(slot) * span->slotSize;
      metadata = &span->metadata[slot];
      metadata->heap = this;
      ++span->live;
    } else {
      metadata = acquireLargeSlot(allocationSize, allocationAlignment,
                                  objectOffset, slotMemory);
    }

    std::memset(slotMemory, 0, allocationSize);
    auto *object =
        reinterpret_cast<talos_rt_object_v1 *>(slotMemory + objectOffset);
    auto *prefix = reinterpret_cast<SlotPrefix *>(
        reinterpret_cast<uint8_t *>(object) - sizeof(SlotPrefix));
    prefix->metadata = metadata;
    prefix->magic = kObjectMagic;
    metadata->object = object;
    metadata->descriptor =
        kind == TALOS_RT_MANAGED_CLASS
            ? static_cast<const talos_rt_class_descriptor_v1 *>(
                  runtimeDescriptor)
            : nullptr;
    metadata->identity = *objectIdentity;
    metadata->extent = extent;
    metadata->allocationSize = allocationSize;
    metadata->kind = kind;
    metadata->pins.store(0, std::memory_order_relaxed);
    metadata->nextTicket.store(0, std::memory_order_relaxed);
    metadata->servingTicket.store(0, std::memory_order_relaxed);
    metadata->marked = false;
    std::memcpy(object, &runtimeDescriptor, sizeof(runtimeDescriptor));
    metadata->hasManagedWatch.store(0, std::memory_order_relaxed);
    metadata->allocated.store(true, std::memory_order_release);

    allocatedObjects.fetch_add(1, std::memory_order_relaxed);
    allocatedSinceCollection.fetch_add(allocationSize,
                                       std::memory_order_relaxed);
    liveObjects.fetch_add(1, std::memory_order_relaxed);
    liveBytes.fetch_add(allocationSize, std::memory_order_relaxed);
    *outObject = object;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setLastError(context, "runtime allocation failed");
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    setLastError(context, "unexpected runtime exception");
    return TALOS_RT_IO_ERROR;
  }
}

ManagedHeap *talos_rt_managed_heap_create(talos_rt_context *context) {
  return new ManagedHeap(context);
}

void talos_rt_managed_heap_destroy(ManagedHeap *heap) noexcept { delete heap; }

namespace {

struct ThreadExecutionLane {
  ManagedHeap *heap = nullptr;
  uint64_t heapID = 0;
  talos_rt_gc_lane_v1 *lane = nullptr;
};

thread_local std::vector<ThreadExecutionLane> executionLanes;
/// The entry of executionLanes this thread used last. Constant-initialized,
/// so the common lookup needs neither the vector's thread-local guard nor a
/// scan (two-tier B2 Q3).
thread_local ThreadExecutionLane lastExecutionLane;

ManagedHeap *heapFor(talos_rt_context *context) {
  return context ? context->managedHeap : nullptr;
}

TALOS_MANAGED_HEAP_NOINLINE talos_rt_status
findThreadExecutionLane(ManagedHeap *heap, talos_rt_gc_lane_v1 **outLane) {
  for (ThreadExecutionLane &entry : executionLanes) {
    // The id prevents a stale TLS entry from matching if an allocator reuses
    // the address of a context that was destroyed on another thread.
    if (entry.heap == heap && entry.heapID == heap->identity()) {
      lastExecutionLane = entry;
      *outLane = entry.lane;
      return TALOS_RT_OK;
    }
  }

  talos_rt_gc_lane_v1 *lane = nullptr;
  talos_rt_status status = heap->createLane(&lane);
  if (status != TALOS_RT_OK)
    return status;
  TALOS_RT_TRY { executionLanes.push_back({heap, heap->identity(), lane}); }
  TALOS_RT_CATCH_ALL {
    (void)heap->destroyLane(lane);
    TALOS_RT_RETHROW;
  }
  lastExecutionLane = executionLanes.back();
  *outLane = lane;
  return TALOS_RT_OK;
}

talos_rt_status threadExecutionLane(ManagedHeap *heap,
                                    talos_rt_gc_lane_v1 **outLane) {
  if (!heap || !outLane)
    return TALOS_RT_INVALID_ARGUMENT;
  *outLane = nullptr;
  if (lastExecutionLane.heap == heap &&
      lastExecutionLane.heapID == heap->identity()) {
    *outLane = lastExecutionLane.lane;
    return TALOS_RT_OK;
  }
  return findThreadExecutionLane(heap, outLane);
}

const talos_rt_class_descriptor_v1 *
descriptorFor(const talos_rt_object_v1 *object) {
  ObjectMetadata *metadata = metadataFor(object);
  return metadata && metadata->kind == TALOS_RT_MANAGED_CLASS
             ? metadata->descriptor
             : nullptr;
}

} // namespace

talos_rt_status
talos_rt_managed_identity_reserve(talos_rt_context *context,
                                  uint64_t *outIdentity) noexcept {
  if (!outIdentity)
    return TALOS_RT_INVALID_ARGUMENT;
  *outIdentity = 0;
  ManagedHeap *heap = heapFor(context);
  if (!heap)
    return TALOS_RT_INVALID_ARGUMENT;
  std::optional<uint64_t> identity = heap->acquireObjectIdentity();
  if (!identity)
    return TALOS_RT_OUT_OF_RESOURCES;
  *outIdentity = *identity;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_managed_execution_enter(talos_rt_context *context,
                                                 talos_rt_gc_lane_v1 **outLane,
                                                 bool *outEntered) {
  if (!outLane || !outEntered)
    return TALOS_RT_INVALID_ARGUMENT;
  *outLane = nullptr;
  *outEntered = false;
  ManagedHeap *heap = heapFor(context);
  if (!heap)
    return TALOS_RT_INVALID_ARGUMENT;
  // A scope opened under this thread's hold reuses the held lane.
  auto reuse = [&](talos_rt_gc_lane_v1 *lane) -> talos_rt_status {
    // At no open scope the held lane reaches an activation boundary. Serve
    // a collector another thread requested, as entering an inactive lane
    // would: the held lane registers nothing between scopes.
    if (lane->scopeDepth == 0 && heap->collectionIsRequested())
      if (talos_rt_status status = heap->safepoint(lane); status != TALOS_RT_OK)
        return status;
    ++lane->scopeDepth;
    *outLane = lane;
    return TALOS_RT_OK;
  };
  SchedulerRunHold *run = armedManagedRunHold();
  if (run && run->heap == heap && run->lane &&
      run->lane->state.load(std::memory_order_relaxed) == LaneState::Active)
    return reuse(run->lane);
  return guarded(context, [&] {
    talos_rt_gc_lane_v1 *lane = nullptr;
    talos_rt_status status = threadExecutionLane(heap, &lane);
    if (status != TALOS_RT_OK)
      return status;
    if (heap->activeOwner(lane))
      return reuse(lane);
    status = heap->enter(lane);
    if (status != TALOS_RT_OK)
      return status;
    lane->scopeDepth = 1;
    *outLane = lane;
    // The first scope of an armed run enters the lane for the rest of the
    // run; the run leaves it.
    if (run && run->heap == heap && !run->lane)
      run->lane = lane;
    else
      *outEntered = true;
    return TALOS_RT_OK;
  });
}

namespace {
/// Leaves `lane` for the scope or run that entered it. A lane that still has
/// registered roots cannot be left: it then stays active and counts as inside
/// a scope, so quiescent points never collect with it, as with such a leaked
/// lane before runs held lanes (which was not reported either).
void leaveExecutionLane(talos_rt_gc_lane_v1 *lane) {
  if (lane->heap->leave(lane) != TALOS_RT_OK)
    lane->scopeDepth = 1;
}
} // namespace

extern "C" talos_rt_gc_lane_v1 *
talos_rt_v1_gc_eval_lane_acquire(talos_rt_context *context,
                                 talos_rt_gc_lane_v1 **lane, uint8_t *entered) {
  if (!lane || !entered)
    return nullptr;
  if (*lane)
    return *lane;
  talos_rt_gc_lane_v1 *acquired = nullptr;
  bool enteredLane = false;
  if (talos_rt_managed_execution_enter(context, &acquired, &enteredLane) !=
      TALOS_RT_OK)
    return nullptr;
  *lane = acquired;
  *entered = enteredLane ? 1 : 0;
  return acquired;
}

extern "C" void talos_rt_v1_gc_eval_lane_release(talos_rt_gc_lane_v1 *lane,
                                                 uint8_t entered) {
  talos_rt_managed_execution_leave(lane, entered != 0);
}

void talos_rt_managed_execution_leave(talos_rt_gc_lane_v1 *lane, bool entered) {
  if (!lane || !lane->heap)
    return;
  if (lane->scopeDepth != 0)
    --lane->scopeDepth;
  if (entered)
    leaveExecutionLane(lane);
}

void talos_rt_managed_run_hold_release(SchedulerRunHold *hold) {
  talos_rt_gc_lane_v1 *lane = hold->lane;
  hold->lane = nullptr;
  leaveExecutionLane(lane);
}

void talos_rt_managed_run_hold_pause(SchedulerRunHold *hold) {
  talos_rt_gc_lane_v1 *lane = hold->lane;
  // Inside a scope the lane stays entered, as it did before runs held lanes.
  if (!lane || lane->scopeDepth != 0)
    return;
  hold->lane = nullptr;
  leaveExecutionLane(lane);
}

void talos_rt_managed_run_hold_serve(SchedulerRunHold *hold) {
  talos_rt_gc_lane_v1 *lane = hold->lane;
  if (lane && lane->scopeDepth == 0 && lane->heap->collectionIsRequested())
    (void)lane->heap->safepoint(lane);
}

talos_rt_status talos_rt_managed_roots_push(talos_rt_gc_lane_v1 *lane,
                                            ManagedRootProvider *provider,
                                            ManagedRootEnumerate enumerate,
                                            void *environment) {
  return lane && lane->heap
             ? lane->heap->pushProvider(lane, provider, enumerate, environment)
             : TALOS_RT_INVALID_ARGUMENT;
}

talos_rt_status talos_rt_managed_roots_pop(talos_rt_gc_lane_v1 *lane,
                                           ManagedRootProvider *provider) {
  return lane && lane->heap ? lane->heap->popProvider(lane, provider)
                            : TALOS_RT_INVALID_ARGUMENT;
}

const talos_rt_class_descriptor_v1 *
talos_rt_managed_class_lookup(talos_rt_context *context, uint64_t classID) {
  if (!context || classID == 0)
    return nullptr;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  auto found = context->managedClasses.find(classID);
  return found == context->managedClasses.end() ? nullptr : found->second;
}

bool talos_rt_managed_object_belongs_to(talos_rt_context *context,
                                        talos_rt_object_v1 *object) noexcept {
  if (!object)
    return true;
  ManagedHeap *heap = heapFor(context);
  return heap && metadataFor(object, heap);
}

talos_rt_context *
talos_rt_managed_lane_context(const talos_rt_gc_lane_v1 *lane) noexcept {
  return lane ? lane->context : nullptr;
}

const talos_rt_element_type_v1 *
talos_rt_managed_element_type_lookup(talos_rt_context *context,
                                     uint64_t typeID) {
  if (!context || typeID == 0)
    return nullptr;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  auto found = context->managedElementTypes.find(typeID);
  return found == context->managedElementTypes.end() ? nullptr : found->second;
}

talos_rt_status talos_rt_managed_allocate(talos_rt_gc_lane_v1 *lane,
                                          talos_rt_managed_kind_v1 kind,
                                          uint64_t extent, uint64_t alignment,
                                          const void *runtimeDescriptor,
                                          talos_rt_object_v1 **outObject) {
  return lane && lane->heap
             ? lane->heap->allocateManaged(lane, kind, extent, alignment,
                                           runtimeDescriptor, outObject)
             : TALOS_RT_INVALID_ARGUMENT;
}

TALOS_RT_FEATURE_HELPER talos_rt_status
talos_rt_managed_allocate_without_safepoint(talos_rt_gc_lane_v1 *lane,
                                            talos_rt_managed_kind_v1 kind,
                                            uint64_t extent, uint64_t alignment,
                                            const void *runtimeDescriptor,
                                            talos_rt_object_v1 **outObject) {
  return lane && lane->heap
             ? lane->heap->allocateManagedWithoutSafepoint(
                   lane, kind, extent, alignment, runtimeDescriptor, outObject)
             : TALOS_RT_INVALID_ARGUMENT;
}

talos_rt_status
talos_rt_managed_object_access(talos_rt_object_v1 *object,
                               talos_rt_managed_kind_v1 expectedKind,
                               ManagedObjectAccess access, void *environment) {
  if (!access)
    return TALOS_RT_INVALID_ARGUMENT;
  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata)
    return TALOS_RT_INVALID_HANDLE;
  if (expectedKind != TALOS_RT_MANAGED_INVALID &&
      metadata->kind != expectedKind)
    return TALOS_RT_INVALID_HANDLE;
  ObjectLock lock(metadata);
  return access(environment, static_cast<uint8_t *>(metadata->object),
                metadata->objectSize());
}

TALOS_RT_FEATURE_HELPER talos_rt_status talos_rt_managed_object_acquire(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *object,
    talos_rt_managed_kind_v1 expectedKind, ManagedObjectLease *outLease) {
  if (!outLease || outLease->metadata)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!lane || !lane->heap || !lane->heap->activeOwner(lane))
    return TALOS_RT_INVALID_LIFECYCLE;
  ObjectMetadata *metadata = nullptr;
  {
    std::shared_lock<std::shared_mutex> lock(metadataRegistryMutex);
    metadata = registeredObject(object, lane->heap);
    if (!metadata || (expectedKind != TALOS_RT_MANAGED_INVALID &&
                      metadata->kind != expectedKind))
      return TALOS_RT_INVALID_HANDLE;
  }
  uint32_t ticket =
      metadata->nextTicket.fetch_add(1, std::memory_order_relaxed);
  while (metadata->servingTicket.load(std::memory_order_acquire) != ticket)
    std::this_thread::yield();
  if (metadata->object != object || metadata->heap != lane->heap ||
      !metadata->allocated.load(std::memory_order_acquire) ||
      (expectedKind != TALOS_RT_MANAGED_INVALID &&
       metadata->kind != expectedKind)) {
    metadata->servingTicket.store(ticket + 1, std::memory_order_release);
    return TALOS_RT_INVALID_HANDLE;
  }
  outLease->metadata = metadata;
  outLease->object = static_cast<uint8_t *>(metadata->object);
  outLease->extent = metadata->objectSize();
  outLease->ticket = ticket;
  return TALOS_RT_OK;
}

TALOS_RT_FEATURE_HELPER void
talos_rt_managed_object_release(ManagedObjectLease *lease) noexcept {
  if (!lease || !lease->metadata)
    return;
  auto *metadata = static_cast<ObjectMetadata *>(lease->metadata);
  metadata->servingTicket.store(lease->ticket + 1, std::memory_order_release);
  lease->metadata = nullptr;
  lease->object = nullptr;
  lease->extent = 0;
  lease->ticket = 0;
}

talos_rt_managed_kind_v1
talos_rt_managed_object_kind(const talos_rt_object_v1 *object) noexcept {
  ObjectMetadata *metadata = metadataFor(object);
  return metadata
             ? metadata->kind
             : static_cast<talos_rt_managed_kind_v1>(TALOS_RT_MANAGED_INVALID);
}

uint64_t
talos_rt_managed_object_identity(const talos_rt_object_v1 *object) noexcept {
  ObjectMetadata *metadata = metadataFor(object);
  return metadata ? metadata->identity : 0;
}

uint64_t
talos_rt_managed_object_extent(const talos_rt_object_v1 *object) noexcept {
  ObjectMetadata *metadata = metadataFor(object);
  return metadata ? metadata->objectSize() : 0;
}

talos_rt_context *
talos_rt_managed_object_context(const talos_rt_object_v1 *object) noexcept {
  ObjectMetadata *metadata = metadataFor(object);
  return metadata && metadata->heap ? metadata->heap->ownerContext() : nullptr;
}

const talos_rt_class_descriptor_v1 *talos_rt_managed_object_class_descriptor(
    const talos_rt_object_v1 *object) noexcept {
  ObjectMetadata *metadata = metadataFor(object);
  return metadata && metadata->kind == TALOS_RT_MANAGED_CLASS
             ? metadata->descriptor
             : nullptr;
}

BuiltinClassKind
talos_rt_builtin_class_kind_unlocked(talos_rt_object_v1 *object) noexcept {
  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata)
    return BuiltinClassKind::None;
  if (metadata->kind == TALOS_RT_MANAGED_CONTAINER)
    return talos_rt_builtin_container_kind(
        static_cast<const uint8_t *>(metadata->object), metadata->extent);
  if (metadata->kind == TALOS_RT_MANAGED_CLASS)
    for (const auto *descriptor = metadata->descriptor; descriptor;
         descriptor = descriptor->base)
      if (descriptor->builtin_base_kind != TALOS_RT_BUILTIN_CLASS_NONE)
        return static_cast<BuiltinClassKind>(descriptor->builtin_base_kind);
  return BuiltinClassKind::None;
}

namespace {
talos_rt_status validateClassDescriptor(
    const talos_rt_class_descriptor_v1 *descriptor,
    const ValidatedClasses *validated,
    std::vector<const talos_rt_class_descriptor_v1 *> *pending,
    ClassLayoutValidation *sharedLayouts,
    ClassMethodValidation *sharedMethods) {
  constexpr uint32_t validFlags =
      TALOS_RT_CLASS_ABSTRACT | TALOS_RT_CLASS_INTERFACE |
      TALOS_RT_CLASS_FINAL | TALOS_RT_CLASS_WEAK_WRAPPER;
  if (!descriptor)
    return TALOS_RT_INVALID_DESIGN;

  // Stop at a validated immutable ancestor. This also avoids rewalking
  // the entire chain when registering successive subclasses.
  const talos_rt_class_descriptor_v1 *trustedBase = nullptr;
  std::unordered_set<const talos_rt_class_descriptor_v1 *> seen;
  std::vector<const talos_rt_class_descriptor_v1 *> unvalidated;
  std::vector<uint64_t> classIDs;
  for (const auto *current = descriptor; current; current = current->base) {
    if (validated) {
      auto known = validated->find(current->class_id);
      if (known != validated->end()) {
        if (known->second != current)
          return TALOS_RT_INVALID_DESIGN;
        trustedBase = current;
        break;
      }
    }
    if (!seen.insert(current).second)
      return TALOS_RT_INVALID_DESIGN;
    unvalidated.push_back(current);
    classIDs.push_back(current->class_id);
  }
  orderDescriptorRecords(classIDs, [](uint64_t id) { return id; });
  for (size_t index = 1; index < classIDs.size(); ++index)
    if (classIDs[index - 1] == classIDs[index])
      return TALOS_RT_INVALID_DESIGN;

  ClassLayoutValidation localLayouts;
  ClassLayoutValidation &layouts =
      sharedLayouts ? *sharedLayouts : localLayouts;
  ClassMethodValidation localMethods;
  ClassMethodValidation &methods =
      sharedMethods ? *sharedMethods : localMethods;
  if (trustedBase && !methods.lookup(trustedBase))
    return TALOS_RT_INVALID_DESIGN;
  for (auto iterator = unvalidated.rbegin(); iterator != unvalidated.rend();
       ++iterator) {
    const auto *current = *iterator;
    const auto *base = current->base;
    if (current->version != TALOS_RT_VERSION || current->class_id == 0 ||
        current->instance_size < sizeof(current) ||
        !validPowerOfTwo(current->instance_alignment) ||
        current->instance_alignment > 16 ||
        (current->flags & ~validFlags) != 0 ||
        (current->interface_count == 0) != (current->interfaces == nullptr) ||
        (current->method_count == 0) != (current->methods == nullptr) ||
        (current->direct_method_count == 0) !=
            (current->direct_methods == nullptr) ||
        (current->debug_name_size == 0) != (current->debug_name == nullptr) ||
        (current->copy_reset_count == 0) != (current->copy_resets == nullptr) ||
        (base && ((base->flags & TALOS_RT_CLASS_FINAL) != 0 ||
                  current->instance_size < base->instance_size ||
                  current->instance_alignment < base->instance_alignment)))
      return TALOS_RT_INVALID_DESIGN;
    for (uint64_t index = 0; index != current->direct_method_count; ++index) {
      const auto &method = current->direct_methods[index];
      if (method.bytecode_function == TALOS_RT_METHOD_NO_BYTECODE ||
          (method.flags & ~(TALOS_RT_METHOD_STATIC | TALOS_RT_METHOD_TASK)) !=
              0 ||
          ((method.flags & TALOS_RT_METHOD_TASK) ? !method.native_sync_entry
                                                 : !method.native_entry) ||
          (index && current->direct_methods[index - 1].bytecode_function >=
                        method.bytecode_function))
        return TALOS_RT_INVALID_DESIGN;
    }
    const TraceHandleIndex *currentHandles = layouts.get(current->layout);
    if (!currentHandles ||
        (!currentHandles->empty() &&
         currentHandles->first().offset < sizeof(void *)) ||
        (current->layout && current->layout->size != current->instance_size))
      return TALOS_RT_INVALID_DESIGN;
    if (current->builtin_base_reserved != 0 ||
        current->builtin_base_kind > TALOS_RT_BUILTIN_CLASS_SEMAPHORE)
      return TALOS_RT_INVALID_DESIGN;
    if (current->builtin_base_kind == TALOS_RT_BUILTIN_CLASS_NONE) {
      if (current->builtin_base_offset != 0)
        return TALOS_RT_INVALID_DESIGN;
    } else {
      if (base ||
          (current->flags &
           (TALOS_RT_CLASS_INTERFACE | TALOS_RT_CLASS_WEAK_WRAPPER)) != 0 ||
          current->builtin_base_offset < sizeof(void *) ||
          current->builtin_base_offset % alignof(talos_rt_managed_word_v1) ||
          !checkedRange(current->builtin_base_offset,
                        sizeof(talos_rt_managed_word_v1),
                        current->instance_size))
        return TALOS_RT_INVALID_DESIGN;
      auto payload = currentHandles->find(current->builtin_base_offset);
      uint32_t expectedSlot =
          current->builtin_base_kind == TALOS_RT_BUILTIN_CLASS_MAILBOX
              ? TALOS_RT_MANAGED_SLOT_MAILBOX
              : TALOS_RT_MANAGED_SLOT_SEMAPHORE;
      if (!payload || payload->kind != TALOS_RT_TRACE_STRONG ||
          payload->slotKind != expectedSlot)
        return TALOS_RT_INVALID_DESIGN;
    }
    if (base) {
      const TraceHandleIndex *baseHandles = layouts.get(base->layout);
      if (!baseHandles)
        return TALOS_RT_INVALID_DESIGN;
      if (current->layout != base->layout) {
        bool embedsBase = false;
        if (current->layout)
          for (uint64_t index = 0; index != current->layout->entry_count;
               ++index) {
            const auto &entry = current->layout->entries[index];
            bool inherited = entry.kind == TALOS_RT_TRACE_EMBEDDED &&
                             entry.offset == 0 && entry.count == 1 &&
                             entry.child_layout == base->layout;
            if (!inherited && entry.offset < base->instance_size)
              return TALOS_RT_INVALID_DESIGN;
            embedsBase |= inherited;
          }
        if (!baseHandles->empty() && !embedsBase)
          return TALOS_RT_INVALID_DESIGN;
      }
    }
    if (!methods.get(current) ||
        !validateRandomLayout(current, *currentHandles))
      return TALOS_RT_INVALID_DESIGN;
    for (uint64_t index = 0; index != current->copy_reset_count; ++index) {
      const talos_rt_byte_range_v1 &range = current->copy_resets[index];
      if (range.size == 0 || range.offset < sizeof(void *) ||
          range.size > current->instance_size ||
          range.offset > current->instance_size - range.size)
        return TALOS_RT_INVALID_DESIGN;
    }
    if ((current->flags & TALOS_RT_CLASS_WEAK_WRAPPER) != 0 &&
        (currentHandles->empty() ||
         currentHandles->first().offset != sizeof(talos_rt_managed_word_v1) ||
         currentHandles->first().kind != TALOS_RT_TRACE_WEAK))
      return TALOS_RT_INVALID_DESIGN;
  }
  if (pending)
    *pending = std::move(unvalidated);
  return TALOS_RT_OK;
}
} // namespace

extern "C" talos_rt_status
talos_rt_v1_class_validate(const talos_rt_class_descriptor_v1 *descriptor) {
  // Validation now builds bounded-width indexes; exceptions must not cross
  // the C ABI, including failures while validating untrusted metadata.
  return guarded(nullptr, [&] { return validateClassDescriptor(descriptor); });
}

extern "C" talos_rt_status
talos_rt_v1_gc_lane_create(talos_rt_context *context,
                           talos_rt_gc_lane_v1 **outLane) {
  ManagedHeap *heap = heapFor(context);
  if (!heap)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] { return heap->createLane(outLane); });
}

extern "C" talos_rt_status
talos_rt_v1_gc_lane_destroy(talos_rt_gc_lane_v1 *lane) {
  return lane && lane->heap ? lane->heap->destroyLane(lane)
                            : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status
talos_rt_v1_gc_lane_enter(talos_rt_gc_lane_v1 *lane) {
  return lane && lane->heap ? lane->heap->enter(lane)
                            : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status
talos_rt_v1_gc_lane_leave(talos_rt_gc_lane_v1 *lane) {
  return lane && lane->heap ? lane->heap->leave(lane)
                            : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status talos_rt_v1_gc_safepoint(talos_rt_gc_lane_v1 *lane) {
  return lane && lane->heap ? lane->heap->poll(lane)
                            : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_gc_lane_v1 *
talos_rt_v1_gc_current_lane(talos_rt_context *context) {
  ManagedHeap *heap = heapFor(context);
  if (!heap)
    return nullptr;
  // A lane a scheduler run holds between scopes is not current: callers
  // between activations get no lane, as when the run does not hold one.
  talos_rt_gc_lane_v1 *lane = nullptr;
  if (lastExecutionLane.heap == heap &&
      lastExecutionLane.heapID == heap->identity())
    lane = lastExecutionLane.lane;
  else
    for (ThreadExecutionLane &entry : executionLanes)
      if (entry.heap == heap && entry.heapID == heap->identity())
        lane = entry.lane;
  return lane && heap->activeOwner(lane) && lane->scopeDepth != 0 ? lane
                                                                  : nullptr;
}

extern "C" talos_rt_status talos_rt_v1_gc_root_push(talos_rt_gc_lane_v1 *lane,
                                                    talos_rt_gc_root_v1 *root,
                                                    talos_rt_object_v1 **slot) {
  return lane && lane->heap ? lane->heap->pushRoot(lane, root, slot)
                            : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status talos_rt_v1_gc_root_pop(talos_rt_gc_lane_v1 *lane,
                                                   talos_rt_gc_root_v1 *root) {
  return lane && lane->heap ? lane->heap->popRoot(lane, root)
                            : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status
talos_rt_v1_gc_root_range_push(talos_rt_gc_lane_v1 *lane,
                               talos_rt_gc_root_range_v1 *range,
                               talos_rt_object_v1 **slots, uint64_t count) {
  return lane && lane->heap
             ? lane->heap->pushRootRange(lane, range, slots, count)
             : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status
talos_rt_v1_gc_root_range_pop(talos_rt_gc_lane_v1 *lane,
                              talos_rt_gc_root_range_v1 *range) {
  return lane && lane->heap ? lane->heap->popRootRange(lane, range)
                            : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status
talos_rt_v1_gc_managed_root_push(talos_rt_gc_lane_v1 *lane,
                                 talos_rt_gc_managed_root_v1 *root,
                                 talos_rt_managed_word_v1 *slot) {
  return lane && lane->heap ? lane->heap->pushManagedRoot(lane, root, slot)
                            : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status
talos_rt_v1_gc_managed_root_pop(talos_rt_gc_lane_v1 *lane,
                                talos_rt_gc_managed_root_v1 *root) {
  return lane && lane->heap ? lane->heap->popManagedRoot(lane, root)
                            : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status talos_rt_v1_gc_managed_root_range_push(
    talos_rt_gc_lane_v1 *lane, talos_rt_gc_managed_root_range_v1 *range,
    talos_rt_managed_word_v1 *slots, uint64_t count) {
  return lane && lane->heap
             ? lane->heap->pushManagedRootRange(lane, range, slots, count)
             : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status talos_rt_v1_gc_managed_root_range_pop(
    talos_rt_gc_lane_v1 *lane, talos_rt_gc_managed_root_range_v1 *range) {
  return lane && lane->heap ? lane->heap->popManagedRootRange(lane, range)
                            : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_managed_word_v1
talos_rt_v1_gc_candidate_root(talos_rt_context *context,
                              talos_rt_managed_word_v1 word,
                              talos_rt_managed_root_kind_mask_v1 allowedKinds) {
  if ((allowedKinds & TALOS_RT_MANAGED_ROOT_KIND_STRING) != 0 &&
      validImmediateManagedWord(word))
    return word;
  ManagedHeap *heap = heapFor(context);
  return heap && candidateRootMetadata(heap, word, allowedKinds) ? word : 0;
}

extern "C" talos_rt_status
talos_rt_v1_gc_static_root_register(talos_rt_context *context,
                                    talos_rt_object_v1 **slot) {
  ManagedHeap *heap = heapFor(context);
  bool activeCaller = heap && heap->hasActiveCaller();
  return heap
             ? guarded(context,
                       [&] { return heap->registerStatic(slot, activeCaller); })
             : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status talos_rt_v1_gc_candidate_static_root_register(
    talos_rt_context *context, talos_rt_managed_word_v1 *slot,
    talos_rt_managed_root_kind_mask_v1 allowedKinds) {
  ManagedHeap *heap = heapFor(context);
  bool activeCaller = heap && heap->hasActiveCaller();
  return heap ? guarded(context,
                        [&] {
                          return heap->registerCandidateStatic(
                              slot, allowedKinds, activeCaller);
                        })
              : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status
talos_rt_v1_gc_static_root_unregister(talos_rt_context *context,
                                      talos_rt_object_v1 **slot) {
  ManagedHeap *heap = heapFor(context);
  bool activeCaller = heap && heap->hasActiveCaller();
  return heap ? heap->unregisterStatic(slot, activeCaller)
              : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status talos_rt_v1_gc_pin(talos_rt_context *context,
                                              talos_rt_object_v1 *object) {
  ManagedHeap *heap = heapFor(context);
  bool activeCaller = heap && heap->hasActiveCaller();
  return heap ? heap->pin(object, activeCaller) : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status talos_rt_v1_gc_unpin(talos_rt_context *context,
                                                talos_rt_object_v1 *object) {
  ManagedHeap *heap = heapFor(context);
  bool activeCaller = heap && heap->hasActiveCaller();
  return heap ? heap->unpin(object, activeCaller) : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status talos_rt_v1_gc_collect(talos_rt_gc_lane_v1 *lane) {
  return lane && lane->heap ? lane->heap->collect(lane)
                            : TALOS_RT_INVALID_ARGUMENT;
}

namespace {
/// Collect deferred pressure where this thread runs no managed activation:
/// every live value is then in a static root, a process frame or another
/// runtime root, never in an unregistered activation. That holds when this
/// thread's lane is inactive or held across a scheduler run with no execution
/// scope open. A call from inside an activation leaves the work to the next
/// collection point. A point the schedule did not designate reclaims only
/// pressure that is due there.
talos_rt_status collectPendingAtQuiescentPoint(talos_rt_context *context,
                                               ManagedHeap *heap,
                                               bool designatedPoint) {
  if (designatedPoint ? !heap->collectionIsPending()
                      : !heap->undesignatedCollectionDue())
    return TALOS_RT_OK;
  return guarded(context, [&] {
    talos_rt_gc_lane_v1 *lane = nullptr;
    talos_rt_status status = threadExecutionLane(heap, &lane);
    if (status != TALOS_RT_OK)
      return status;
    bool entered = false;
    if (heap->activeOwner(lane)) {
      if (lane->scopeDepth != 0)
        return TALOS_RT_OK;
    } else {
      status = heap->enter(lane);
      if (status != TALOS_RT_OK)
        return status;
      entered = true;
    }
    status = heap->collect(lane);
    if (status == TALOS_RT_OK && designatedPoint)
      heap->designatedCollections.fetch_add(1, std::memory_order_relaxed);
    if (entered)
      leaveExecutionLane(lane);
    return status;
  });
}
} // namespace

uint64_t talos_rt_managed_heap_designated_collections(ManagedHeap *heap) {
  return heap ? heap->designatedCollections.load(std::memory_order_relaxed) : 0;
}

extern "C" talos_rt_status
talos_rt_v1_gc_collect_pending(talos_rt_context *context) {
  ManagedHeap *heap = heapFor(context);
  return heap ? collectPendingAtQuiescentPoint(context, heap,
                                               /*designatedPoint=*/true)
              : TALOS_RT_OK;
}

talos_rt_status
talos_rt_managed_heap_collect_between_activations(talos_rt_context *context) {
  ManagedHeap *heap = heapFor(context);
  return heap && heap->collectionIsPending()
             ? collectPendingAtQuiescentPoint(context, heap,
                                              /*designatedPoint=*/false)
             : TALOS_RT_OK;
}

void talos_rt_managed_heap_poll_collections(ManagedHeap *heap) {
  if (heap)
    heap->pollCollections();
}

bool talos_rt_managed_heap_collection_requested(ManagedHeap *heap) {
  return heap && heap->collectionIsRequested();
}

bool talos_rt_managed_heap_collections_polled(ManagedHeap *heap) {
  return heap && heap->collectionsPolled();
}

extern "C" talos_rt_status talos_rt_v1_gc_designate(talos_rt_context *context) {
  if (ManagedHeap *heap = heapFor(context))
    heap->designateCollections();
  return TALOS_RT_OK;
}

bool talos_rt_managed_heap_collections_designated(ManagedHeap *heap) {
  return heap && heap->collectionsDesignated();
}

extern "C" talos_rt_status
talos_rt_v1_gc_set_threshold(talos_rt_context *context,
                             uint64_t allocationBytes) {
  ManagedHeap *heap = heapFor(context);
  return heap ? heap->setThreshold(allocationBytes) : TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status
talos_rt_v1_gc_statistics(talos_rt_context *context,
                          talos_rt_gc_statistics_v1 *outStatistics) {
  ManagedHeap *heap = heapFor(context);
  if (!heap || !outStatistics)
    return TALOS_RT_INVALID_ARGUMENT;
  heap->statistics(*outStatistics);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_class_register(talos_rt_context *context,
                           const talos_rt_class_descriptor_v1 *descriptor) {
  if (!context || !descriptor)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto found = context->managedClasses.find(descriptor->class_id);
    if (found != context->managedClasses.end())
      return found->second == descriptor ? TALOS_RT_OK
                                         : TALOS_RT_INVALID_DESIGN;
    auto cache = context->managedClassValidation;
    if (!cache)
      cache = std::make_shared<ManagedClassValidationCache>();
    struct LayoutTransaction {
      ClassLayoutValidation &layouts;
      ClassMethodValidation &methods;
      bool committed = false;
      ~LayoutTransaction() {
        if (!committed) {
          layouts.rollback();
          methods.rollback();
        }
      }
      void commit() {
        layouts.commit();
        methods.commit();
        committed = true;
      }
    } transaction{cache->layouts, cache->methods};
    std::vector<const talos_rt_class_descriptor_v1 *> pending;
    talos_rt_status status =
        validateClassDescriptor(descriptor, &cache->classes, &pending,
                                &cache->layouts, &cache->methods);
    if (status != TALOS_RT_OK)
      return status == TALOS_RT_INVALID_DESIGN ? TALOS_RT_INVALID_ARGUMENT
                                               : status;
    // Stage allocations before publishing the registration. A failed call
    // must not retain pointers to descriptors the caller is free to discard.
    ValidatedClasses additions;
    for (const auto *current : pending)
      additions.emplace(current->class_id, current);
    size_t needed = cache->classes.size() + additions.size();
    // reserve(size + 1) on every registration would force repeated rehashes.
    // Grow geometrically, while staging enough buckets for a no-allocation
    // node merge after the registration has been published.
    if (needed > cache->classes.bucket_count())
      cache->classes.reserve(
          std::max(needed, cache->classes.bucket_count() * 2));
    context->managedClasses.emplace(descriptor->class_id, descriptor);
    cache->classes.merge(additions);
    transaction.commit();
    context->managedClassValidation = std::move(cache);
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status
talos_rt_v1_random_graph_discover(talos_rt_gc_lane_v1 *lane,
                                  talos_rt_object_v1 *root,
                                  talos_rt_random_graph_v1 **outGraph) {
  if (!outGraph)
    return TALOS_RT_INVALID_ARGUMENT;
  *outGraph = nullptr;
  if (!lane || !lane->heap || !lane->heap->activeOwner(lane) || !root)
    return TALOS_RT_INVALID_ARGUMENT;
  ObjectMetadata *rootMetadata = metadataFor(root);
  if (!rootMetadata || rootMetadata->heap != lane->heap ||
      rootMetadata->kind != TALOS_RT_MANAGED_CLASS)
    return TALOS_RT_INVALID_HANDLE;

  std::unique_ptr<talos_rt_random_graph_v1> graph;
  TALOS_RT_TRY { graph = std::make_unique<talos_rt_random_graph_v1>(); }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
  graph->context = lane->context;
  std::unordered_set<uint64_t> seen;
  auto rollback = [&] {
    for (const auto &binding : graph->objects)
      (void)lane->heap->unpin(binding.object, /*activeCaller=*/true);
    graph->objects.clear();
  };
  auto append =
      [&](talos_rt_object_v1 *object,
          const talos_rt_class_descriptor_v1 *descriptor) -> talos_rt_status {
    talos_rt_status status = lane->heap->pin(object, /*activeCaller=*/true);
    if (status != TALOS_RT_OK)
      return status;
    TALOS_RT_TRY { graph->objects.push_back({object, descriptor}); }
    TALOS_RT_CATCH_ALL {
      (void)lane->heap->unpin(object, /*activeCaller=*/true);
      TALOS_RT_RETHROW;
    }
    return TALOS_RT_OK;
  };

  TALOS_RT_TRY {
    seen.insert(rootMetadata->identity);
    talos_rt_status status = append(root, rootMetadata->descriptor);
    if (status != TALOS_RT_OK)
      return status;
    for (size_t cursor = 0; cursor != graph->objects.size(); ++cursor) {
      const auto &binding = graph->objects[cursor];
      talos_rt_object_v1 *object = binding.object;
      ObjectMetadata *metadata = metadataFor(object);
      if (!metadata || metadata->heap != lane->heap ||
          metadata->kind != TALOS_RT_MANAGED_CLASS ||
          metadata->descriptor != binding.descriptor) {
        rollback();
        return TALOS_RT_INVALID_HANDLE;
      }
      std::vector<const talos_rt_class_descriptor_v1 *> hierarchy;
      for (const talos_rt_class_descriptor_v1 *descriptor =
               metadata->descriptor;
           descriptor; descriptor = descriptor->base)
        hierarchy.push_back(descriptor);
      for (auto descriptorIt = hierarchy.rbegin();
           descriptorIt != hierarchy.rend(); ++descriptorIt) {
        const talos_rt_class_descriptor_v1 *descriptor = *descriptorIt;
        const talos_rt_random_layout_v1 *random = descriptor->random_layout;
        if (!random)
          continue;
        for (uint64_t index = 0; index != random->variable_count; ++index) {
          const talos_rt_random_variable_v1 &variable =
              random->variables[index];
          uint64_t mode = 0;
          {
            ObjectLock lock(metadata);
            const uint8_t *bytes = reinterpret_cast<const uint8_t *>(object);
            std::memcpy(&mode, bytes + variable.mode_offset, sizeof(mode));
          }
          if ((mode & variable.mode_mask) == 0)
            graph->variables.push_back({object, &variable});
        }
        for (uint64_t index = 0; index != random->edge_count; ++index) {
          const talos_rt_random_edge_v1 &edge = random->edges[index];
          uint64_t mode = 0;
          talos_rt_managed_word_v1 childWord = 0;
          {
            ObjectLock lock(metadata);
            const uint8_t *bytes = reinterpret_cast<const uint8_t *>(object);
            std::memcpy(&mode, bytes + edge.mode_offset, sizeof(mode));
            std::memcpy(&childWord, bytes + edge.handle_offset,
                        sizeof(childWord));
          }
          talos_rt_object_v1 *child = managedWordObject(childWord);
          if (childWord != talos_rt_managed_word_from_object(child)) {
            rollback();
            return TALOS_RT_INVALID_HANDLE;
          }
          if ((mode & edge.mode_mask) != 0 || !child)
            continue;
          ObjectMetadata *childMetadata = metadataFor(child);
          if (!childMetadata || childMetadata->heap != lane->heap ||
              childMetadata->kind != TALOS_RT_MANAGED_CLASS) {
            rollback();
            return TALOS_RT_INVALID_HANDLE;
          }
          if (!seen.insert(childMetadata->identity).second)
            continue;
          status = append(child, childMetadata->descriptor);
          if (status != TALOS_RT_OK) {
            rollback();
            return status;
          }
        }
      }
    }
    *outGraph = graph.release();
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    rollback();
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    rollback();
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

extern "C" void
talos_rt_v1_random_graph_destroy(talos_rt_random_graph_v1 *graph) {
  if (!graph)
    return;
  for (const auto &binding : graph->objects)
    (void)talos_rt_v1_gc_unpin(graph->context, binding.object);
  delete graph;
}

extern "C" uint64_t
talos_rt_v1_random_graph_size(const talos_rt_random_graph_v1 *graph) {
  return graph ? graph->objects.size() : 0;
}

extern "C" talos_rt_object_v1 *
talos_rt_v1_random_graph_object(const talos_rt_random_graph_v1 *graph,
                                uint64_t index) {
  return graph && index < graph->objects.size() ? graph->objects[index].object
                                                : nullptr;
}

extern "C" const talos_rt_class_descriptor_v1 *
talos_rt_v1_random_graph_object_descriptor(
    const talos_rt_random_graph_v1 *graph, uint64_t index) {
  return graph && index < graph->objects.size()
             ? graph->objects[index].descriptor
             : nullptr;
}

extern "C" uint64_t
talos_rt_v1_random_graph_variable_count(const talos_rt_random_graph_v1 *graph) {
  return graph ? graph->variables.size() : 0;
}

extern "C" talos_rt_status talos_rt_v1_random_graph_variable(
    const talos_rt_random_graph_v1 *graph, uint64_t index,
    talos_rt_object_v1 **outObject,
    const talos_rt_random_variable_v1 **outVariable) {
  if (!outObject || !outVariable)
    return TALOS_RT_INVALID_ARGUMENT;
  *outObject = nullptr;
  *outVariable = nullptr;
  if (!graph || index >= graph->variables.size())
    return TALOS_RT_INVALID_ARGUMENT;
  const talos_rt_random_graph_v1::VariableBinding &binding =
      graph->variables[index];
  *outObject = binding.object;
  *outVariable = binding.variable;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_random_graph_resolve_variable(
    const talos_rt_random_graph_v1 *graph, uint64_t originIndex,
    const talos_rt_random_variable_reference_v1 *reference,
    talos_rt_object_v1 **outObject,
    const talos_rt_random_variable_v1 **outVariable, uint64_t *outGraphIndex) {
  if (!outObject || !outVariable || !outGraphIndex)
    return TALOS_RT_INVALID_ARGUMENT;
  *outObject = nullptr;
  *outVariable = nullptr;
  *outGraphIndex = UINT64_MAX;
  if (!graph || originIndex >= graph->objects.size() || !reference ||
      (reference->handle_count == 0) !=
          (reference->handle_offsets == nullptr) ||
      reference->bit_width == 0 ||
      (reference->flags & ~kRandomVariableFlags) != 0)
    return TALOS_RT_INVALID_ARGUMENT;

  talos_rt_object_v1 *object = graph->objects[originIndex].object;
  for (uint64_t index = 0; index != reference->handle_count; ++index) {
    ObjectMetadata *metadata = metadataFor(object);
    uint64_t offset = reference->handle_offsets[index];
    if (!metadata || !metadata->heap ||
        metadata->heap->ownerContext() != graph->context ||
        metadata->kind != TALOS_RT_MANAGED_CLASS || !metadata->descriptor ||
        !layoutHasStrongHandleAt(metadata->descriptor->layout, 0, offset,
                                 TALOS_RT_MANAGED_SLOT_CLASS))
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_managed_word_v1 nextWord = 0;
    {
      ObjectLock lock(metadata);
      const uint8_t *bytes = reinterpret_cast<const uint8_t *>(object);
      std::memcpy(&nextWord, bytes + offset, sizeof(nextWord));
    }
    talos_rt_object_v1 *next = managedWordObject(nextWord);
    if (nextWord != talos_rt_managed_word_from_object(next))
      return TALOS_RT_INVALID_HANDLE;
    if (!next)
      return TALOS_RT_INVALID_HANDLE;
    ObjectMetadata *nextMetadata = metadataFor(next);
    if (!nextMetadata || !nextMetadata->heap ||
        nextMetadata->heap->ownerContext() != graph->context ||
        nextMetadata->kind != TALOS_RT_MANAGED_CLASS)
      return TALOS_RT_INVALID_HANDLE;
    object = next;
  }

  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata || !metadata->heap ||
      metadata->heap->ownerContext() != graph->context ||
      metadata->kind != TALOS_RT_MANAGED_CLASS || !metadata->descriptor)
    return TALOS_RT_INVALID_HANDLE;
  bool activeObject = false;
  for (const auto &binding : graph->objects)
    if (binding.object == object) {
      activeObject = true;
      break;
    }
  if (!activeObject)
    return TALOS_RT_INVALID_HANDLE;
  const talos_rt_random_variable_v1 *resolved = nullptr;
  for (const talos_rt_class_descriptor_v1 *descriptor = metadata->descriptor;
       descriptor && !resolved; descriptor = descriptor->base) {
    const talos_rt_random_layout_v1 *random = descriptor->random_layout;
    if (!random)
      continue;
    for (uint64_t index = 0; index != random->variable_count; ++index) {
      const talos_rt_random_variable_v1 &candidate = random->variables[index];
      if (candidate.value_offset == reference->value_offset &&
          candidate.bit_width == reference->bit_width &&
          candidate.flags == reference->flags) {
        resolved = &candidate;
        break;
      }
    }
  }
  if (!resolved)
    return TALOS_RT_INVALID_ARGUMENT;

  for (uint64_t index = 0; index != graph->variables.size(); ++index) {
    const auto &binding = graph->variables[index];
    if (binding.object == object && binding.variable == resolved) {
      *outGraphIndex = index;
      break;
    }
  }
  *outObject = object;
  *outVariable = resolved;
  return TALOS_RT_OK;
}

namespace {

bool traceLayoutsEquivalent(const talos_rt_trace_layout_v1 *left,
                            const talos_rt_trace_layout_v1 *right) {
  if (left == right)
    return true;
  if (!left || !right || left->version != right->version ||
      left->reserved != right->reserved || left->size != right->size ||
      left->alignment != right->alignment ||
      left->entry_count != right->entry_count)
    return false;
  for (uint64_t index = 0; index != left->entry_count; ++index) {
    const auto &a = left->entries[index];
    const auto &b = right->entries[index];
    if (a.offset != b.offset || a.stride != b.stride || a.count != b.count ||
        a.kind != b.kind || a.slot_kind != b.slot_kind ||
        !traceLayoutsEquivalent(a.child_layout, b.child_layout))
      return false;
  }
  return true;
}

bool elementTypesEquivalent(const talos_rt_element_type_v1 *left,
                            const talos_rt_element_type_v1 *right) {
  return left == right ||
         (left && right && left->version == right->version &&
          left->kind == right->kind && left->type_id == right->type_id &&
          left->flags == right->flags && left->reserved == right->reserved &&
          left->value_size == right->value_size &&
          left->alignment == right->alignment &&
          left->bit_width == right->bit_width &&
          traceLayoutsEquivalent(left->trace, right->trace) &&
          (left->default_image == right->default_image ||
           (left->default_image && right->default_image &&
            std::memcmp(
                left->default_image, right->default_image,
                static_cast<size_t>(
                    left->value_size *
                    ((left->flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1))) ==
                0)));
}

} // namespace

namespace {
talos_rt_status
validateElementTypeDescriptor(const talos_rt_element_type_v1 *descriptor) {
  constexpr uint32_t validFlags =
      TALOS_RT_ELEMENT_FOUR_STATE | TALOS_RT_ELEMENT_SIGNED;
  if (!descriptor || descriptor->version != TALOS_RT_VERSION ||
      descriptor->type_id == 0 || descriptor->reserved != 0 ||
      descriptor->kind < TALOS_RT_ELEMENT_BITS ||
      descriptor->kind > TALOS_RT_ELEMENT_EVENT ||
      (descriptor->flags & ~validFlags) != 0 || descriptor->value_size == 0 ||
      descriptor->value_size > UINT64_MAX - 64 ||
      !validPowerOfTwo(descriptor->alignment) || descriptor->alignment > 16 ||
      descriptor->value_size % descriptor->alignment != 0 ||
      ((descriptor->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0 &&
       descriptor->value_size > UINT64_MAX / 2))
    return TALOS_RT_INVALID_DESIGN;
  // All managed element kinds occupy the fixed-width managed-word ABI. Heap
  // objects use tag zero; strings may use an immediate tagged encoding.
  bool objectHandleKind = descriptor->kind == TALOS_RT_ELEMENT_CLASS_HANDLE ||
                          descriptor->kind == TALOS_RT_ELEMENT_CONTAINER_HANDLE;
  bool stringKind = descriptor->kind == TALOS_RT_ELEMENT_STRING;
  uint64_t handleSize = sizeof(talos_rt_managed_word_v1);
  if ((objectHandleKind || stringKind) &&
      (descriptor->value_size != handleSize || descriptor->bit_width != 0 ||
       !descriptor->trace))
    return TALOS_RT_INVALID_DESIGN;
  if ((descriptor->kind == TALOS_RT_ELEMENT_REAL ||
       descriptor->kind == TALOS_RT_ELEMENT_CLASS_HANDLE ||
       descriptor->kind == TALOS_RT_ELEMENT_STRING ||
       descriptor->kind == TALOS_RT_ELEMENT_CONTAINER_HANDLE ||
       descriptor->kind == TALOS_RT_ELEMENT_EVENT) &&
      (descriptor->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0)
    return TALOS_RT_INVALID_DESIGN;
  if ((descriptor->kind == TALOS_RT_ELEMENT_BITS ||
       descriptor->kind == TALOS_RT_ELEMENT_LOGIC) &&
      (descriptor->bit_width == 0 || descriptor->value_size > UINT64_MAX / 8 ||
       descriptor->bit_width > descriptor->value_size * 8))
    return TALOS_RT_INVALID_DESIGN;
  if (descriptor->trace) {
    TraceLayoutValidation validation;
    if (descriptor->trace->size != descriptor->value_size ||
        !validation.validate(descriptor->trace, descriptor->value_size) ||
        validation.hasWeakHandles(descriptor->trace))
      return TALOS_RT_INVALID_DESIGN;
  }
  return TALOS_RT_OK;
}

} // namespace

extern "C" talos_rt_status
talos_rt_v1_element_type_validate(const talos_rt_element_type_v1 *descriptor) {
  return guarded(nullptr,
                 [&] { return validateElementTypeDescriptor(descriptor); });
}

extern "C" talos_rt_status
talos_rt_v1_element_type_register(talos_rt_context *context,
                                  const talos_rt_element_type_v1 *descriptor) {
  if (!context || !descriptor)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_status status = talos_rt_v1_element_type_validate(descriptor);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_INVALID_DESIGN ? TALOS_RT_INVALID_ARGUMENT
                                             : status;
  return guarded(context, [&] {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto [found, inserted] = context->managedElementTypes.try_emplace(
        descriptor->type_id, descriptor);
    return inserted || elementTypesEquivalent(found->second, descriptor)
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_DESIGN;
  });
}

extern "C" talos_rt_status
talos_rt_v1_gc_design_root_register(talos_rt_context *context,
                                    uint64_t bitOffset) {
  ManagedHeap *heap = heapFor(context);
  if (!heap || bitOffset % 64 != 0)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t word = bitOffset / 64;
  if (word >= context->stateValue.size())
    return TALOS_RT_INVALID_DESIGN;
  return guarded(context, [&] {
    return heap->registerDesignCandidate(word, TALOS_RT_MANAGED_ROOT_KIND_CLASS,
                                         heap->hasActiveCaller());
  });
}

extern "C" talos_rt_status talos_rt_v1_gc_design_candidate_root_register(
    talos_rt_context *context, uint64_t bitOffset,
    talos_rt_managed_root_kind_mask_v1 allowedKinds) {
  ManagedHeap *heap = heapFor(context);
  if (!heap || bitOffset % 64 != 0)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t word = bitOffset / 64;
  if (word >= context->stateValue.size())
    return TALOS_RT_INVALID_DESIGN;
  return guarded(context, [&] {
    return heap->registerDesignCandidate(word, allowedKinds,
                                         heap->hasActiveCaller());
  });
}

extern "C" talos_rt_status
talos_rt_v1_object_allocate(talos_rt_gc_lane_v1 *lane,
                            const talos_rt_class_descriptor_v1 *descriptor,
                            talos_rt_object_v1 **outObject) {
  if (!lane || !lane->heap)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_status status = lane->heap->allocate(lane, descriptor, outObject);
  if (talos_rt_context *context = lane->heap->ownerContext();
      talos_rt_runs_postponed(context) && status == TALOS_RT_OK)
    talos_rt_note_postponed_object(context, *outObject);
  return status;
}

/// The status of an operation that can't use `object`: a design may use a null
/// handle (IEEE 1800-2023 8.4), but anything else is a wrong argument.
static talos_rt_status invalidObjectStatus(const talos_rt_object_v1 *object) {
  return object ? TALOS_RT_INVALID_ARGUMENT : TALOS_RT_NULL_HANDLE;
}

namespace {

bool isContainer(TraceHandle handle) {
  auto kind = handle.slotKind;
  return handle.kind == TALOS_RT_TRACE_STRONG &&
         (kind == TALOS_RT_MANAGED_SLOT_CONTAINER ||
          (isCandidateSlotKind(kind) &&
           (candidateSlotMask(kind) & TALOS_RT_MANAGED_ROOT_KIND_CONTAINER)));
}

void queueSampledSlot(talos_rt_context *context, SampledObject &sample,
                      SlotKey key) {
  auto &slot = sample.containerSlots[key.second];
  if (!slot.dirty.load(std::memory_order_relaxed)) {
    context->dirtySampledContainers.push_back(key);
    slot.dirty.store(true, std::memory_order_release);
    context->preponedSlotHooks |= kPreponedSnapshotSlotHook;
  }
}

// The source still holds the old bytes. Container handles need their saved
// contents instead, even when a method has already changed them in place.
void saveSampledProperties(talos_rt_context *context, ObjectMetadata &metadata,
                           SampledObject &sample) {
  const auto *plan = metadata.samplePlan;
  if (metadata.sampleTime.load(std::memory_order_relaxed) ==
      context->schedulerTime)
    return;
  size_t size = metadata.descriptor->instance_size;
  bool packed = !sample.before && plan && plan->packedSize;
  if (!sample.before)
    sample.saved.resize(packed ? plan->packedSize : size);
  auto *bytes = sample.before ? reinterpret_cast<uint8_t *>(sample.before)
                              : sample.saved.data();
  auto *source = static_cast<const uint8_t *>(metadata.object);
  ObjectLock lock(&metadata);
  if (plan) {
    size_t cursor = 0;
    for (auto field : plan->fields) {
      std::memcpy(bytes + (packed ? cursor : field.offset),
                  source + field.offset, field.size);
      cursor += field.size;
    }
  } else {
    std::memcpy(bytes + sizeof(void *), source + sizeof(void *),
                size - sizeof(void *));
  }
  for (auto &slot : sample.containerSlots) {
    if (!slot.snapshotObject)
      continue;
    auto word = talos_rt_managed_word_from_object(slot.snapshotObject);
    std::memcpy(bytes + slot.snapshotBitOffset / 8, &word, sizeof(word));
  }
  metadata.sampleTime.store(context->schedulerTime, std::memory_order_release);
}

// Registration precedes allocation. Each range intersects or abuts all
// the fields it replaces. Count their bytes only once in the packed copy.
void addSampledRange(SampledClass &plan, uint64_t offset, uint64_t size,
                     bool traced) {
  auto &fields = plan.fields;
  auto first = std::lower_bound(fields.begin(), fields.end(), offset,
                                [](const auto &range, uint64_t start) {
                                  return range.offset + range.size < start;
                                });
  uint64_t start = offset, end = offset + size;
  bool pack = (fields.empty() || plan.packedSize) && !traced;
  auto last = first;
  while (last != fields.end() && last->offset <= end) {
    if (pack)
      plan.packedSize -= last->size;
    start = std::min(start, last->offset);
    end = std::max(end, last->offset + last->size);
    ++last;
  }
  fields.insert(fields.erase(first, last), {start, end - start});
  plan.packedSize = pack ? plan.packedSize + (end - start) : 0;
  // Spend at most as many bytes on the bit map as on the ranges.
  // For widely separated fields use the sorted ranges directly.
  if (fields.size() == 1 ||
      fields.back().offset + fields.back().size >
          8 * sizeof(talos_rt_byte_range_v1) * fields.size()) {
    plan.bytes.clear();
  } else {
    auto mark = [&](uint64_t begin, uint64_t limit) {
      plan.bytes.resize(
          std::max<size_t>(plan.bytes.size(), (limit - 1) / 64 + 1));
      while (begin < limit) {
        uint64_t count = std::min(limit - begin, 64 - begin % 64);
        plan.bytes[begin / 64] |= (UINT64_MAX >> (64 - count)) << (begin % 64);
        begin += count;
      }
    };
    if (plan.bytes.empty())
      for (auto field : fields)
        mark(field.offset, field.offset + field.size);
    else
      mark(offset, offset + size);
  }
}

// The byte index handles short stores, including those in gaps between
// fields. A wider store can reach a sampled range at either end or inside.
bool touchesSampledBytes(const SampledClass &plan, uint64_t offset,
                         uint64_t end) {
  const auto &fields = plan.fields;
  if (end <= fields.front().offset ||
      offset >= fields.back().offset + fields.back().size)
    return false;
  if (fields.size() == 1)
    return true;
  if (offset / 64 == (end - 1) / 64 && !plan.bytes.empty())
    return (plan.bytes[offset / 64] & (UINT64_MAX << (offset % 64)) &
            (UINT64_MAX >> (63 - (end - 1) % 64))) != 0;
  auto it = std::lower_bound(fields.begin(), fields.end(), offset,
                             [](const auto &range, uint64_t start) {
                               return range.offset + range.size <= start;
                             });
  return it != fields.end() && it->offset < end;
}

// A fixed array of handles is indexed directly. Separate properties can
// have gaps. Find the first slot whose last byte reaches the write.
template <typename Slots, typename Offset>
size_t firstSampledSlot(const Slots &slots, Offset byte, uint64_t offset,
                        uint64_t end) {
  constexpr uint64_t word = sizeof(talos_rt_managed_word_v1);
  if (slots.empty() || end <= byte(slots.front()) ||
      offset >= byte(slots.back()) + word)
    return slots.size();
  if (offset <= byte(slots.front()))
    return 0;
  if (byte(slots.back()) - byte(slots.front()) == (slots.size() - 1) * word)
    return (offset - byte(slots.front())) / word;
  auto first = std::lower_bound(slots.begin(), slots.end(), offset,
                                [&](const auto &slot, uint64_t start) {
                                  return byte(slot) + word <= start;
                                });
  return first - slots.begin();
}

TALOS_MANAGED_HEAP_NOINLINE talos_rt_status
saveSampledWrite(ObjectMetadata *metadata, size_t first, uint64_t end) {
  auto *context = metadata->heap->ownerContext();
  return guarded(context, [&] {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto *sample = metadata->sample.load(std::memory_order_relaxed);
    if (!sample) {
      sample = &context->sampledObjects[metadata->identity];
      sample->owner = static_cast<talos_rt_object_v1 *>(metadata->object);
      if (const auto *plan = metadata->samplePlan)
        sample->initializeSlots(plan->containers);
      metadata->sample.store(sample, std::memory_order_release);
    }
    saveSampledProperties(context, *metadata, *sample);
    const auto &slots = sample->containerSlots;
    for (size_t i = first;
         i < slots.size() && slots[i].snapshotBitOffset / 8 < end; ++i)
      queueSampledSlot(context, *sample, {metadata->identity, i});
    return TALOS_RT_OK;
  });
}

TALOS_MANAGED_HEAP_NOINLINE talos_rt_status
checkSampledWrite(ObjectMetadata *metadata, uint64_t offset, uint64_t size) {
  uint64_t end = offset + size;
  const auto *plan = metadata->samplePlan;
  bool saved = metadata->sampleTime.load(std::memory_order_acquire) ==
               metadata->heap->ownerContext()->schedulerTime;
  if (plan) {
    if (saved && plan->containers.empty())
      return TALOS_RT_OK;
    if (!saved && !touchesSampledBytes(*plan, offset, end))
      return TALOS_RT_OK;
  }
  // A scalar write can save the object before any container is queued.
  // Only the slots actually overwritten need a new capture (16.5.1).
  size_t first = 0;
  if (auto *sample = metadata->sample.load(std::memory_order_acquire)) {
    const auto &slots = sample->containerSlots;
    first = firstSampledSlot(
        slots, [](const auto &slot) { return slot.snapshotBitOffset / 8; },
        offset, end);
    if (saved) {
      while (first < slots.size() && slots[first].snapshotBitOffset / 8 < end &&
             slots[first].dirty.load(std::memory_order_acquire))
        ++first;
      if (first == slots.size() || slots[first].snapshotBitOffset / 8 >= end)
        return TALOS_RT_OK;
    }
  } else if (plan) {
    const auto &slots = plan->containers;
    first = firstSampledSlot(
        slots, [](uint64_t byte) { return byte; }, offset, end);
    if (saved && (first == slots.size() || slots[first] >= end))
      return TALOS_RT_OK;
  }
  return saveSampledWrite(metadata, first, end);
}

inline talos_rt_status beginSampledWrite(ObjectMetadata *metadata,
                                         uint64_t offset, uint64_t size) {
  if (!(metadata->hasManagedWatch.load(std::memory_order_acquire) &
        ObjectMetadata::kManagedSampled) ||
      !size)
    return TALOS_RT_OK;
  return checkSampledWrite(metadata, offset, size);
}

void sampledContainerChanged(talos_rt_context *context,
                             ObjectMetadata &container) {
  uint64_t identity = container.identity;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  auto status = guarded(context, [&] {
    auto [first, last] = context->sampledContainerOwners.equal_range(identity);
    for (; first != last; ++first) {
      auto key = first->second;
      auto &sample = context->sampledObjects.at(key.first);
      if (sample.containerSlots[key.second].dirty.load(
              std::memory_order_relaxed))
        continue;
      auto *metadata = slotPrefix(sample.owner)->metadata;
      saveSampledProperties(context, *metadata, sample);
      queueSampledSlot(context, sample, key);
    }
    // Preponed rearms this bit after taking the next copy. Other kinds
    // of watches still observe every change.
    container.hasManagedWatch.fetch_and(
        static_cast<uint8_t>(~ObjectMetadata::kSampledContainer),
        std::memory_order_release);
    return TALOS_RT_OK;
  });
  if (status != TALOS_RT_OK && context->schedulerStatus == TALOS_RT_OK)
    context->schedulerStatus = status;
}

} // namespace

extern "C" talos_rt_status
talos_rt_v1_sampled_property_register(talos_rt_context *context,
                                      uint64_t classID, uint64_t offset,
                                      uint64_t size) {
  if (!context || offset < sizeof(void *) || !size)
    return TALOS_RT_INVALID_ARGUMENT;
  return guarded(context, [&] {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto found = context->managedClasses.find(classID);
    if (found == context->managedClasses.end() ||
        !checkedRange(offset, size, found->second->instance_size))
      return TALOS_RT_INVALID_DESIGN;
    const auto *handles =
        context->managedClassValidation->layouts.get(found->second->layout);
    // Registration precedes allocation. A field keeps its offset in every
    // derived class, including through a copy of a base-typed handle.
    for (auto [id, type] : context->managedClasses) {
      auto *base = type;
      while (base && base != found->second)
        base = base->base;
      if (!base)
        continue;
      auto &plan = context->sampledClasses[type];
      bool traced = handles->overlaps(offset, size);
      addSampledRange(plan, offset, size, traced);
      if (!traced)
        continue;
      auto &slots = plan.containers;
      handles->forEach([&](TraceHandle handle) {
        if (handle.offset >= offset && handle.offset < offset + size &&
            isContainer(handle)) {
          auto pos =
              std::lower_bound(slots.begin(), slots.end(), handle.offset);
          if (pos == slots.end() || *pos != handle.offset)
            slots.insert(pos, handle.offset);
        }
      });
    }
    return TALOS_RT_OK;
  });
}

// Follow value children at capture or retirement. Trace also visits the
// back edge and identity handles. Only follow a child that names this
// parent, holding one header lock at a time.
static void watchSampledChildren(ObjectMetadata *root, bool arm) {
  using Header = talos::runtime_detail::ContainerHeader;
  struct Edge {
    ObjectMetadata *child;
    talos_rt_object_v1 *parent;
  };
  struct Walk {
    talos_rt_object_v1 *parent;
    std::vector<Edge> pending;
  } walk;
  auto visit = [](void *opaque, talos_rt_object_v1 *object) {
    auto &walk = *static_cast<Walk *>(opaque);
    auto *child = metadataFor(object);
    if (child && child->kind == TALOS_RT_MANAGED_CONTAINER &&
        child->extent == sizeof(Header))
      walk.pending.push_back({child, walk.parent});
  };
  walk.pending.push_back({root, nullptr});
  while (!walk.pending.empty()) {
    auto [current, parent] = walk.pending.back();
    walk.pending.pop_back();
    ObjectLock lock(current);
    if (parent) {
      if (static_cast<Header *>(current->object)->parentContainer != parent)
        continue;
      if (arm) {
        current->hasManagedWatch.fetch_or(ObjectMetadata::kSampledAncestor,
                                          std::memory_order_release);
      } else {
        auto flags = current->hasManagedWatch.fetch_and(
            static_cast<uint8_t>(~ObjectMetadata::kSampledAncestor),
            std::memory_order_release);
        if (flags & ObjectMetadata::kSampledContainer)
          continue;
      }
    }
    walk.parent = static_cast<talos_rt_object_v1 *>(current->object);
    talos_rt_managed_trace_runtime_object(
        current->kind, static_cast<uint8_t *>(current->object), current->extent,
        visit, &walk);
  }
}

void talos_rt_sampled_container_watch(
    talos_rt_context *context, SlotKey key,
    talos_rt_context::SampledPropertySlot &slot, uint64_t oldIdentity,
    talos_rt_object_v1 *live, bool nested) {
  auto *metadata = live ? slotPrefix(live)->metadata : nullptr;
  auto &owners = context->sampledContainerOwners;
  if (oldIdentity && (!metadata || metadata->identity != oldIdentity)) {
    auto [first, last] = owners.equal_range(oldIdentity);
    for (; first != last; ++first)
      if (first->second == key) {
        owners.erase(first);
        break;
      }
    // The old handle may have died during cloning, even if its address
    // already holds another queue (8.29).
    if (!owners.count(oldIdentity)) {
      auto *old = metadataFor(slot.watched, context->managedHeap);
      if (old && old->identity == oldIdentity) {
        auto flags = old->hasManagedWatch.fetch_and(
            static_cast<uint8_t>(~ObjectMetadata::kSampledContainer),
            std::memory_order_release);
        if (slot.nested && !(flags & ObjectMetadata::kSampledAncestor))
          watchSampledChildren(old, false);
      }
    }
  }
  slot.watched = live;
  slot.nested = nested;
  if (!metadata)
    return;
  if (metadata->identity != oldIdentity)
    owners.emplace(metadata->identity, key);
  auto previous = metadata->hasManagedWatch.fetch_or(
      ObjectMetadata::kSampledContainer, std::memory_order_release);
  if (nested && !(previous & ObjectMetadata::kSampledContainer))
    watchSampledChildren(metadata, true);
}

extern "C" talos_rt_status
talos_rt_v1_object_sampled(talos_rt_gc_lane_v1 *lane,
                           talos_rt_object_v1 *source,
                           talos_rt_object_v1 **outObject) {
  if (!outObject)
    return TALOS_RT_INVALID_ARGUMENT;
  *outObject = source;
  // The read of a property reports the null handle.
  if (!source)
    return TALOS_RT_OK;
  ObjectMetadata *metadata = metadataFor(source);
  if (!lane || !lane->heap || !metadata || metadata->heap != lane->heap ||
      metadata->kind != TALOS_RT_MANAGED_CLASS || metadata->identity == 0)
    return invalidObjectStatus(source);
  talos_rt_context *context = metadata->heap->ownerContext();
  if (!context)
    return TALOS_RT_INVALID_LIFECYCLE;
  std::unique_lock<TalosContextMutex> lock(context->mutex);
  if (!(metadata->hasManagedWatch.load(std::memory_order_acquire) &
        ObjectMetadata::kManagedSampled)) {
    // A runtime client without a compiled field list samples all properties
    // starting with this call.
    return guarded(context, [&] {
      ClassLayoutValidation layouts;
      const auto *handles = metadata->traceHandles;
      if (!handles)
        handles = layouts.get(metadata->descriptor->layout);
      if (!handles)
        return TALOS_RT_INVALID_DESIGN;
      auto &sample = context->sampledObjects[metadata->identity];
      sample.owner = source;
      std::vector<uint64_t> offsets;
      handles->forEach([&](TraceHandle handle) {
        if (isContainer(handle))
          offsets.push_back(handle.offset);
      });
      std::sort(offsets.begin(), offsets.end());
      sample.initializeSlots(offsets);
      for (size_t i = 0; i < offsets.size(); ++i)
        queueSampledSlot(context, sample, {metadata->identity, i});
      metadata->sampleTime.store(context->schedulerTime,
                                 std::memory_order_release);
      metadata->sample.store(&sample, std::memory_order_release);
      metadata->hasManagedWatch.fetch_or(ObjectMetadata::kManagedSampled,
                                         std::memory_order_release);
      slotPrefix(metadata->object)->writeHooks = 1;
      return TALOS_RT_OK;
    });
  }
  if (metadata->sampleTime.load(std::memory_order_acquire) !=
      context->schedulerTime)
    return TALOS_RT_OK;
  auto *entry = metadata->sample.load(std::memory_order_acquire);
  if (!entry || (!entry->before && entry->saved.empty()))
    return TALOS_RT_OK;
  auto &sample = *entry;
  if (!sample.before) {
    talos_rt_gc_root_v1 root{};
    auto status = lane->heap->pushRoot(lane, &root, &source);
    if (status != TALOS_RT_OK)
      return status;
    // Allocation can park this lane for a collector that needs the lock.
    // The rooted source keeps its sample alive across that safepoint.
    lock.unlock();
    talos_rt_object_v1 *image = nullptr;
    status = lane->heap->allocate(lane, metadata->descriptor, &image);
    auto popStatus = lane->heap->popRoot(lane, &root);
    if (status != TALOS_RT_OK || popStatus != TALOS_RT_OK)
      return status != TALOS_RT_OK ? status : popStatus;
    lock.lock();
    if (!sample.before) {
      auto *bytes = reinterpret_cast<uint8_t *>(image);
      if (metadata->samplePlan && metadata->samplePlan->packedSize) {
        size_t cursor = 0;
        for (auto field : metadata->samplePlan->fields) {
          std::memcpy(bytes + field.offset, sample.saved.data() + cursor,
                      field.size);
          cursor += field.size;
        }
      } else {
        std::memcpy(bytes + sizeof(void *),
                    sample.saved.data() + sizeof(void *),
                    sample.saved.size() - sizeof(void *));
        std::vector<uint8_t>().swap(sample.saved);
      }
      sample.before = image;
    }
  }
  *outObject = sample.before;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_object_shallow_copy(
    talos_rt_gc_lane_v1 *lane,
    const talos_rt_class_descriptor_v1 *staticDescriptor,
    talos_rt_object_v1 *source, talos_rt_object_v1 **outObject) {
  if (!outObject)
    return TALOS_RT_INVALID_ARGUMENT;
  *outObject = nullptr;
  if (!lane || !lane->heap || !source ||
      !talos_rt_v1_object_is_instance(source, staticDescriptor))
    return invalidObjectStatus(source);
  ObjectMetadata *sourceMetadata = metadataFor(source);
  if (!sourceMetadata || sourceMetadata->heap != lane->heap ||
      !sourceMetadata->descriptor)
    return TALOS_RT_INVALID_HANDLE;
  const talos_rt_class_descriptor_v1 *dynamicDescriptor =
      sourceMetadata->descriptor;
  talos_rt_gc_root_v1 sourceRoot{};
  talos_rt_status status = lane->heap->pushRoot(lane, &sourceRoot, &source);
  if (status != TALOS_RT_OK)
    return status;
  status = lane->heap->allocate(lane, dynamicDescriptor, outObject);
  if (status != TALOS_RT_OK) {
    (void)lane->heap->popRoot(lane, &sourceRoot);
    return status;
  }
  if (talos_rt_context *context = lane->heap->ownerContext();
      talos_rt_runs_postponed(context))
    talos_rt_note_postponed_object(context, *outObject);
  {
    ObjectLock lock(sourceMetadata);
    std::memcpy(reinterpret_cast<uint8_t *>(*outObject) + sizeof(void *),
                reinterpret_cast<const uint8_t *>(source) + sizeof(void *),
                dynamicDescriptor->instance_size - sizeof(void *));
  }
  // An embedded covergroup handle is null in the copy (IEEE 1800-2023 8.12).
  for (const auto *current = dynamicDescriptor; current;
       current = current->base)
    for (uint64_t index = 0; index != current->copy_reset_count; ++index)
      std::memset(reinterpret_cast<uint8_t *>(*outObject) +
                      current->copy_resets[index].offset,
                  0, current->copy_resets[index].size);
  // IEEE 1800-2023 8.12 copies every property variable. Object handles are
  // shared, but a container property is a value and gets its own copy.
  talos_rt_gc_root_v1 copyRoot{};
  status = lane->heap->pushRoot(lane, &copyRoot, outObject);
  if (status == TALOS_RT_OK) {
    status = talos_rt_clone_traced_containers(
        lane, reinterpret_cast<uint8_t *>(*outObject),
        dynamicDescriptor->layout);
    talos_rt_status popStatus = lane->heap->popRoot(lane, &copyRoot);
    if (status == TALOS_RT_OK)
      status = popStatus;
  }
  talos_rt_status popStatus = lane->heap->popRoot(lane, &sourceRoot);
  if (status != TALOS_RT_OK) {
    *outObject = nullptr;
    return status;
  }
  if (popStatus != TALOS_RT_OK)
    return popStatus;
  return beginSampledWrite(slotPrefix(*outObject)->metadata, sizeof(void *),
                           dynamicDescriptor->instance_size - sizeof(void *));
}

namespace {

thread_local bool publishingManagedOverride = false;

TALOS_MANAGED_HEAP_NOINLINE bool
checkManagedOverride(ObjectMetadata *metadata, uint64_t offset, uint64_t size) {
  if (publishingManagedOverride)
    return false;
  talos_rt_context *context = metadata->heap->ownerContext();
  if (!context)
    return false;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  auto object = context->managedOverrides.find(metadata->identity);
  if (object == context->managedOverrides.end() || size == 0 ||
      offset > UINT64_MAX - size)
    return false;
  uint64_t end = offset + size;
  for (const auto &[fieldOffset, state] : object->second) {
    uint64_t fieldSize =
        state.planeSize * static_cast<uint64_t>(state.fourState ? 2 : 1);
    if ((state.forceActive || state.assignActive) && fieldSize != 0 &&
        fieldOffset <= UINT64_MAX - fieldSize &&
        offset < fieldOffset + fieldSize && fieldOffset < end)
      return true;
  }
  return false;
}

inline bool managedOverrideActive(ObjectMetadata *metadata, uint64_t offset,
                                  uint64_t size) {
  return (metadata->hasManagedWatch.load(std::memory_order_acquire) &
          ObjectMetadata::kManagedOverride) &&
         checkManagedOverride(metadata, offset, size);
}

struct ManagedOverridePublication {
  ManagedOverridePublication() : previous(publishingManagedOverride) {
    publishingManagedOverride = true;
  }
  ~ManagedOverridePublication() { publishingManagedOverride = previous; }

private:
  bool previous;
};

} // namespace

static bool managedValueMutationMasked(ObjectMetadata *metadata,
                                       talos_rt_object_v1 *object) noexcept {
  if (!metadata || metadata->kind != TALOS_RT_MANAGED_CONTAINER ||
      !metadata->heap)
    return false;
  talos_rt_context *context = metadata->heap->ownerContext();
  if (!context ||
      !context->managedValueOverridePossible.load(std::memory_order_relaxed))
    return false;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    for (const auto &[identity, fields] : context->managedOverrides) {
      (void)identity;
      for (const auto &[offset, state] : fields) {
        (void)offset;
        auto contains = [&](const std::vector<talos_rt_object_v1 *> &roots) {
          return std::find(roots.begin(), roots.end(), object) != roots.end();
        };
        if ((state.forceActive && contains(state.forceRoots)) ||
            (state.assignActive && contains(state.assignRoots)))
          return true;
      }
    }
    talos_rt_managed_word_v1 word =
        static_cast<uint64_t>(reinterpret_cast<uintptr_t>(object));
    size_t limbs = std::min(
        context->stateValue.size(),
        std::max(context->forceMask.size(), context->assignMask.size()));
    for (size_t limb = 0; limb != limbs; ++limb) {
      uint64_t force =
          limb < context->forceMask.size() ? context->forceMask[limb] : 0;
      uint64_t assign =
          limb < context->assignMask.size() ? context->assignMask[limb] : 0;
      if ((force == UINT64_MAX || assign == UINT64_MAX) &&
          context->stateValue[limb] == word)
        return true;
    }
  }
  TALOS_RT_CATCH_ALL {
    // Runtime mutation entry points are noexcept across this internal query.
  }
  return false;
}

bool talos_rt_managed_value_mutation_masked(
    talos_rt_object_v1 *object) noexcept {
  return managedValueMutationMasked(metadataFor(object), object);
}

talos_rt_status talos_rt_mutate_owned_container(talos_rt_gc_lane_v1 *lane,
                                                talos_rt_object_v1 *container,
                                                ManagedObjectAccess access,
                                                void *environment,
                                                bool &watched) {
  watched = false;
  if (!lane || !lane->heap || !container || !access)
    return TALOS_RT_INVALID_ARGUMENT;
  ObjectMetadata *metadata = metadataFor(container, lane->heap);
  if (!metadata)
    return TALOS_RT_INVALID_HANDLE;
  if (managedValueMutationMasked(metadata, container))
    return TALOS_RT_OK;
  if (!lane->heap->activeOwner(lane))
    return TALOS_RT_INVALID_ARGUMENT;
  if (metadata->kind != TALOS_RT_MANAGED_CONTAINER)
    return TALOS_RT_INVALID_HANDLE;
  talos_rt_status status;
  {
    ObjectLock lock(metadata);
    status = access(environment, static_cast<uint8_t *>(metadata->object),
                    metadata->extent);
  }
  uint8_t watchFlags =
      metadata->hasManagedWatch.load(std::memory_order_acquire);
  if (watchFlags == 0) [[likely]] {
    watched = false;
  } else if (watchFlags & (ObjectMetadata::kManagedWatchDirect |
                           ObjectMetadata::kSampledContainer |
                           ObjectMetadata::kSampledAncestor |
                           ObjectMetadata::kManagedWatchElement)) {
    watched = true;
  } else {
    talos_rt_context *context = lane->heap->ownerContext();
    watched = context != nullptr &&
              context->containerWatchCount.load(std::memory_order_acquire) != 0;
  }
  return status;
}

extern "C" talos_rt_status talos_rt_v1_object_read(talos_rt_object_v1 *object,
                                                   uint64_t offset, void *data,
                                                   uint64_t size) {
  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata || metadata->kind != TALOS_RT_MANAGED_CLASS ||
      (!data && size != 0) ||
      !checkedRange(offset, size, metadata->descriptor->instance_size))
    return invalidObjectStatus(object);
  ObjectLock lock(metadata);
  std::memcpy(data, reinterpret_cast<uint8_t *>(object) + offset, size);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_object_write(talos_rt_object_v1 *object,
                                                    uint64_t offset,
                                                    const void *data,
                                                    uint64_t size) {
  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata || metadata->kind != TALOS_RT_MANAGED_CLASS ||
      (!data && size != 0) || offset < sizeof(void *) ||
      !checkedRange(offset, size, metadata->descriptor->instance_size) ||
      !validateObjectHandleWrite(*metadata, offset, size,
                                 static_cast<const uint8_t *>(data)))
    return invalidObjectStatus(object);
  if (managedOverrideActive(metadata, offset, size))
    return TALOS_RT_OK;
  if (auto status = beginSampledWrite(metadata, offset, size);
      status != TALOS_RT_OK)
    return status;
  bool changed = false;
  {
    ObjectLock lock(metadata);
    uint8_t *destination = reinterpret_cast<uint8_t *>(object) + offset;
    changed = size != 0 && std::memcmp(destination, data, size) != 0;
    std::memcpy(destination, data, size);
  }
  if (changed && (metadata->hasManagedWatch.load(std::memory_order_acquire) &
                  ObjectMetadata::kManagedWatchDirect))
    talos_rt_notify_managed_watch(object, TALOS_RT_MANAGED_WATCH_FIELD, offset,
                                  size);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_object_bits_insert(talos_rt_object_v1 *object, uint64_t offset,
                               uint64_t fieldBitWidth, int64_t lowBit,
                               uint32_t valid, uint64_t replacement,
                               uint32_t replacementWidth) {
  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata || metadata->kind != TALOS_RT_MANAGED_CLASS ||
      offset < sizeof(void *) || fieldBitWidth == 0 ||
      fieldBitWidth > static_cast<uint64_t>(INT64_MAX) ||
      replacementWidth == 0 || replacementWidth > 64 || valid > 1 ||
      !checkedRange(offset, (fieldBitWidth + 7) / 8,
                    metadata->descriptor->instance_size) ||
      talos::runtime_detail::layoutOverlapsHandle(
          metadata->descriptor->layout, 0, offset, (fieldBitWidth + 7) / 8))
    return invalidObjectStatus(object);
  if (!valid)
    return TALOS_RT_OK;
  if (managedOverrideActive(metadata, offset, (fieldBitWidth + 7) / 8))
    return TALOS_RT_OK;
  if (lowBit < -static_cast<int64_t>(replacementWidth - 1) ||
      lowBit >= static_cast<int64_t>(fieldBitWidth))
    return TALOS_RT_INVALID_ARGUMENT;
  if (metadata->hasManagedWatch.load(std::memory_order_acquire) &
      ObjectMetadata::kManagedSampled) {
    uint64_t first = lowBit < 0 ? 0 : uint64_t(lowBit) / 8;
    uint64_t end = std::min(fieldBitWidth, uint64_t(lowBit) + replacementWidth);
    if (auto status =
            checkSampledWrite(metadata, offset + first, (end + 7) / 8 - first);
        status != TALOS_RT_OK)
      return status;
  }
  bool changed = false;
  {
    ObjectLock lock(metadata);
    uint8_t *destination = reinterpret_cast<uint8_t *>(object) + offset;
    for (uint32_t sourceBit = 0; sourceBit != replacementWidth; ++sourceBit) {
      int64_t targetBit = lowBit + sourceBit;
      if (targetBit < 0 || static_cast<uint64_t>(targetBit) >= fieldBitWidth)
        continue;
      uint8_t &byte = destination[static_cast<uint64_t>(targetBit) / 8];
      uint8_t mask = uint8_t{1} << (static_cast<unsigned>(targetBit) % 8);
      uint8_t updated =
          (replacement >> sourceBit) & 1 ? byte | mask : byte & ~mask;
      changed |= updated != byte;
      byte = updated;
    }
  }
  if (changed && (metadata->hasManagedWatch.load(std::memory_order_acquire) &
                  ObjectMetadata::kManagedWatchDirect))
    talos_rt_notify_managed_watch(object, TALOS_RT_MANAGED_WATCH_FIELD, offset,
                                  (fieldBitWidth + 7) / 8);
  return TALOS_RT_OK;
}

// The write covers part of one property: `size` bytes, of which the first
// `whole` ones are replaced completely. Handles must lie in those. It visits
// the handles in that part only, so that its cost does not depend on the size
// of the property.
static bool validateHandleSlice(const ObjectMetadata &metadata, uint64_t offset,
                                uint64_t size, uint64_t whole,
                                const uint8_t *data) {
  constexpr uint64_t wordSize = sizeof(talos_rt_managed_word_v1);
  if (!metadata.mayWriteHandle(offset, size))
    return true;
  if (!metadata.traceHandles)
    return validateObjectHandleWrite(metadata, offset, whole, data) &&
           (whole == size ||
            !talos::runtime_detail::layoutOverlapsHandle(
                metadata.descriptor->layout, 0, offset + whole, size - whole));
  std::optional<TraceHandle> handle = metadata.traceHandles->next(
      offset >= wordSize - 1 ? offset - (wordSize - 1) : 0);
  for (; handle && handle->offset < offset + size;
       handle = metadata.traceHandles->next(handle->offset + 1)) {
    if (handle->offset < offset || handle->offset + wordSize > offset + whole)
      return false;
    talos_rt_managed_word_v1 word = 0;
    std::memcpy(&word, data + (handle->offset - offset), sizeof(word));
    if (!validateHandleWord(handle->slotKind, word, metadata.heap, nullptr))
      return false;
  }
  return true;
}

extern "C" talos_rt_status
talos_rt_v1_object_write_slice(talos_rt_object_v1 *object, uint64_t fieldOffset,
                               uint64_t fieldSize, uint64_t bitOffset,
                               uint64_t bitWidth, const void *value,
                               const void *unknown, uint32_t fourState) {
  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata || metadata->kind != TALOS_RT_MANAGED_CLASS || !value ||
      fourState > 1 || (unknown && !fourState) || bitWidth == 0 ||
      fieldSize == 0 || fieldSize > UINT64_MAX / 8 ||
      bitOffset > fieldSize * 8 || bitWidth > fieldSize * 8 - bitOffset ||
      fieldOffset < sizeof(void *) ||
      !checkedRange(fieldOffset, fieldSize * (1 + fourState),
                    metadata->descriptor->instance_size))
    return invalidObjectStatus(object);
  uint64_t offset = fieldOffset + bitOffset / 8;
  uint64_t size = (bitOffset % 8 + bitWidth + 7) / 8;
  const auto *newValue = static_cast<const uint8_t *>(value);
  const auto *newUnknown = static_cast<const uint8_t *>(unknown);
  // A managed word is written whole, and only to the value plane. The tag that
  // follows the handles of a tagged union can end in a partial byte.
  uint64_t whole = bitOffset % 8 == 0 ? bitWidth / 8 : 0;
  if (!validateHandleSlice(*metadata, offset, size, whole, newValue))
    return TALOS_RT_INVALID_ARGUMENT;
  if (managedOverrideActive(metadata, fieldOffset, fieldSize * (1 + fourState)))
    return TALOS_RT_OK;
  if (auto status = beginSampledWrite(metadata, offset, size);
      status != TALOS_RT_OK)
    return status;
  if (fourState)
    if (auto status = beginSampledWrite(metadata, offset + fieldSize, size);
        status != TALOS_RT_OK)
      return status;
  bool changed = false;
  {
    ObjectLock lock(metadata);
    uint8_t *plane = reinterpret_cast<uint8_t *>(object) + fieldOffset;
    changed = bitRangeDiffers(plane, bitOffset, newValue, bitWidth);
    copyBitRange(plane, bitOffset, newValue, 0, bitWidth);
    if (fourState) {
      plane += fieldSize;
      changed |= bitRangeDiffers(plane, bitOffset, newUnknown, bitWidth);
      if (newUnknown)
        copyBitRange(plane, bitOffset, newUnknown, 0, bitWidth);
      else
        clearBitRange(plane, bitOffset, bitWidth);
    }
  }
  if (changed && (metadata->hasManagedWatch.load(std::memory_order_acquire) &
                  ObjectMetadata::kManagedWatchDirect))
    talos_rt_notify_managed_slice(object, fieldOffset, offset, size,
                                  fourState ? fieldSize : 0);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_object_read_planes(talos_rt_object_v1 *object, uint64_t offset,
                               void *value, void *unknown, uint64_t planeSize) {
  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata || metadata->kind != TALOS_RT_MANAGED_CLASS || !value ||
      !unknown || planeSize == 0 || planeSize > UINT64_MAX / 2 ||
      !checkedRange(offset, planeSize * 2, metadata->descriptor->instance_size))
    return invalidObjectStatus(object);
  ObjectLock lock(metadata);
  const uint8_t *source = reinterpret_cast<const uint8_t *>(object) + offset;
  std::memcpy(value, source, planeSize);
  std::memcpy(unknown, source + planeSize, planeSize);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_object_write_planes(talos_rt_object_v1 *object, uint64_t offset,
                                const void *value, const void *unknown,
                                uint64_t planeSize) {
  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata || metadata->kind != TALOS_RT_MANAGED_CLASS || !value ||
      !unknown || planeSize == 0 || offset < sizeof(void *) ||
      planeSize > UINT64_MAX / 2 ||
      !checkedRange(offset, planeSize * 2,
                    metadata->descriptor->instance_size) ||
      !validateObjectHandleWrite(*metadata, offset, planeSize,
                                 static_cast<const uint8_t *>(value)) ||
      !validateObjectHandleWrite(*metadata, offset + planeSize, planeSize,
                                 static_cast<const uint8_t *>(unknown)))
    return invalidObjectStatus(object);
  if (managedOverrideActive(metadata, offset, planeSize * 2))
    return TALOS_RT_OK;
  if (auto status = beginSampledWrite(metadata, offset, planeSize * 2);
      status != TALOS_RT_OK)
    return status;
  bool changed = false;
  {
    ObjectLock lock(metadata);
    uint8_t *destination = reinterpret_cast<uint8_t *>(object) + offset;
    changed = std::memcmp(destination, value, planeSize) != 0 ||
              std::memcmp(destination + planeSize, unknown, planeSize) != 0;
    std::memcpy(destination, value, planeSize);
    std::memcpy(destination + planeSize, unknown, planeSize);
  }
  if (changed && (metadata->hasManagedWatch.load(std::memory_order_acquire) &
                  ObjectMetadata::kManagedWatchDirect))
    talos_rt_notify_managed_watch(object, TALOS_RT_MANAGED_WATCH_FIELD, offset,
                                  planeSize * 2);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_object_field_load(talos_rt_object_v1 *object, uint64_t offset,
                              talos_rt_object_v1 **outValue) {
  if (!outValue)
    return TALOS_RT_INVALID_ARGUMENT;
  *outValue = nullptr;
  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata || metadata->kind != TALOS_RT_MANAGED_CLASS ||
      !checkedRange(offset, sizeof(talos_rt_managed_word_v1),
                    metadata->descriptor->instance_size) ||
      !layoutHasStrongHandleAt(metadata->descriptor->layout, 0, offset,
                               TALOS_RT_MANAGED_SLOT_CLASS))
    return invalidObjectStatus(object);
  talos_rt_managed_word_v1 word = 0;
  ObjectLock lock(metadata);
  std::memcpy(&word, reinterpret_cast<uint8_t *>(object) + offset,
              sizeof(word));
  *outValue = managedWordObject(word);
  return word == talos_rt_managed_word_from_object(*outValue)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_HANDLE;
}

extern "C" talos_rt_status
talos_rt_v1_object_field_store(talos_rt_object_v1 *object, uint64_t offset,
                               talos_rt_object_v1 *value) {
  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata || metadata->kind != TALOS_RT_MANAGED_CLASS ||
      !checkedRange(offset, sizeof(talos_rt_managed_word_v1),
                    metadata->descriptor->instance_size) ||
      !layoutHasStrongHandleAt(metadata->descriptor->layout, 0, offset,
                               TALOS_RT_MANAGED_SLOT_CLASS))
    return invalidObjectStatus(object);
  if (value) {
    ObjectMetadata *valueMetadata = metadataFor(value);
    if (!valueMetadata || valueMetadata->heap != metadata->heap ||
        valueMetadata->kind != TALOS_RT_MANAGED_CLASS)
      return TALOS_RT_INVALID_HANDLE;
  }
  if (managedOverrideActive(metadata, offset, sizeof(talos_rt_managed_word_v1)))
    return TALOS_RT_OK;
  if (auto status =
          beginSampledWrite(metadata, offset, sizeof(talos_rt_managed_word_v1));
      status != TALOS_RT_OK)
    return status;
  talos_rt_managed_word_v1 word = talos_rt_managed_word_from_object(value);
  bool changed = false;
  {
    ObjectLock lock(metadata);
    uint8_t *destination = reinterpret_cast<uint8_t *>(object) + offset;
    changed = std::memcmp(destination, &word, sizeof(word)) != 0;
    std::memcpy(destination, &word, sizeof(word));
  }
  if (changed)
    talos_rt_notify_managed_watch(object, TALOS_RT_MANAGED_WATCH_FIELD, offset,
                                  sizeof(talos_rt_managed_word_v1));
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_object_override(talos_rt_object_v1 *object, uint64_t offset,
                            uint64_t planeSize, uint32_t fourState,
                            uint32_t assign, uint32_t dynamic,
                            uint64_t ownerProcess, uint32_t claim,
                            const void *value, const void *unknown) {
  ObjectMetadata *metadata = metadataFor(object);
  std::vector<talos_rt_object_v1 *> referents;
  if (!metadata || metadata->kind != TALOS_RT_MANAGED_CLASS ||
      !metadata->heap || metadata->identity == 0 || !value || planeSize == 0 ||
      fourState > 1 || assign > 1 || dynamic > 1 || claim > 1 ||
      (fourState && !unknown) || (dynamic && ownerProcess == 0) ||
      (fourState && planeSize > UINT64_MAX / 2) ||
      !checkedRange(offset, planeSize * (fourState ? 2 : 1),
                    metadata->descriptor->instance_size) ||
      !validateLayoutHandleWrite(metadata->descriptor->layout, 0, offset,
                                 planeSize, static_cast<const uint8_t *>(value),
                                 metadata->heap, &referents) ||
      (fourState &&
       !validateLayoutHandleWrite(
           metadata->descriptor->layout, 0, offset + planeSize, planeSize,
           static_cast<const uint8_t *>(unknown), metadata->heap)))
    return invalidObjectStatus(object);
  talos_rt_context *context = metadata->heap->ownerContext();
  if (!context)
    return TALOS_RT_INVALID_HANDLE;
  context->managedValueOverridePossible.store(true, std::memory_order_relaxed);
  // An overridden property keeps its forced value against generated stores.
  metadata->hasManagedWatch.fetch_or(ObjectMetadata::kManagedOverride,
                                     std::memory_order_release);
  slotPrefix(object)->writeHooks = 1;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    std::vector<uint64_t> retiredOwners;
    std::vector<uint8_t> publishedValue;
    std::vector<uint8_t> publishedUnknown;
    bool publish = false;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      auto &state = context->managedOverrides[metadata->identity][offset];
      if (state.planeSize != 0 &&
          (state.planeSize != planeSize || state.fourState != (fourState != 0)))
        return TALOS_RT_INVALID_ARGUMENT;
      state.planeSize = planeSize;
      state.fourState = fourState != 0;
      bool &active = assign ? state.assignActive : state.forceActive;
      uint64_t &owner = assign ? state.assignOwner : state.forceOwner;
      std::vector<uint8_t> &storedValue =
          assign ? state.assignValue : state.forceValue;
      std::vector<uint8_t> &storedUnknown =
          assign ? state.assignUnknown : state.forceUnknown;
      std::vector<talos_rt_object_v1 *> &storedRoots =
          assign ? state.assignRoots : state.forceRoots;
      if (dynamic && !claim && (!active || owner != ownerProcess))
        return TALOS_RT_OK;
      if ((!dynamic || claim) && active && owner != 0 && owner != ownerProcess)
        retiredOwners.push_back(owner);
      if (!dynamic || claim) {
        active = true;
        owner = dynamic ? ownerProcess : 0;
      }
      storedValue.assign(static_cast<const uint8_t *>(value),
                         static_cast<const uint8_t *>(value) + planeSize);
      if (fourState)
        storedUnknown.assign(static_cast<const uint8_t *>(unknown),
                             static_cast<const uint8_t *>(unknown) + planeSize);
      else
        storedUnknown.clear();
      storedRoots = referents;
      publish = !assign || !state.forceActive;
      if (publish) {
        publishedValue = storedValue;
        publishedUnknown = storedUnknown;
      }
    }
    if (publish) {
      ManagedOverridePublication publication;
      talos_rt_status status =
          fourState ? talos_rt_v1_object_write_planes(
                          object, offset, publishedValue.data(),
                          publishedUnknown.data(), planeSize)
                    : talos_rt_v1_object_write(
                          object, offset, publishedValue.data(), planeSize);
      if (status != TALOS_RT_OK)
        return status;
    }
    return talos_rt_retire_override_owners(context, std::move(retiredOwners));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status
talos_rt_v1_object_release_override(talos_rt_object_v1 *object, uint64_t offset,
                                    uint64_t planeSize, uint32_t fourState,
                                    uint32_t assign) {
  ObjectMetadata *metadata = metadataFor(object);
  if (!metadata || metadata->kind != TALOS_RT_MANAGED_CLASS ||
      !metadata->heap || metadata->identity == 0 || planeSize == 0 ||
      fourState > 1 || assign > 1)
    return invalidObjectStatus(object);
  talos_rt_context *context = metadata->heap->ownerContext();
  if (!context)
    return TALOS_RT_INVALID_HANDLE;
  ContextTransaction transaction(context);
  TALOS_RT_TRY {
    std::vector<uint64_t> retiredOwners;
    std::vector<uint8_t> publishedValue;
    std::vector<uint8_t> publishedUnknown;
    bool publish = false;
    bool erase = false;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      auto objectState = context->managedOverrides.find(metadata->identity);
      if (objectState == context->managedOverrides.end())
        return TALOS_RT_OK;
      auto field = objectState->second.find(offset);
      if (field == objectState->second.end())
        return TALOS_RT_OK;
      auto &state = field->second;
      if (state.planeSize != planeSize || state.fourState != (fourState != 0))
        return TALOS_RT_INVALID_ARGUMENT;
      bool &active = assign ? state.assignActive : state.forceActive;
      uint64_t &owner = assign ? state.assignOwner : state.forceOwner;
      if (active && owner != 0)
        retiredOwners.push_back(owner);
      active = false;
      owner = 0;
      (assign ? state.assignRoots : state.forceRoots).clear();
      if (!assign && state.assignActive) {
        publishedValue = state.assignValue;
        publishedUnknown = state.assignUnknown;
        publish = true;
      }
      erase = !state.forceActive && !state.assignActive;
      if (erase) {
        objectState->second.erase(field);
        if (objectState->second.empty())
          context->managedOverrides.erase(objectState);
      }
    }
    if (publish) {
      ManagedOverridePublication publication;
      talos_rt_status status =
          fourState ? talos_rt_v1_object_write_planes(
                          object, offset, publishedValue.data(),
                          publishedUnknown.data(), planeSize)
                    : talos_rt_v1_object_write(
                          object, offset, publishedValue.data(), planeSize);
      if (status != TALOS_RT_OK)
        return status;
    }
    return talos_rt_retire_override_owners(context, std::move(retiredOwners));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

static talos_rt_status scheduleManagedNBA(talos_rt_context *context,
                                          talos_rt_object_v1 *destination,
                                          uint64_t offset, const void *value,
                                          const void *unknown, const void *mask,
                                          uint64_t planeSize, uint64_t delay) {
  ManagedHeap *heap = heapFor(context);
  ObjectMetadata *destinationMetadata = metadataFor(destination);
  bool referencePath =
      destinationMetadata &&
      destinationMetadata->kind == TALOS_RT_MANAGED_REFERENCE_PATH &&
      offset == UINT64_MAX;
  if (!heap || !destinationMetadata ||
      (!referencePath && destinationMetadata->kind != TALOS_RT_MANAGED_CLASS) ||
      destinationMetadata->heap != heap || !value || planeSize == 0 ||
      planeSize > std::numeric_limits<size_t>::max())
    return invalidObjectStatus(destination);
  if (referencePath) {
    if (planeSize > UINT64_MAX / 8)
      return TALOS_RT_INVALID_ARGUMENT;
  }
  const talos_rt_element_type_v1 *referenceElement = nullptr;
  if (referencePath) {
    talos_rt_status elementStatus =
        talos_rt_reference_path_element(destination, &referenceElement);
    if (elementStatus != TALOS_RT_OK)
      return elementStatus;
    bool managed = referenceElement->kind == TALOS_RT_ELEMENT_STRING ||
                   referenceElement->kind == TALOS_RT_ELEMENT_CLASS_HANDLE ||
                   referenceElement->kind == TALOS_RT_ELEMENT_CONTAINER_HANDLE;
    // The NBA carries whole planes; a packed element's exact width occupies
    // the low bits of its value size.
    uint64_t bitWidth = referenceElement->kind == TALOS_RT_ELEMENT_BITS ||
                                referenceElement->kind == TALOS_RT_ELEMENT_LOGIC
                            ? referenceElement->bit_width
                            : planeSize * 8;
    if (mask && managed)
      return TALOS_RT_INVALID_ARGUMENT;
    talos_rt_status shape = talos_rt_reference_path_shape(
        destination, planeSize, bitWidth, unknown != nullptr, managed);
    if (shape != TALOS_RT_OK)
      return shape;
  }
  const talos_rt_trace_layout_v1 *layout =
      referencePath ? referenceElement->trace
                    : destinationMetadata->descriptor->layout;
  std::vector<talos_rt_object_v1 *> referents;
  if (referencePath) {
    if (referenceElement->value_size != planeSize ||
        !validateLayoutHandleWrite(layout, 0, 0, planeSize,
                                   static_cast<const uint8_t *>(value), heap,
                                   &referents))
      return TALOS_RT_INVALID_ARGUMENT;
  } else {
    if (!checkedRange(offset, planeSize,
                      destinationMetadata->descriptor->instance_size) ||
        !validateLayoutHandleWrite(layout, 0, offset, planeSize,
                                   static_cast<const uint8_t *>(value), heap,
                                   &referents))
      return TALOS_RT_INVALID_ARGUMENT;
    if (unknown &&
        (!checkedRange(offset + planeSize, planeSize,
                       destinationMetadata->descriptor->instance_size) ||
         !validateLayoutHandleWrite(layout, 0, offset + planeSize, planeSize,
                                    static_cast<const uint8_t *>(unknown),
                                    heap)))
      return TALOS_RT_INVALID_ARGUMENT;
  }

  talos_rt_gc_lane_v1 *lane = talos_rt_v1_gc_current_lane(context);
  if (!lane)
    return TALOS_RT_INVALID_LIFECYCLE;
  talos_rt_status status = heap->retainScheduled(lane, destination);
  if (status != TALOS_RT_OK)
    return status;
  size_t retainedReferents = 0;
  for (talos_rt_object_v1 *referent : referents) {
    status = heap->retainScheduled(lane, referent);
    if (status != TALOS_RT_OK) {
      while (retainedReferents != 0)
        (void)heap->releaseScheduled(referents[--retainedReferents]);
      (void)heap->releaseScheduled(destination);
      return status;
    }
    ++retainedReferents;
  }

  auto rollback = [&] {
    while (retainedReferents != 0)
      (void)heap->releaseScheduled(referents[--retainedReferents]);
    (void)heap->releaseScheduled(destination);
  };
  TALOS_RT_TRY {
    ScheduledManagedNBA update;
    update.destination = destination;
    update.offset = offset;
    update.planeSize = planeSize;
    update.referencePath = referencePath;
    update.value.assign(static_cast<const uint8_t *>(value),
                        static_cast<const uint8_t *>(value) +
                            static_cast<size_t>(planeSize));
    if (unknown)
      update.unknown.assign(static_cast<const uint8_t *>(unknown),
                            static_cast<const uint8_t *>(unknown) +
                                static_cast<size_t>(planeSize));
    if (mask)
      update.mask.assign(static_cast<const uint8_t *>(mask),
                         static_cast<const uint8_t *>(mask) +
                             static_cast<size_t>(planeSize));
    // Keep `referents` intact until publication succeeds so exception
    // rollback can release every scheduled root.
    update.managedValues = referents;
    ContextTransaction transaction(context);
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (context->activeExecRegion == TALOS_RT_REGION_POSTPONED) {
      rollback();
      context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
      return TALOS_RT_INVALID_LIFECYCLE;
    }
    if (context->nextSchedulerSequence == 0) {
      rollback();
      context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
      return TALOS_RT_OUT_OF_RESOURCES;
    }
    update.execRegion = talos_rt_commit_region(
        context->activeHomeRegion == UINT32_MAX
            ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
            : context->activeHomeRegion);
    if (update.execRegion == UINT32_MAX) {
      rollback();
      context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
      return TALOS_RT_INVALID_LIFECYCLE;
    }
    UpdateOrder order;
    if (talos_rt_status status =
            UpdateOrder::ask(context, update.execRegion, delay,
                             UpdateOrder::Target::Other, order);
        status != TALOS_RT_OK) {
      rollback();
      context->schedulerStatus = status;
      return status;
    }
    update.sequence = order.next(context);
    update.process = talos_rt_active_origin_process_unlocked(context);
    update.dueTime = delay > UINT64_MAX - context->schedulerTime
                         ? UINT64_MAX
                         : context->schedulerTime + delay;
    context->scheduledManagedNBAs.push_back(std::move(update));
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    rollback();
    talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    rollback();
    talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_ARGUMENT);
    return TALOS_RT_INVALID_ARGUMENT;
  }
}

extern "C" talos_rt_status talos_rt_v1_scheduler_managed_nba(
    talos_rt_context *context, talos_rt_object_v1 *destination, uint64_t offset,
    const void *value, const void *unknown, uint64_t planeSize,
    uint64_t delay) {
  return scheduleManagedNBA(context, destination, offset, value, unknown,
                            nullptr, planeSize, delay);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_managed_nba_masked(
    talos_rt_context *context, talos_rt_object_v1 *destination, uint64_t offset,
    const void *value, const void *unknown, const void *mask,
    uint64_t planeSize, uint64_t delay) {
  if (!mask)
    return TALOS_RT_INVALID_ARGUMENT;
  return scheduleManagedNBA(context, destination, offset, value, unknown, mask,
                            planeSize, delay);
}

talos_rt_status talos_rt_apply_managed_nba(talos_rt_context *context,
                                           const ScheduledManagedNBA &update) {
  ManagedExecutionScope managedExecution(context);
  if (managedExecution.getStatus() != TALOS_RT_OK)
    return managedExecution.getStatus();
  ManagedHeap *heap = heapFor(context);
  if (!heap)
    return TALOS_RT_INVALID_ARGUMENT;
  struct UpdatingProcess {
    talos_rt_context *context;
    uint64_t previous;
    ~UpdatingProcess() { context->updatingLogicalProcessToken = previous; }
  } updating{context, context->updatingLogicalProcessToken};
  context->updatingLogicalProcessToken = update.process;
  ObjectMetadata *destination = metadataFor(update.destination);
  talos_rt_status status = TALOS_RT_OK;
  if (!destination ||
      (update.referencePath
           ? destination->kind != TALOS_RT_MANAGED_REFERENCE_PATH
           : destination->kind != TALOS_RT_MANAGED_CLASS) ||
      destination->heap != heap || update.value.size() != update.planeSize ||
      (!update.unknown.empty() && update.unknown.size() != update.planeSize) ||
      (!update.mask.empty() && update.mask.size() != update.planeSize)) {
    status = TALOS_RT_INVALID_HANDLE;
  } else if (update.referencePath) {
    talos_rt_gc_lane_v1 *lane = managedExecution.getLane();
    const uint8_t *value = update.value.data();
    const uint8_t *unknown =
        update.unknown.empty() ? nullptr : update.unknown.data();
    // IEEE 1800-2023 10.4.2: a partial update of the element merges into its
    // value at commit; an absent element contributes its default.
    std::vector<uint8_t> merged;
    if (!update.mask.empty() && lane) {
      TALOS_RT_TRY {
        merged.assign(update.value.size() + update.unknown.size(), 0);
        uint32_t present = 0;
        status = talos_rt_v1_reference_path_load(
            update.destination, merged.data(),
            unknown ? merged.data() + update.planeSize : nullptr, &present);
        auto mergePlane = [&](uint8_t *plane, const uint8_t *next) {
          for (size_t index = 0; index != update.planeSize; ++index)
            plane[index] =
                static_cast<uint8_t>((plane[index] & ~update.mask[index]) |
                                     (next[index] & update.mask[index]));
        };
        mergePlane(merged.data(), value);
        if (unknown)
          mergePlane(merged.data() + update.planeSize, unknown);
        value = merged.data();
        if (unknown)
          unknown = merged.data() + update.planeSize;
      }
      TALOS_RT_CATCH(const std::bad_alloc &) {
        status = TALOS_RT_OUT_OF_MEMORY;
      }
    }
    if (status == TALOS_RT_OK)
      status = lane ? talos::runtime_detail::storeReferencePath(
                          lane, update.destination, value, unknown, 0,
                          /*capturedNBA=*/update.mask.empty())
                    : TALOS_RT_INVALID_LIFECYCLE;
  } else if ((status = beginSampledWrite(
                  destination, update.offset,
                  update.planeSize * (update.unknown.empty() ? 1 : 2))) ==
             TALOS_RT_OK) {
    bool changed = false;
    {
      ObjectLock lock(destination);
      uint8_t *base = reinterpret_cast<uint8_t *>(update.destination);
      // IEEE 1800-2023 10.4.2: a partial update merges its bits into the
      // property's value at commit, so other updates in the slot survive.
      auto commitPlane = [&](uint8_t *plane, const std::vector<uint8_t> &next) {
        if (update.mask.empty()) {
          changed |= std::memcmp(plane, next.data(), next.size()) != 0;
          std::memcpy(plane, next.data(), next.size());
          return;
        }
        for (size_t index = 0; index != next.size(); ++index) {
          uint8_t byte =
              static_cast<uint8_t>((plane[index] & ~update.mask[index]) |
                                   (next[index] & update.mask[index]));
          changed |= plane[index] != byte;
          plane[index] = byte;
        }
      };
      commitPlane(base + update.offset, update.value);
      if (!update.unknown.empty())
        commitPlane(base + update.offset + update.planeSize, update.unknown);
    }
    if (changed)
      talos_rt_notify_managed_watch(
          update.destination, TALOS_RT_MANAGED_WATCH_FIELD, update.offset,
          update.planeSize * (update.unknown.empty() ? 1 : 2));
  }

  for (talos_rt_object_v1 *managedValue : update.managedValues) {
    talos_rt_status released = heap->releaseScheduled(managedValue);
    if (status == TALOS_RT_OK && released != TALOS_RT_OK)
      status = released;
  }
  talos_rt_status released = heap->releaseScheduled(update.destination);
  if (status == TALOS_RT_OK && released != TALOS_RT_OK)
    status = released;
  return status;
}

namespace {

// Dispatch answers depend only on the immutable class descriptor graph, so a
// small per-thread memo serves repeated calls without the context lock.
// Destroying a context retires every memo, as its descriptors may be freed.
std::atomic<uint64_t> dispatchMemoEpoch{1};

enum class DispatchQuery : uint32_t { Instance, Method, InterfaceMethod };

struct DispatchMemoEntry {
  uint64_t epoch = 0;
  const void *descriptor = nullptr;
  const void *target = nullptr;
  DispatchQuery query = DispatchQuery::Instance;
  uint64_t first = 0;
  uint64_t second = 0;
  uint64_t third = 0;
  talos_rt_status status = TALOS_RT_OK;
  const talos_rt_method_descriptor_v1 *method = nullptr;
  uint32_t instance = 0;
};

constexpr size_t DispatchMemoSize = 256;
thread_local std::array<DispatchMemoEntry, DispatchMemoSize> dispatchMemo;

DispatchMemoEntry *findDispatchMemo(DispatchQuery query, const void *descriptor,
                                    const void *target, uint64_t first,
                                    uint64_t second, uint64_t third,
                                    bool &hit) {
  uint64_t hash =
      reinterpret_cast<uintptr_t>(descriptor) ^
      reinterpret_cast<uintptr_t>(target) * 0x9e3779b97f4a7c15ull ^
      (first + static_cast<uint64_t>(query)) * 0xc2b2ae3d27d4eb4full ^
      second * 0x165667b19e3779f9ull ^ third;
  hash ^= hash >> 29;
  DispatchMemoEntry &entry = dispatchMemo[hash % DispatchMemoSize];
  const uint64_t epoch = dispatchMemoEpoch.load(std::memory_order_acquire);
  hit = entry.epoch == epoch && entry.query == query &&
        entry.descriptor == descriptor && entry.target == target &&
        entry.first == first && entry.second == second && entry.third == third;
  if (!hit)
    entry = {epoch, descriptor, target, query, first, second, third};
  return &entry;
}

uint32_t objectIsInstanceUncached(const talos_rt_object_v1 *object,
                                  const talos_rt_class_descriptor_v1 *target);
talos_rt_status
resolveMethodUncached(talos_rt_object_v1 *receiver, uint64_t slot,
                      uint64_t signatureID,
                      const talos_rt_method_descriptor_v1 **outMethod);
talos_rt_status
resolveInterfaceMethodUncached(talos_rt_object_v1 *receiver,
                               uint64_t interfaceID, uint64_t interfaceOrdinal,
                               uint64_t signatureID,
                               const talos_rt_method_descriptor_v1 **outMethod);

} // namespace

void talos_rt_retire_dispatch_memos() noexcept {
  dispatchMemoEpoch.fetch_add(1, std::memory_order_acq_rel);
}

extern "C" uint32_t
talos_rt_v1_object_is_instance(const talos_rt_object_v1 *object,
                               const talos_rt_class_descriptor_v1 *target) {
  if (!object || !target)
    return 0;
  const talos_rt_class_descriptor_v1 *descriptor = descriptorFor(object);
  if (!descriptor || !talos_rt_managed_object_context(object))
    return objectIsInstanceUncached(object, target);
  // The answer depends on the target's identity, not on its address.
  bool hit = false;
  DispatchMemoEntry *memo = findDispatchMemo(
      DispatchQuery::Instance, descriptor, nullptr, target->class_id,
      target->flags & TALOS_RT_CLASS_INTERFACE, 0, hit);
  if (!hit)
    memo->instance = objectIsInstanceUncached(object, target);
  return memo->instance;
}

namespace {
uint32_t objectIsInstanceUncached(const talos_rt_object_v1 *object,
                                  const talos_rt_class_descriptor_v1 *target) {
  const talos_rt_class_descriptor_v1 *descriptor = descriptorFor(object);
  if (!descriptor)
    return 0;
  if (auto *context = talos_rt_managed_object_context(object)) {
    TALOS_RT_TRY {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      // The lock keeps the cache alive; copying its owner would add two
      // atomic updates to every check.
      if (const auto *cache = context->managedClassValidation.get())
        if (const auto *inventory = cache->methods.lookup(descriptor)) {
          if (target->flags & TALOS_RT_CLASS_INTERFACE)
            return inventory->interfaces.find(target->class_id) != nullptr;
          return inventory->ancestors.find(target->class_id) != nullptr;
        }
    }
    TALOS_RT_CATCH_ALL {
      // The public predicate has no allocation-error result. Unregistered
      // descriptors and an unavailable index use the validated linear walk.
    }
  }
  TALOS_RT_TRY {
    std::vector<const talos_rt_interface_descriptor_v1 *> pending;
    std::unordered_set<uint64_t> visited;
    for (const auto *current = descriptor; current; current = current->base) {
      if (current == target || current->class_id == target->class_id)
        return 1;
      for (uint64_t index = 0; index != current->interface_count; ++index)
        pending.push_back(&current->interfaces[index]);
    }
    while (!pending.empty()) {
      const auto *interface = pending.back();
      pending.pop_back();
      if (!visited.insert(interface->interface_id).second)
        continue;
      if (interface->interface_id == target->class_id)
        return 1;
      for (uint64_t index = 0; index != interface->base_count; ++index)
        pending.push_back(interface->bases[index]);
    }
  }
  TALOS_RT_CATCH_ALL {}
  return 0;
}
} // namespace

extern "C" talos_rt_status
talos_rt_v1_object_cast(talos_rt_object_v1 *object,
                        const talos_rt_class_descriptor_v1 *target,
                        talos_rt_object_v1 **outObject) {
  if (!target || !outObject)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!object) {
    *outObject = nullptr;
    return TALOS_RT_OK;
  }
  if (!metadataFor(object)) {
    *outObject = nullptr;
    return TALOS_RT_INVALID_HANDLE;
  }
  if (!talos_rt_v1_object_is_instance(object, target)) {
    *outObject = nullptr;
    return TALOS_RT_OK;
  }
  *outObject = object;
  return TALOS_RT_OK;
}

extern "C" uint64_t talos_rt_v1_object_id(const talos_rt_object_v1 *object) {
  ObjectMetadata *metadata = metadataFor(object);
  return metadata ? metadata->identity : 0;
}

namespace {

constexpr uint64_t kContainerSizeSelector = UINT64_MAX;
constexpr uint64_t kContainerRefSelector = UINT64_MAX - 1;

std::optional<uint64_t> managedWatchSelector(talos_rt_managed_watch_kind kind,
                                             uint64_t selector) {
  if (kind == TALOS_RT_MANAGED_WATCH_FIELD)
    return selector;
  if (kind == TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE)
    return kContainerSizeSelector;
  return std::nullopt;
}

uint64_t registerManagedWatchToken(ObjectMetadata *metadata, uint64_t key) {
  if (!metadata || !metadata->heap)
    return 0;
  talos_rt_context *context = metadata->heap->ownerContext();
  if (!context || metadata->identity == 0)
    return 0;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  if (context->lastManagedWatchIdentity == metadata->identity &&
      context->lastManagedWatchKey == key &&
      context->lastManagedWatchToken != 0)
    return context->lastManagedWatchToken;
  auto &token = context->managedWatchTokens[metadata->identity][key];
  if (token != 0) {
    context->lastManagedWatchIdentity = metadata->identity;
    context->lastManagedWatchKey = key;
    context->lastManagedWatchToken = token;
    return token;
  }
  if (context->nextManagedWatchToken == 0 ||
      context->nextManagedWatchToken >= kClassWatchGroupBit)
    return 0;
  token = context->nextManagedWatchToken++;
  if (key == kContainerSizeSelector || key == kContainerRefSelector)
    context->containerWatchCount.fetch_add(1, std::memory_order_release);
  // Range watches also register their base selector here. Publish the hint
  // before returning the token. Writers test it after committing their bytes;
  // generated code stops storing properties in place.
  metadata->hasManagedWatch.fetch_or(ObjectMetadata::kManagedWatchDirect,
                                     std::memory_order_release);
  slotPrefix(metadata->object)->writeHooks = 1;
  context->lastManagedWatchIdentity = metadata->identity;
  context->lastManagedWatchKey = key;
  context->lastManagedWatchToken = token;
  return token;
}

} // namespace

uint64_t talos_rt_managed_ref_watch(talos_rt_object_v1 *container) {
  return registerManagedWatchToken(metadataFor(container),
                                   kContainerRefSelector);
}

void talos_rt_transfer_managed_ref_watch(talos_rt_object_v1 *from,
                                         talos_rt_object_v1 *to, bool move) {
  if (from == to)
    return;
  ObjectMetadata *fromMeta = metadataFor(from);
  if (!fromMeta ||
      (fromMeta->hasManagedWatch.load(std::memory_order_acquire) &
       ObjectMetadata::kManagedWatchDirect) == 0 ||
      !fromMeta->heap || fromMeta->identity == 0)
    return;
  ObjectMetadata *toMeta = metadataFor(to);
  if (!toMeta || toMeta->heap != fromMeta->heap || toMeta->identity == 0)
    return;
  talos_rt_context *context = fromMeta->heap->ownerContext();
  if (!context)
    return;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  auto fromWatches = context->managedWatchTokens.find(fromMeta->identity);
  if (fromWatches == context->managedWatchTokens.end())
    return;
  auto refWatch = fromWatches->second.find(kContainerRefSelector);
  if (refWatch == fromWatches->second.end() || refWatch->second == 0)
    return;
  uint64_t token = refWatch->second;
  if (move) {
    if (context->lastManagedWatchIdentity == fromMeta->identity &&
        context->lastManagedWatchKey == kContainerRefSelector) {
      context->lastManagedWatchIdentity = 0;
      context->lastManagedWatchToken = 0;
    }
    fromWatches->second.erase(refWatch);
  }
  auto &toToken =
      context->managedWatchTokens[toMeta->identity][kContainerRefSelector];
  bool toExisted = toToken != 0;
  toToken = token;
  if (context->lastManagedWatchIdentity == toMeta->identity &&
      context->lastManagedWatchKey == kContainerRefSelector)
    context->lastManagedWatchToken = token;
  if (!move && !toExisted)
    context->containerWatchCount.fetch_add(1, std::memory_order_release);
  else if (move && toExisted)
    context->containerWatchCount.fetch_sub(1, std::memory_order_release);
  toMeta->hasManagedWatch.fetch_or(ObjectMetadata::kManagedWatchDirect,
                                   std::memory_order_release);
  slotPrefix(toMeta->object)->writeHooks = 1;
}

extern "C" uint64_t talos_rt_v1_managed_watch(talos_rt_object_v1 *object,
                                              talos_rt_managed_watch_kind kind,
                                              uint64_t selector) {
  // A mailbox's messages are a queue and a semaphore's keys a counter, which
  // a class extending either holds.
  if (kind == TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE && object) {
    BuiltinClassKind builtin = talos_rt_builtin_class_kind_unlocked(object);
    if ((builtin == BuiltinClassKind::Mailbox ||
         builtin == BuiltinClassKind::Semaphore) &&
        talos_rt_builtin_class_payload(object, builtin, &object) != TALOS_RT_OK)
      return 0;
  }
  std::optional<uint64_t> key = managedWatchSelector(kind, selector);
  if (!key)
    return 0;
  return registerManagedWatchToken(metadataFor(object), *key);
}

void talos_rt_set_container_nested(talos_rt_object_v1 *container,
                                   talos_rt_object_v1 *parent) {
  ObjectMetadata *metadata = metadataFor(container);
  if (!metadata)
    return;
  if (!parent) {
    metadata->hasManagedWatch.fetch_and(
        static_cast<uint8_t>(~(ObjectMetadata::kManagedWatchNested |
                               ObjectMetadata::kSampledAncestor)),
        std::memory_order_release);
    return;
  }
  metadata->hasManagedWatch.fetch_or(ObjectMetadata::kManagedWatchNested,
                                     std::memory_order_release);
  // Replacing an equal element with outstanding refs can attach a new
  // subtree without a value-change event. Refresh its sampling links at
  // the next capture, without publishing an event to ordinary watchers.
  while (parent) {
    auto *owner = slotPrefix(parent)->metadata;
    auto flags = owner->hasManagedWatch.load(std::memory_order_acquire);
    if (flags & ObjectMetadata::kSampledContainer)
      sampledContainerChanged(owner->heap->ownerContext(), *owner);
    if (!(flags & ObjectMetadata::kSampledAncestor))
      break;
    ObjectLock lock(owner);
    parent =
        static_cast<talos::runtime_detail::ContainerHeader *>(owner->object)
            ->parentContainer;
  }
}

void talos_rt_watch_container_elements(talos_rt_object_v1 *container) {
  ObjectMetadata *metadata = metadataFor(container);
  if (!metadata)
    return;
  metadata->hasManagedWatch.fetch_or(ObjectMetadata::kManagedWatchElement,
                                     std::memory_order_release);
  slotPrefix(metadata->object)->writeHooks = 1;
}

bool talos_rt_notify_container_watch(talos_rt_object_v1 *container,
                                     const ElementChange *change) {
  ObjectMetadata *metadata = metadataFor(container);
  if (!metadata)
    return false;
  uint8_t flags = metadata->hasManagedWatch.load(std::memory_order_acquire);
  if (flags == 0 || !metadata->heap || metadata->identity == 0)
    return false;
  talos_rt_context *context = metadata->heap->ownerContext();
  if (!context)
    return false;
  if (flags & ObjectMetadata::kSampledContainer)
    sampledContainerChanged(context, *metadata);
  if (flags & ObjectMetadata::kManagedWatchElement) {
    std::lock_guard<TalosContextMutex> transaction(context->transactionMutex);
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (!talos_rt_container_elements_changed_unlocked(
            context, container, metadata->identity, change) &&
        context->schedulerStatus == TALOS_RT_OK)
      context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT;
  }
  if (flags & ObjectMetadata::kManagedWatchDirect) {
    std::lock_guard<TalosContextMutex> transaction(context->transactionMutex);
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto objectWatch = context->managedWatchTokens.find(metadata->identity);
    if (objectWatch != context->managedWatchTokens.end()) {
      auto notifyToken = [&](uint64_t token) {
        if (token != 0 &&
            (!talos_rt_notify_managed_waiters_unlocked(context, token,
                                                       /*urgent=*/false) ||
             !talos_rt_notify_observer_managed_unlocked(context, token)) &&
            context->schedulerStatus == TALOS_RT_OK)
          context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT;
      };
      uint64_t sizeToken = 0;
      uint64_t refToken = 0;
      for (const auto &[watchKey, token] : objectWatch->second) {
        if (watchKey == kContainerSizeSelector)
          sizeToken = token;
        else if (watchKey == kContainerRefSelector)
          refToken = token;
      }
      notifyToken(sizeToken);
      notifyToken(refToken);
    }
  }
  if (flags & ObjectMetadata::kSampledAncestor) {
    metadata->hasManagedWatch.fetch_and(
        static_cast<uint8_t>(~ObjectMetadata::kSampledAncestor),
        std::memory_order_release);
    return true;
  }
  return (flags & ObjectMetadata::kManagedWatchNested) != 0 &&
         context->containerWatchCount.load(std::memory_order_acquire) != 0;
}

// Notifies the watches of `selector` that the `size` bytes at `offset` changed,
// and those `unknownDistance` bytes further on when that is nonzero.
static void notifyManagedWatch(talos_rt_object_v1 *object,
                               talos_rt_managed_watch_kind kind,
                               uint64_t selector, uint64_t offset,
                               uint64_t size, uint64_t unknownDistance) {
  ObjectMetadata *metadata = metadataFor(object);
  std::optional<uint64_t> key = managedWatchSelector(kind, selector);
  if (!metadata)
    return;
  uint8_t flags = metadata->hasManagedWatch.load(std::memory_order_acquire);
  if ((flags & (ObjectMetadata::kManagedWatchDirect |
                ObjectMetadata::kSampledContainer)) == 0 ||
      !metadata->heap || !key || metadata->identity == 0)
    return;
  talos_rt_context *context = metadata->heap->ownerContext();
  if (!context)
    return;
  if (flags & ObjectMetadata::kSampledContainer)
    sampledContainerChanged(context, *metadata);
  if (!(flags & ObjectMetadata::kManagedWatchDirect))
    return;
  std::lock_guard<TalosContextMutex> transaction(context->transactionMutex);
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  if (kind == TALOS_RT_MANAGED_WATCH_FIELD && size != 0 &&
      context->classBitstreamState &&
      context->classBitstreamState->notifyRange) {
    auto *state = &*context->classBitstreamState;
    state->notifyRange(state, context, metadata->identity, offset, size);
    if (unknownDistance != 0)
      state->notifyRange(state, context, metadata->identity,
                         offset + unknownDistance, size);
  }
  auto notifyToken = [&](uint64_t token) {
    if (token != 0 &&
        (!talos_rt_notify_managed_waiters_unlocked(context, token,
                                                   /*urgent=*/false) ||
         !talos_rt_notify_observer_managed_unlocked(context, token)) &&
        context->schedulerStatus == TALOS_RT_OK)
      context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT;
  };
  if (kind != TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE &&
      context->lastManagedWatchIdentity == metadata->identity &&
      context->lastManagedWatchKey == *key &&
      context->lastManagedWatchToken != 0) {
    notifyToken(context->lastManagedWatchToken);
    return;
  }
  auto objectWatch = context->managedWatchTokens.find(metadata->identity);
  if (objectWatch == context->managedWatchTokens.end())
    return;
  if (kind == TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE) {
    uint64_t sizeToken = 0;
    uint64_t refToken = 0;
    for (const auto &[watchKey, token] : objectWatch->second) {
      if (watchKey == kContainerSizeSelector)
        sizeToken = token;
      else if (watchKey == kContainerRefSelector)
        refToken = token;
    }
    notifyToken(sizeToken);
    notifyToken(refToken);
    return;
  }
  auto watched = objectWatch->second.find(*key);
  if (watched == objectWatch->second.end())
    return;
  notifyToken(watched->second);
}

void talos_rt_notify_managed_watch(talos_rt_object_v1 *object,
                                   talos_rt_managed_watch_kind kind,
                                   uint64_t selector, uint64_t size) {
  notifyManagedWatch(object, kind, selector, selector, size, 0);
}

void talos_rt_notify_managed_slice(talos_rt_object_v1 *object, uint64_t field,
                                   uint64_t offset, uint64_t size,
                                   uint64_t unknownDistance) {
  notifyManagedWatch(object, TALOS_RT_MANAGED_WATCH_FIELD, field, offset, size,
                     unknownDistance);
}

extern "C" talos_rt_status
talos_rt_v1_method_resolve(talos_rt_object_v1 *receiver, uint64_t slot,
                           uint64_t signatureID,
                           const talos_rt_method_descriptor_v1 **outMethod) {
  const talos_rt_class_descriptor_v1 *descriptor = descriptorFor(receiver);
  if (!descriptor || !outMethod || !talos_rt_managed_object_context(receiver))
    return resolveMethodUncached(receiver, slot, signatureID, outMethod);
  bool hit = false;
  DispatchMemoEntry *memo = findDispatchMemo(
      DispatchQuery::Method, descriptor, nullptr, slot, signatureID, 0, hit);
  if (!hit)
    memo->status =
        resolveMethodUncached(receiver, slot, signatureID, &memo->method);
  if (memo->status == TALOS_RT_OK)
    *outMethod = memo->method;
  return memo->status;
}

extern "C" talos_rt_status talos_rt_v1_interface_method_resolve(
    talos_rt_object_v1 *receiver, uint64_t interfaceID,
    uint64_t interfaceOrdinal, uint64_t signatureID,
    const talos_rt_method_descriptor_v1 **outMethod) {
  const talos_rt_class_descriptor_v1 *descriptor = descriptorFor(receiver);
  if (!descriptor || !outMethod || interfaceID == 0 ||
      !talos_rt_managed_object_context(receiver))
    return resolveInterfaceMethodUncached(
        receiver, interfaceID, interfaceOrdinal, signatureID, outMethod);
  bool hit = false;
  DispatchMemoEntry *memo =
      findDispatchMemo(DispatchQuery::InterfaceMethod, descriptor, nullptr,
                       interfaceID, interfaceOrdinal, signatureID, hit);
  if (!hit)
    memo->status = resolveInterfaceMethodUncached(
        receiver, interfaceID, interfaceOrdinal, signatureID, &memo->method);
  if (memo->status == TALOS_RT_OK)
    *outMethod = memo->method;
  return memo->status;
}

namespace {
talos_rt_status
resolveMethodUncached(talos_rt_object_v1 *receiver, uint64_t slot,
                      uint64_t signatureID,
                      const talos_rt_method_descriptor_v1 **outMethod) {
  const talos_rt_class_descriptor_v1 *descriptor = descriptorFor(receiver);
  if (!descriptor || !outMethod)
    return receiver ? TALOS_RT_INVALID_HANDLE : TALOS_RT_NULL_HANDLE;
  const talos_rt_method_descriptor_v1 *method = nullptr;
  if (auto *context = talos_rt_managed_object_context(receiver)) {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (const auto *cache = context->managedClassValidation.get())
      if (const auto *inventory = cache->methods.lookup(descriptor)) {
        const auto *entry = slot == UINT32_MAX
                                ? inventory->signatures.find(signatureID)
                                : inventory->slots.find(slot);
        if (entry)
          method = *entry;
        // The complete cached inventory also proves absence.
        if (!method)
          return TALOS_RT_INVALID_HANDLE;
      }
  }
  if (!method) {
    // Standalone descriptors have no context index. Each direct declaration
    // is visited once; a derived entry shadows an inherited slot.
    for (const auto *current = descriptor; current; current = current->base) {
      for (uint64_t index = 0; index != current->method_count; ++index) {
        const auto &candidate = current->methods[index];
        if (slot == UINT32_MAX) {
          if (candidate.signature_id == signatureID &&
              (!method || candidate.slot < method->slot))
            method = &candidate;
        } else if (candidate.slot == slot) {
          method = &candidate;
          break;
        }
      }
      if (method && slot != UINT32_MAX)
        break;
    }
  }
  if (!method)
    return TALOS_RT_INVALID_HANDLE;
  if (method->signature_id != signatureID)
    return TALOS_RT_LAYOUT_MISMATCH;
  *outMethod = method;
  return TALOS_RT_OK;
}

talos_rt_status resolveInterfaceMethodUncached(
    talos_rt_object_v1 *receiver, uint64_t interfaceID,
    uint64_t interfaceOrdinal, uint64_t signatureID,
    const talos_rt_method_descriptor_v1 **outMethod) {
  const talos_rt_class_descriptor_v1 *descriptor = descriptorFor(receiver);
  if (!descriptor || !outMethod || interfaceID == 0)
    return receiver ? TALOS_RT_INVALID_HANDLE : TALOS_RT_NULL_HANDLE;
  return guarded(talos_rt_managed_object_context(receiver), [&] {
    const talos_rt_interface_descriptor_v1 *interface = nullptr;
    if (auto *context = talos_rt_managed_object_context(receiver)) {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      if (const auto *cache = context->managedClassValidation.get())
        if (const auto *inventory = cache->methods.lookup(descriptor)) {
          if (const auto *entry = inventory->interfaces.find(interfaceID))
            interface = *entry;
          else
            return TALOS_RT_INVALID_HANDLE;
        }
    }
    if (!interface) {
      std::vector<const talos_rt_interface_descriptor_v1 *> pending;
      std::unordered_set<uint64_t> visited;
      for (const auto *current = descriptor; current; current = current->base)
        for (uint64_t index = 0; index != current->interface_count; ++index)
          pending.push_back(&current->interfaces[index]);
      while (!pending.empty()) {
        const auto *candidate = pending.back();
        pending.pop_back();
        if (!visited.insert(candidate->interface_id).second)
          continue;
        if (candidate->interface_id == interfaceID) {
          interface = candidate;
          break;
        }
        for (uint64_t index = 0; index != candidate->base_count; ++index)
          pending.push_back(candidate->bases[index]);
      }
    }
    if (!interface || interfaceOrdinal >= interface->method_count)
      return TALOS_RT_INVALID_HANDLE;
    if (interface->method_signatures[interfaceOrdinal] != signatureID)
      return TALOS_RT_LAYOUT_MISMATCH;
    return resolveMethodUncached(receiver, UINT32_MAX, signatureID, outMethod);
  });
}
} // namespace

static talos_rt_status validateMethodInvocation(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *receiver,
    const talos_rt_method_argument_v1 *arguments, uint32_t argumentCount) {
  if (!lane || !lane->heap || !lane->heap->activeOwner(lane) ||
      (!arguments && argumentCount != 0))
    return TALOS_RT_INVALID_ARGUMENT;
  if (!receiver)
    return TALOS_RT_NULL_HANDLE;
  ObjectMetadata *metadata = metadataFor(receiver);
  return metadata && metadata->heap == lane->heap ? TALOS_RT_OK
                                                  : TALOS_RT_INVALID_HANDLE;
}

static talos_rt_status
invokeResolvedMethod(talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *receiver,
                     const talos_rt_method_descriptor_v1 *method,
                     const talos_rt_method_argument_v1 *arguments,
                     uint32_t argumentCount, void *result,
                     uint64_t resultSize) {
  bool task = (method->flags & TALOS_RT_METHOD_TASK) != 0;
  auto native = task ? method->native_sync_entry : method->native_entry;
  if (!native)
    return task ? TALOS_RT_INVALID_ARGUMENT : TALOS_RT_TIER_UNAVAILABLE;
  // A foreign caller is not required to have placed the receiver in its own
  // root set. Keep it alive across allocations made by the method body.
  talos_rt_gc_root_v1 receiverRoot{};
  talos_rt_status status = lane->heap->pushRoot(lane, &receiverRoot, &receiver);
  if (status != TALOS_RT_OK)
    return status;
  talos_rt_status callStatus = TALOS_RT_OK;
  TALOS_RT_TRY {
    NativeWriterScope writer(lane->context, NativeWriter::Open);
    callStatus = native(lane->context, lane, receiver, arguments, argumentCount,
                        result, resultSize);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    callStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL { callStatus = TALOS_RT_INVALID_ARGUMENT; }
  talos_rt_status popStatus = lane->heap->popRoot(lane, &receiverRoot);
  return callStatus == TALOS_RT_OK ? popStatus : callStatus;
}

extern "C" talos_rt_status talos_rt_v1_method_invoke(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *receiver, uint64_t slot,
    uint64_t signatureID, const talos_rt_method_argument_v1 *arguments,
    uint32_t argumentCount, void *result, uint64_t resultSize) {
  talos_rt_status status =
      validateMethodInvocation(lane, receiver, arguments, argumentCount);
  if (status != TALOS_RT_OK)
    return status;
  const talos_rt_method_descriptor_v1 *method = nullptr;
  status = talos_rt_v1_method_resolve(receiver, slot, signatureID, &method);
  if (status != TALOS_RT_OK)
    return status;
  return invokeResolvedMethod(lane, receiver, method, arguments, argumentCount,
                              result, resultSize);
}

extern "C" talos_rt_status talos_rt_v1_interface_method_invoke(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *receiver,
    uint64_t interfaceID, uint64_t interfaceOrdinal, uint64_t signatureID,
    const talos_rt_method_argument_v1 *arguments, uint32_t argumentCount,
    void *result, uint64_t resultSize) {
  talos_rt_status status =
      validateMethodInvocation(lane, receiver, arguments, argumentCount);
  if (status != TALOS_RT_OK)
    return status;
  const talos_rt_method_descriptor_v1 *method = nullptr;
  status = talos_rt_v1_interface_method_resolve(
      receiver, interfaceID, interfaceOrdinal, signatureID, &method);
  if (status != TALOS_RT_OK)
    return status;
  return invokeResolvedMethod(lane, receiver, method, arguments, argumentCount,
                              result, resultSize);
}

static talos_rt_status
activateResolvedMethod(talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *receiver,
                       const talos_rt_method_descriptor_v1 *method,
                       const talos_rt_method_argument_v1 *arguments,
                       uint32_t argumentCount, uint64_t *outActivation) {
  if ((method->flags & TALOS_RT_METHOD_TASK) == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  if ((method->flags & TALOS_RT_METHOD_PURE) != 0 || !method->native_entry)
    return TALOS_RT_TIER_UNAVAILABLE;
  talos_rt_gc_root_v1 receiverRoot{};
  talos_rt_status status = lane->heap->pushRoot(lane, &receiverRoot, &receiver);
  if (status != TALOS_RT_OK)
    return status;
  talos_rt_status callStatus = TALOS_RT_OK;
  TALOS_RT_TRY {
    NativeWriterScope writer(lane->context, NativeWriter::Open);
    callStatus = method->native_entry(lane->context, lane, receiver, arguments,
                                      argumentCount, outActivation,
                                      sizeof(*outActivation));
    if (callStatus == TALOS_RT_OK && *outActivation == 0)
      callStatus = TALOS_RT_INVALID_HANDLE;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    callStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL { callStatus = TALOS_RT_INVALID_ARGUMENT; }
  talos_rt_status popStatus = lane->heap->popRoot(lane, &receiverRoot);
  if (callStatus != TALOS_RT_OK)
    return callStatus;
  // Once the thunk returns an activation, its frame owns the transferred
  // arguments. Preserve that ownership handoff even if root-stack cleanup
  // reports an internal error; returning failure would make the caller roll
  // back references already installed in the activation.
  if (popStatus != TALOS_RT_OK)
    talos_rt_v1_scheduler_fail(lane->context, popStatus);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_method_task_activate(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *receiver, uint64_t slot,
    uint64_t signatureID, const talos_rt_method_argument_v1 *arguments,
    uint32_t argumentCount, uint64_t *outActivation) {
  if (outActivation)
    *outActivation = 0;
  if (!outActivation)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_status status =
      validateMethodInvocation(lane, receiver, arguments, argumentCount);
  if (status != TALOS_RT_OK)
    return status;
  const talos_rt_method_descriptor_v1 *method = nullptr;
  status = talos_rt_v1_method_resolve(receiver, slot, signatureID, &method);
  if (status != TALOS_RT_OK)
    return status;
  return activateResolvedMethod(lane, receiver, method, arguments,
                                argumentCount, outActivation);
}

extern "C" talos_rt_status talos_rt_v1_interface_method_task_activate(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *receiver,
    uint64_t interfaceID, uint64_t interfaceOrdinal, uint64_t signatureID,
    const talos_rt_method_argument_v1 *arguments, uint32_t argumentCount,
    uint64_t *outActivation) {
  if (outActivation)
    *outActivation = 0;
  if (!outActivation)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_status status =
      validateMethodInvocation(lane, receiver, arguments, argumentCount);
  if (status != TALOS_RT_OK)
    return status;
  const talos_rt_method_descriptor_v1 *method = nullptr;
  status = talos_rt_v1_interface_method_resolve(
      receiver, interfaceID, interfaceOrdinal, signatureID, &method);
  if (status != TALOS_RT_OK)
    return status;
  return activateResolvedMethod(lane, receiver, method, arguments,
                                argumentCount, outActivation);
}

extern "C" talos_rt_status talos_rt_v1_weak_create(
    talos_rt_gc_lane_v1 *lane, const talos_rt_class_descriptor_v1 *descriptor,
    talos_rt_object_v1 *referent, talos_rt_object_v1 **outWeak) {
  if (!outWeak)
    return TALOS_RT_INVALID_ARGUMENT;
  *outWeak = nullptr;
  if (!lane || !lane->heap || !descriptor ||
      (descriptor->flags & TALOS_RT_CLASS_WEAK_WRAPPER) == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  if (referent) {
    ObjectMetadata *metadata = metadataFor(referent);
    if (!metadata || metadata->heap != lane->heap)
      return TALOS_RT_INVALID_HANDLE;
  }
  talos_rt_gc_root_v1 referentRoot{};
  talos_rt_status status = lane->heap->pushRoot(lane, &referentRoot, &referent);
  if (status != TALOS_RT_OK)
    return status;
  status = lane->heap->allocate(lane, descriptor, outWeak);
  if (status != TALOS_RT_OK) {
    (void)lane->heap->popRoot(lane, &referentRoot);
    return status;
  }
  talos_rt_managed_word_v1 referentWord =
      talos_rt_managed_word_from_object(referent);
  status = talos_rt_v1_object_write(*outWeak, sizeof(talos_rt_managed_word_v1),
                                    &referentWord, sizeof(referentWord));
  if (talos_rt_context *context = lane->heap->ownerContext();
      status == TALOS_RT_OK && talos_rt_runs_postponed(context))
    talos_rt_note_postponed_object(context, *outWeak);
  talos_rt_status popStatus = lane->heap->popRoot(lane, &referentRoot);
  return status == TALOS_RT_OK ? popStatus : status;
}

extern "C" talos_rt_status
talos_rt_v1_weak_get(talos_rt_object_v1 *weak,
                     talos_rt_object_v1 **outReferent) {
  if (!outReferent)
    return TALOS_RT_INVALID_ARGUMENT;
  *outReferent = nullptr;
  const talos_rt_class_descriptor_v1 *descriptor = descriptorFor(weak);
  if (!descriptor || (descriptor->flags & TALOS_RT_CLASS_WEAK_WRAPPER) == 0)
    return weak ? TALOS_RT_INVALID_HANDLE : TALOS_RT_NULL_HANDLE;
  talos_rt_managed_word_v1 word = 0;
  talos_rt_status status = talos_rt_v1_object_read(
      weak, sizeof(talos_rt_managed_word_v1), &word, sizeof(word));
  if (status != TALOS_RT_OK)
    return status;
  *outReferent = talos_rt_object_from_managed_word(word);
  return word == talos_rt_managed_word_from_object(*outReferent)
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_HANDLE;
}

extern "C" talos_rt_status talos_rt_v1_weak_clear(talos_rt_object_v1 *weak) {
  const talos_rt_class_descriptor_v1 *descriptor = descriptorFor(weak);
  if (!descriptor || (descriptor->flags & TALOS_RT_CLASS_WEAK_WRAPPER) == 0)
    return weak ? TALOS_RT_INVALID_HANDLE : TALOS_RT_NULL_HANDLE;
  if (talos_rt_context *context = talos_rt_managed_object_context(weak);
      talos_rt_runs_postponed(context))
    if (talos_rt_status refused = talos_rt_check_postponed_object(
            context, weak, "changes a weak reference of the design");
        refused != TALOS_RT_OK)
      return refused;
  talos_rt_managed_word_v1 word = 0;
  return talos_rt_v1_object_write(weak, sizeof(talos_rt_managed_word_v1), &word,
                                  sizeof(word));
}
