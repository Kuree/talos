//===- Containers.cpp - Managed strings and container storage -------------===//

#include "BitRange.h"
#include "ContainerStorageInternal.h"
#include "ProcessPacking.h"
#include "RealTransitions.h"
#include "RuntimeInternal.h"
#include "talos/Runtime/StableHash.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <stdexcept>
#include <type_traits>

#if defined(_WIN32)
#include <locale.h>
#include <stdlib.h>
#elif defined(__APPLE__)
#include <stdlib.h>
#include <xlocale.h>
#elif !defined(__EMSCRIPTEN__)
#include <locale.h>
#include <stdlib.h>
#endif

static int64_t signedAssocValue(uint64_t value, uint64_t width);

namespace {

const uint64_t stringDescriptorToken = UINT64_C(0x535452494e475631);
const uint64_t containerDescriptorToken = UINT64_C(0x434f4e5441494e31);
const uint64_t bufferDescriptorToken = UINT64_C(0x4255464645525631);
const uint64_t referencePathDescriptorToken = UINT64_C(0x5245465041544831);
const uint64_t semaphoreDescriptorToken = UINT64_C(0x53454d4150485631);

struct StringHeader {
  const void *descriptor;
  std::atomic<uint64_t> hash;
};

static_assert(sizeof(StringHeader) == 16);

using talos::runtime::bitRangeDiffers;
using talos::runtime::copyBitRange;
using talos::runtime_detail::AssocSlot;
using talos::runtime_detail::assocSlotStride;
using talos::runtime_detail::assocValueOffset;
using talos::runtime_detail::BufferHeader;
using talos::runtime_detail::ContainerHeader;
using talos::runtime_detail::elementStride;
using talos::runtime_detail::ensureAssocOrdered;

struct SemaphoreHeader {
  const void *descriptor;
  int64_t keys;
};

// Guard the private semaphore storage against an unnoticed field being added.
static_assert(sizeof(SemaphoreHeader) == 16);

constexpr const char *kChangesMailbox = "changes a mailbox of the design";

/// Refuses `effect`, a change of `object`, in the Postponed region unless the
/// running evaluation made the object (IEEE 1800-2023 4.4.2.9).
talos_rt_status checkPostponedChange(talos_rt_object_v1 *object,
                                     const char *effect) {
  // While the scheduler runs a process, the object belongs to its context.
  SchedulerRunHold *run = armedManagedRunHold();
  talos_rt_context *context = run && run->lane
                                  ? talos_rt_managed_lane_context(run->lane)
                                  : talos_rt_managed_object_context(object);
  return talos_rt_runs_postponed(context)
             ? talos_rt_check_postponed_object(context, object, effect)
             : TALOS_RT_OK;
}

bool isSemaphore(talos_rt_object_v1 *object) {
  bool semaphore = false;
  (void)talos_rt_managed_object_access(
      object, TALOS_RT_MANAGED_CONTAINER,
      [](void *result, uint8_t *storage, uint64_t extent) {
        *static_cast<bool *>(result) =
            extent == sizeof(SemaphoreHeader) &&
            reinterpret_cast<SemaphoreHeader *>(storage)->descriptor ==
                &semaphoreDescriptorToken;
        return TALOS_RT_OK;
      },
      &semaphore);
  return semaphore;
}

enum class ReferenceSelector : uint32_t {
  Index = 1,
  Associative = 2,
  StringCharacter = 3,
  AggregateElement = 4,
  CovergroupOption = 5,
  CovergroupCharacter = 6
};

bool isCovergroupReference(ReferenceSelector selector) {
  return selector == ReferenceSelector::CovergroupOption ||
         selector == ReferenceSelector::CovergroupCharacter;
}

const talos_rt_element_type_v1 stringCharacterElement{
    TALOS_RT_VERSION,
    TALOS_RT_ELEMENT_BITS,
    UINT64_C(0x5354524348415231),
    0,
    0,
    1,
    1,
    8,
    nullptr,
    nullptr,
    nullptr};

const talos_rt_element_type_v1 coverageIntegerElement{
    TALOS_RT_VERSION,
    TALOS_RT_ELEMENT_BITS,
    UINT64_C(0x434f56494e543031),
    0,
    0,
    sizeof(uint64_t),
    alignof(uint64_t),
    64,
    nullptr,
    nullptr,
    nullptr};
const talos_rt_trace_entry_v1 coverageStringTraceEntry{
    0, 0, 1, TALOS_RT_TRACE_STRONG, TALOS_RT_MANAGED_SLOT_STRING, nullptr};
const talos_rt_trace_layout_v1 coverageStringTraceLayout{
    TALOS_RT_VERSION,           0,
    sizeof(talos_rt_string_v1), alignof(talos_rt_string_v1),
    &coverageStringTraceEntry,  1};
const talos_rt_element_type_v1 coverageStringElement{
    TALOS_RT_VERSION,
    TALOS_RT_ELEMENT_STRING,
    UINT64_C(0x434f565354523031),
    0,
    0,
    sizeof(talos_rt_string_v1),
    alignof(talos_rt_string_v1),
    64,
    &coverageStringTraceLayout,
    nullptr,
    nullptr};

struct ReferencePathHeader {
  const void *descriptor;
  talos_rt_object_v1 *owner;
  const talos_rt_element_type_v1 *element;
  ReferenceSelector selector;
  uint32_t ownerManaged;
  int64_t index;
  talos_rt_assoc_key_v1 key;
  talos_rt_string_v1 keyUnknown;
  talos_rt_object_v1 *watchOwner;
  uint64_t ownerPayload;
  uint8_t *stateValue;
  uint8_t *stateUnknown;
  uint64_t stateBitCount;
  talos_rt_object_v1 *detachedValue;
  struct AggregateSelector {
    int64_t left;
    int64_t right;
    uint64_t elementSpan;
    uint64_t ownerBitWidth;
    uint64_t ownerPlaneSize;
    uint32_t ownerFourState;
  };
  struct CoverageSelector {
    uint64_t handle;
    uint64_t type;
    uint64_t item;
    uint64_t mask;
    uint32_t option;
    uint32_t fieldWidth;
  };
  // Selector-specific metadata shares storage. Capturing coverage options
  // does not increase the size of ordinary container/aggregate paths.
  union {
    AggregateSelector aggregate;
    CoverageSelector coverage;
  };
  uint32_t detached;
  uint32_t reserved;
};

static_assert(sizeof(ReferencePathHeader) == (sizeof(void *) == 8 ? 192 : 176));

const talos_rt_trace_entry_v1 referenceWeakTraceEntry{
    sizeof(talos_rt_managed_word_v1),     0,      1, TALOS_RT_TRACE_WEAK,
    TALOS_RT_MANAGED_SLOT_REFERENCE_PATH, nullptr};
const talos_rt_trace_layout_v1 referenceWeakTraceLayout{
    TALOS_RT_VERSION,
    0,
    sizeof(talos_rt_managed_word_v1) * 2,
    alignof(talos_rt_managed_word_v1),
    &referenceWeakTraceEntry,
    1};
const char referenceWeakName[] = "talos.container_reference_weak";
const talos_rt_class_descriptor_v1 referenceWeakDescriptor{
    TALOS_RT_VERSION,
    TALOS_RT_CLASS_FINAL | TALOS_RT_CLASS_WEAK_WRAPPER,
    UINT64_C(0x435245465745414b),
    sizeof(talos_rt_managed_word_v1) * 2,
    alignof(talos_rt_managed_word_v1),
    nullptr,
    nullptr,
    0,
    &referenceWeakTraceLayout,
    nullptr,
    0,
    referenceWeakName,
    sizeof(referenceWeakName) - 1,
    nullptr,
    nullptr,
    0,
    0,
    0,
    0,
    nullptr,
    0,
    nullptr};

constexpr uint64_t emptyAssocHash = 0;
constexpr uint64_t stringTagMask = 3;
constexpr uint64_t stringInlineTag = 1;

talos_rt_object_v1 *heapStringObject(talos_rt_string_v1 string);
bool stringBelongsTo(talos_rt_context *context, talos_rt_string_v1 string);

// Sets every unknown bit of a four-state element's X default. A packed value
// keeps the bits above its width clear: native code loads it as an iN value
// and relies on that canonical padding, as every other runtime producer of X
// does. Aggregate images keep each member's unknown bits in place and their
// readers extract members, so the whole plane stays set.
void fillElementUnknown(const talos_rt_element_type_v1 *element,
                        void *unknown) {
  auto *plane = static_cast<uint8_t *>(unknown);
  uint64_t size = element->value_size;
  std::memset(plane, 0xff, static_cast<size_t>(size));
  uint64_t width = element->bit_width;
  if (element->kind != TALOS_RT_ELEMENT_LOGIC || width >= size * 8)
    return;
  uint64_t byte = width / 8;
  if (width % 8 != 0)
    plane[byte++] = static_cast<uint8_t>((1u << (width % 8)) - 1);
  std::memset(plane + byte, 0, static_cast<size_t>(size - byte));
}

void initializeElementDefault(const talos_rt_element_type_v1 *element,
                              void *value, void *unknown = nullptr) {
  bool fourState = element->flags & TALOS_RT_ELEMENT_FOUR_STATE;
  if (const uint8_t *image = element->default_image) {
    std::memcpy(value, image, static_cast<size_t>(element->value_size));
    if (fourState && unknown)
      std::memcpy(unknown, image + element->value_size,
                  static_cast<size_t>(element->value_size));
    return;
  }
  std::memset(value, element->kind == TALOS_RT_ELEMENT_EVENT ? 0xff : 0,
              static_cast<size_t>(element->value_size));
  if (fourState && unknown)
    fillElementUnknown(element, unknown);
}

void initializeElementRange(const talos_rt_element_type_v1 *element,
                            uint8_t *data, uint64_t count) {
  uint64_t stride = elementStride(element);
  for (uint64_t index = 0; index != count; ++index) {
    uint8_t *value = data + index * stride;
    void *unknown = (element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
                        ? value + element->value_size
                        : nullptr;
    initializeElementDefault(element, value, unknown);
  }
}

bool multiplyFits(uint64_t left, uint64_t right, uint64_t &result) {
  if (left != 0 && right > UINT64_MAX / left)
    return false;
  result = left * right;
  return true;
}

uint64_t nextPowerOfTwo(uint64_t value) {
  if (value <= 1)
    return 1;
  if (value > (UINT64_C(1) << 63))
    return 0;
  --value;
  for (unsigned shift = 1; shift != 64; shift <<= 1)
    value |= value >> shift;
  return value + 1;
}

uint64_t queueElementLimit(uint64_t declaredBound) {
  return declaredBound == UINT64_MAX ? UINT64_MAX : declaredBound + 1;
}

bool queueIsFull(const ContainerHeader &header) {
  return header.kind == TALOS_RT_CONTAINER_QUEUE &&
         header.size >= queueElementLimit(header.bound);
}

#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline, cold))
#endif
void warnIgnoredQueueWrite(bool bounded) {
  std::fputs(bounded ? "WARNING: bounded queue write discarded an element\n"
                     : "WARNING: invalid indexed queue write was ignored\n",
             stderr);
}

void walkTraceSlots(
    uint8_t *base, const talos_rt_trace_layout_v1 *layout,
    const std::function<void(talos_rt_managed_word_v1 *,
                             talos_rt_managed_slot_kind_v1)> &visit) {
  if (!layout)
    return;
  for (uint64_t index = 0; index != layout->entry_count; ++index) {
    const auto &entry = layout->entries[index];
    for (uint64_t item = 0; item != entry.count; ++item) {
      uint8_t *address = base + entry.offset + item * entry.stride;
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED)
        walkTraceSlots(address, entry.child_layout, visit);
      else
        visit(reinterpret_cast<talos_rt_managed_word_v1 *>(address),
              entry.slot_kind);
    }
  }
}

void enumerateTraceSlots(talos_rt_context *context, uint8_t *base,
                         const talos_rt_trace_layout_v1 *layout,
                         ManagedRootVisit visit, void *environment) noexcept {
  if (!layout)
    return;
  for (uint64_t index = 0; index != layout->entry_count; ++index) {
    const auto &entry = layout->entries[index];
    for (uint64_t item = 0; item != entry.count; ++item) {
      uint8_t *address = base + entry.offset + item * entry.stride;
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED)
        enumerateTraceSlots(context, address, entry.child_layout, visit,
                            environment);
      else if ((entry.slot_kind & TALOS_RT_MANAGED_SLOT_CANDIDATE) != 0) {
        talos_rt_managed_word_v1 word = 0;
        std::memcpy(&word, address, sizeof(word));
        word = talos_rt_v1_gc_candidate_root(
            context, word, entry.slot_kind & ~TALOS_RT_MANAGED_SLOT_CANDIDATE);
        if (word == 0 || (word & stringTagMask) != 0)
          continue;
        if (talos_rt_object_v1 *object =
                talos_rt_object_from_managed_word(word))
          visit(environment, &object);
      } else if (entry.slot_kind == TALOS_RT_MANAGED_SLOT_STRING) {
        talos_rt_managed_word_v1 word = 0;
        std::memcpy(&word, address, sizeof(word));
        if (word == 0 || (word & stringTagMask) == stringInlineTag)
          continue;
        if ((word & stringTagMask) != 0)
          continue;
        talos_rt_object_v1 *object = heapStringObject(word);
        visit(environment, &object);
      } else {
        talos_rt_managed_word_v1 word = 0;
        std::memcpy(&word, address, sizeof(word));
        if (talos_rt_object_v1 *object =
                talos_rt_object_from_managed_word(word))
          visit(environment, &object);
      }
    }
  }
}

struct ValueRootEnvironment {
  talos_rt_context *context;
  uint8_t *data;
  uint64_t count;
  uint64_t stride;
  const talos_rt_element_type_v1 *element;
};

class ScopedManagedRoot {
public:
  ScopedManagedRoot(talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 **slot)
      : lane(lane), status(talos_rt_v1_gc_root_push(lane, &root, slot)) {}
  ScopedManagedRoot(const ScopedManagedRoot &) = delete;
  ScopedManagedRoot &operator=(const ScopedManagedRoot &) = delete;
  ~ScopedManagedRoot() {
    if (status == TALOS_RT_OK)
      (void)talos_rt_v1_gc_root_pop(lane, &root);
  }
  talos_rt_status getStatus() const { return status; }

private:
  talos_rt_gc_lane_v1 *lane;
  talos_rt_gc_root_v1 root{};
  talos_rt_status status;
};

class ScopedManagedWordRoot {
public:
  ScopedManagedWordRoot(talos_rt_gc_lane_v1 *lane,
                        talos_rt_managed_word_v1 *slot)
      : lane(lane),
        status(talos_rt_v1_gc_managed_root_push(lane, &root, slot)) {}
  ScopedManagedWordRoot(const ScopedManagedWordRoot &) = delete;
  ScopedManagedWordRoot &operator=(const ScopedManagedWordRoot &) = delete;
  ~ScopedManagedWordRoot() {
    if (status == TALOS_RT_OK)
      (void)talos_rt_v1_gc_managed_root_pop(lane, &root);
  }
  talos_rt_status getStatus() const { return status; }

private:
  talos_rt_gc_lane_v1 *lane;
  talos_rt_gc_managed_root_v1 root{};
  talos_rt_status status;
};

void enumerateValueRoots(void *opaque, ManagedRootVisit visit,
                         void *environment) {
  auto *values = static_cast<ValueRootEnvironment *>(opaque);
  for (uint64_t index = 0; index != values->count; ++index)
    enumerateTraceSlots(values->context, values->data + index * values->stride,
                        values->element->trace, visit, environment);
}

class ScopedValueRoots {
public:
  ScopedValueRoots(talos_rt_gc_lane_v1 *lane, ValueRootEnvironment *environment)
      : lane(lane), status(talos_rt_managed_roots_push(
                        lane, &provider, enumerateValueRoots, environment)) {}
  ScopedValueRoots(const ScopedValueRoots &) = delete;
  ScopedValueRoots &operator=(const ScopedValueRoots &) = delete;
  ~ScopedValueRoots() {
    if (status == TALOS_RT_OK)
      (void)talos_rt_managed_roots_pop(lane, &provider);
  }
  talos_rt_status getStatus() const { return status; }

private:
  talos_rt_gc_lane_v1 *lane;
  ManagedRootProvider provider{};
  talos_rt_status status;
};

talos_rt_status validateManagedSlots(talos_rt_context *context,
                                     const talos_rt_element_type_v1 *element,
                                     const uint8_t *value) {
  talos_rt_status status = TALOS_RT_OK;
  walkTraceSlots(
      const_cast<uint8_t *>(value), element->trace,
      [&](talos_rt_managed_word_v1 *slot, talos_rt_managed_slot_kind_v1 kind) {
        if (status != TALOS_RT_OK || !slot || *slot == 0)
          return;
        if ((kind & TALOS_RT_MANAGED_SLOT_CANDIDATE) != 0)
          return;
        if (kind == TALOS_RT_MANAGED_SLOT_STRING) {
          if (!stringBelongsTo(context, *slot))
            status = TALOS_RT_INVALID_HANDLE;
          return;
        }
        if ((*slot & stringTagMask) != 0) {
          status = TALOS_RT_INVALID_HANDLE;
          return;
        }
        auto *object = heapStringObject(*slot);
        if (kind == TALOS_RT_MANAGED_SLOT_MAILBOX ||
            kind == TALOS_RT_MANAGED_SLOT_SEMAPHORE) {
          BuiltinClassKind expected = kind == TALOS_RT_MANAGED_SLOT_MAILBOX
                                          ? BuiltinClassKind::Mailbox
                                          : BuiltinClassKind::Semaphore;
          if (!talos_rt_managed_object_belongs_to(context, object) ||
              talos_rt_builtin_class_kind_unlocked(object) != expected)
            status = TALOS_RT_INVALID_HANDLE;
          return;
        }
        talos_rt_managed_kind_v1 expected;
        switch (kind) {
        case TALOS_RT_MANAGED_SLOT_CLASS:
          expected = TALOS_RT_MANAGED_CLASS;
          break;
        case TALOS_RT_MANAGED_SLOT_CONTAINER:
          expected = TALOS_RT_MANAGED_CONTAINER;
          break;
        case TALOS_RT_MANAGED_SLOT_REFERENCE_PATH:
          expected = TALOS_RT_MANAGED_REFERENCE_PATH;
          break;
        default:
          status = TALOS_RT_INVALID_HANDLE;
          return;
        }
        if (!talos_rt_managed_object_belongs_to(context, object) ||
            talos_rt_managed_object_kind(object) != expected)
          status = TALOS_RT_INVALID_HANDLE;
      });
  return status;
}

talos_rt_status validateContainerHeader(const ContainerHeader &header) {
  if (header.descriptor != &containerDescriptorToken || !header.element ||
      header.size > header.capacity ||
      header.referenceCount > header.referenceCapacity ||
      (header.referenceCapacity == 0) != (header.referenceBuffer == nullptr) ||
      ((header.capacity == 0) != (header.buffer == nullptr) &&
       !hasInlineQueueStorage(header)))
    return TALOS_RT_INVALID_HANDLE;
  if (header.kind == TALOS_RT_CONTAINER_DYNAMIC_ARRAY)
    return TALOS_RT_OK;
  bool powerOfTwo = (header.capacity & (header.capacity - 1)) == 0;
  if (header.kind == TALOS_RT_CONTAINER_QUEUE)
    return !header.capacity || (powerOfTwo && header.head < header.capacity)
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_HANDLE;
  if (header.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY ||
      header.hasDefault > 1 ||
      (header.capacity && (header.capacity < 8 || !powerOfTwo)))
    return TALOS_RT_INVALID_HANDLE;

  bool validKey;
  if (header.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    validKey = header.associativeKey.element && header.associativeKey.plan &&
               header.keyWidth == header.associativeKey.element->value_size * 8;
  } else {
    bool handleKey = header.keyKind == TALOS_RT_ASSOC_KEY_STRING ||
                     header.keyKind == TALOS_RT_ASSOC_KEY_CLASS ||
                     header.keyKind == TALOS_RT_ASSOC_KEY_PROCESS ||
                     header.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD;
    bool integralKey = header.keyKind == TALOS_RT_ASSOC_KEY_UNSIGNED ||
                       header.keyKind == TALOS_RT_ASSOC_KEY_SIGNED;
    validKey =
        !header.associativeKey.element && !header.associativeKey.plan &&
        ((handleKey && !header.keyWidth) ||
         (integralKey && header.keyWidth && header.keyWidth <= UINT64_MAX - 7));
  }
  return validKey ? TALOS_RT_OK : TALOS_RT_INVALID_HANDLE;
}

// Validate and consume the same header under its owning object's lock. The
// element address and length of a queue must agree even if another lane
// inserts or erases an element (1800-2023 7.10, 7.10.3).
template <typename Access>
talos_rt_status accessContainerHeader(void *environment, uint8_t *object,
                                      uint64_t extent) {
  if (extent != sizeof(ContainerHeader))
    return TALOS_RT_INVALID_HANDLE;
  auto &header = *reinterpret_cast<ContainerHeader *>(object);
  auto status = validateContainerHeader(header);
  if (status != TALOS_RT_OK)
    return status;
  return (*static_cast<Access *>(environment))(header);
}

template <typename Access>
talos_rt_status withContainerHeader(talos_rt_object_v1 *container,
                                    Access access) {
  return talos_rt_managed_object_access(container, TALOS_RT_MANAGED_CONTAINER,
                                        accessContainerHeader<Access>, &access);
}

template <typename Access>
talos_rt_status mutateContainerHeader(talos_rt_gc_lane_v1 *lane,
                                      talos_rt_object_v1 *container,
                                      bool &watched, Access access) {
  return talos_rt_mutate_owned_container(
      lane, container, accessContainerHeader<Access>, &access, watched);
}

talos_rt_status snapshotHeader(talos_rt_object_v1 *container,
                               ContainerHeader &snapshot) {
  return withContainerHeader(container, [&](const ContainerHeader &header) {
    snapshot = header;
    return TALOS_RT_OK;
  });
}

// How deep stored-value and parent-container walks follow nested containers.
constexpr unsigned maxStoredValueDepth = 64;

// Value mutations increment the low 48 bits of ContainerHeader::epoch by 1;
// signed-zero-only real mutations (0.0 <-> -0.0) increment the upper 16 bits
// so owner notification can wake only real-bit observers (IEEE 1800-2023 6.12,
// 9.4.2, 20.5).
constexpr uint64_t kRealSignEpochStep = uint64_t{1} << 48;
constexpr uint64_t kValueEpochMask = kRealSignEpochStep - 1;

// `index` names the one element that a write changed.
talos_rt_status finishContainerMutation(talos_rt_object_v1 *container,
                                        talos_rt_status status,
                                        const int64_t *index = nullptr,
                                        bool realSignOnly = false) {
  if (status != TALOS_RT_OK || !container)
    return status;
  if (!talos_rt_notify_container_watch(container, index, realSignOnly))
    return status;
  talos_rt_object_v1 *parent = nullptr;
  if (withContainerHeader(container, [&](const ContainerHeader &header) {
        parent = header.parentContainer;
        return TALOS_RT_OK;
      }) != TALOS_RT_OK)
    return status;
  for (unsigned depth = 0; parent && depth != maxStoredValueDepth; ++depth) {
    talos_rt_notify_managed_watch(
        parent, TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE, 0, 0, realSignOnly);
    talos_rt_object_v1 *next = nullptr;
    if (withContainerHeader(parent, [&](const ContainerHeader &header) {
          next = header.parentContainer;
          return TALOS_RT_OK;
        }) != TALOS_RT_OK)
      break;
    parent = next;
  }
  return status;
}

/// A queue mutation that may change a mailbox's readiness: also advances the
/// owning context's mailbox generation, so its blocked puts and gets poll
/// again (two-tier B5). Advancing without a change only costs a poll.
talos_rt_status finishQueueMutation(talos_rt_object_v1 *container, bool mailbox,
                                    talos_rt_status status,
                                    const int64_t *index = nullptr,
                                    bool realSignOnly = false) {
  if (status == TALOS_RT_OK && mailbox)
    if (talos_rt_context *context = talos_rt_managed_object_context(container))
      context->mailboxGeneration.fetch_add(1, std::memory_order_acq_rel);
  return finishContainerMutation(container, status, index, realSignOnly);
}

template <typename Access>
talos_rt_status accessBuffer(talos_rt_object_v1 *buffer, Access &&access) {
  if (!buffer)
    return TALOS_RT_INVALID_HANDLE;
  struct Environment {
    Access *access;
  } environment{&access};
  return talos_rt_managed_object_access(
      buffer, TALOS_RT_MANAGED_BUFFER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        if (extent < sizeof(BufferHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<BufferHeader *>(object);
        if (header->descriptor != &bufferDescriptorToken ||
            header->reserved != 0)
          return TALOS_RT_INVALID_HANDLE;
        auto *environment = static_cast<Environment *>(opaque);
        return (*environment->access)(object + sizeof(BufferHeader),
                                      extent - sizeof(BufferHeader));
      },
      &environment);
}

// Called with the header locked at the first actual growth. Reserve the
// identity that the backing buffer would receive at this point, keeping
// later user-visible object IDs stable. No managed reference lives inline.
static talos_rt_status startInlineQueue(talos_rt_context *context,
                                        ContainerHeader &header) {
  uint64_t identity;
  auto status = talos_rt_managed_identity_reserve(context, &identity);
  if (status != TALOS_RT_OK)
    return status;
  for (size_t i = 0; i < sizeof(header.inlineElements); ++i)
    header.inlineElements[i] = 0;
  header.head = 0;
  header.capacity = talos::runtime_detail::inlineQueueCapacity;
  ++header.epoch;
  return TALOS_RT_OK;
}

template <typename Access>
talos_rt_status accessSequentialStorage(ContainerHeader &header,
                                        Access &&access) {
  if (hasInlineQueueStorage(header))
    return access(header.inlineElements, sizeof(header.inlineElements));
  return accessBuffer(header.buffer, std::forward<Access>(access));
}

talos_rt_status allocateBuffer(talos_rt_gc_lane_v1 *lane, uint64_t capacity,
                               uint64_t stride,
                               talos_rt_object_v1 **outBuffer) {
  if (!outBuffer)
    return TALOS_RT_INVALID_ARGUMENT;
  *outBuffer = nullptr;
  if (capacity == 0)
    return TALOS_RT_OK;
  uint64_t bytes = 0;
  if (!multiplyFits(capacity, stride, bytes) ||
      bytes > UINT64_MAX - sizeof(BufferHeader))
    return TALOS_RT_OUT_OF_RESOURCES;
  return talos_rt_managed_allocate(lane, TALOS_RT_MANAGED_BUFFER,
                                   sizeof(BufferHeader) + bytes, 16,
                                   &bufferDescriptorToken, outBuffer);
}

TALOS_RT_FEATURE_HELPER talos_rt_status allocateBufferWithoutSafepoint(
    talos_rt_gc_lane_v1 *lane, uint64_t capacity, uint64_t stride,
    talos_rt_object_v1 **outBuffer) {
  if (!outBuffer)
    return TALOS_RT_INVALID_ARGUMENT;
  *outBuffer = nullptr;
  if (capacity == 0)
    return TALOS_RT_OK;
  uint64_t bytes = 0;
  if (!multiplyFits(capacity, stride, bytes) ||
      bytes > UINT64_MAX - sizeof(BufferHeader))
    return TALOS_RT_OUT_OF_RESOURCES;
  return talos_rt_managed_allocate_without_safepoint(
      lane, TALOS_RT_MANAGED_BUFFER, sizeof(BufferHeader) + bytes, 16,
      &bufferDescriptorToken, outBuffer);
}

uint64_t physicalIndex(const ContainerHeader &header, uint64_t logical);

static talos_rt_status indexContainerReferences(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *container,
    talos_rt_object_v1 *addedPath = nullptr, uint64_t addedOrdinal = 0);

talos_rt_status registerContainerReference(talos_rt_gc_lane_v1 *lane,
                                           talos_rt_object_v1 *container,
                                           talos_rt_object_v1 *path) {
  if (!lane || !container || !path)
    return TALOS_RT_INVALID_ARGUMENT;
  ScopedManagedRoot containerRoot(lane, &container);
  if (containerRoot.getStatus() != TALOS_RT_OK)
    return containerRoot.getStatus();
  ScopedManagedRoot pathRoot(lane, &path);
  if (pathRoot.getStatus() != TALOS_RT_OK)
    return pathRoot.getStatus();
  talos_rt_object_v1 *weak = nullptr;
  talos_rt_status status =
      talos_rt_v1_weak_create(lane, &referenceWeakDescriptor, path, &weak);
  if (status != TALOS_RT_OK)
    return status;
  ScopedManagedRoot weakRoot(lane, &weak);
  if (weakRoot.getStatus() != TALOS_RT_OK)
    return weakRoot.getStatus();
  for (;;) {
    ContainerHeader snapshot;
    status = snapshotHeader(container, snapshot);
    if (status != TALOS_RT_OK)
      return status;
    talos_rt_object_v1 *replacement = snapshot.referenceBuffer;
    uint64_t capacity = snapshot.referenceCapacity;
    if (snapshot.referenceCount == capacity) {
      capacity = capacity == 0 ? 4 : capacity * 2;
      if (capacity < snapshot.referenceCapacity)
        return TALOS_RT_OUT_OF_RESOURCES;
      replacement = nullptr;
      status = allocateBuffer(lane, capacity, sizeof(void *), &replacement);
      if (status != TALOS_RT_OK)
        return status;
      if (snapshot.referenceCount != 0) {
        status =
            accessBuffer(snapshot.referenceBuffer, [&](uint8_t *source,
                                                       uint64_t sourceSize) {
              return accessBuffer(replacement, [&](uint8_t *destination,
                                                   uint64_t destinationSize) {
                uint64_t bytes = snapshot.referenceCount * sizeof(void *);
                if (bytes > sourceSize || bytes > destinationSize)
                  return TALOS_RT_INVALID_HANDLE;
                std::memcpy(destination, source, static_cast<size_t>(bytes));
                return TALOS_RT_OK;
              });
            });
        if (status != TALOS_RT_OK)
          return status;
      }
    }
    struct Publish {
      ContainerHeader snapshot;
      talos_rt_object_v1 *replacement;
      talos_rt_object_v1 *weak;
      uint64_t capacity;
      bool retry = false;
    } publish{snapshot, replacement, weak, capacity};
    status = talos_rt_managed_object_access(
        container, TALOS_RT_MANAGED_CONTAINER,
        [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
          if (extent != sizeof(ContainerHeader))
            return TALOS_RT_INVALID_HANDLE;
          auto *publish = static_cast<Publish *>(opaque);
          auto *header = reinterpret_cast<ContainerHeader *>(object);
          if (header->referenceBuffer != publish->snapshot.referenceBuffer ||
              header->referenceCount != publish->snapshot.referenceCount ||
              header->referenceCapacity !=
                  publish->snapshot.referenceCapacity) {
            publish->retry = true;
            return TALOS_RT_OK;
          }
          talos_rt_status write = accessBuffer(
              publish->replacement, [&](uint8_t *data, uint64_t size) {
                uint64_t offset = header->referenceCount * sizeof(void *);
                if (offset > size || sizeof(void *) > size - offset)
                  return TALOS_RT_INVALID_HANDLE;
                std::memcpy(data + offset, &publish->weak, sizeof(void *));
                return TALOS_RT_OK;
              });
          if (write != TALOS_RT_OK)
            return write;
          header->referenceBuffer = publish->replacement;
          header->referenceCapacity = publish->capacity;
          ++header->referenceCount;
          return TALOS_RT_OK;
        },
        &publish);
    if (status != TALOS_RT_OK)
      return status;
    if (!publish.retry)
      return indexContainerReferences(lane, container, path,
                                      snapshot.referenceCount);
  }
}

struct DetachedWatches {
  explicit DetachedWatches(talos_rt_object_v1 *owner) : owner(owner) {}
  talos_rt_object_v1 *owner = nullptr;
  std::vector<talos_rt_object_v1 *> detached;

  void flush() {
    for (talos_rt_object_v1 *buffer : detached)
      talos_rt_transfer_managed_ref_watch(owner, buffer, /*move=*/false);
    detached.clear();
  }
  ~DetachedWatches() { flush(); }
};

enum class SequentialReferenceMutation { Insert, Erase, Shrink, Clear };

talos_rt_status mutateSequentialReferences(
    talos_rt_object_v1 *container, ContainerHeader &header,
    SequentialReferenceMutation mutation, uint64_t index,
    std::vector<talos_rt_object_v1 *> *detached = nullptr) {
  if (header.referenceCount == 0)
    return TALOS_RT_OK;
  return accessBuffer(header.referenceBuffer, [&](uint8_t *data,
                                                  uint64_t size) {
    uint64_t bytes = header.referenceCount * sizeof(void *);
    if (bytes > size)
      return TALOS_RT_INVALID_HANDLE;
    auto *references = reinterpret_cast<talos_rt_object_v1 **>(data);
    uint64_t retained = 0;
    for (uint64_t ordinal = 0; ordinal != header.referenceCount; ++ordinal) {
      talos_rt_object_v1 *path = nullptr;
      talos_rt_status status = talos_rt_v1_weak_get(references[ordinal], &path);
      if (status != TALOS_RT_OK)
        return status;
      if (!path)
        continue;
      references[retained++] = references[ordinal];
      struct Update {
        talos_rt_object_v1 *container;
        ContainerHeader *owner;
        SequentialReferenceMutation mutation;
        uint64_t index;
        std::vector<talos_rt_object_v1 *> *detached;
      } update{container, &header, mutation, index, detached};
      status = talos_rt_managed_object_access(
          path, TALOS_RT_MANAGED_REFERENCE_PATH,
          [](void *opaque, uint8_t *object,
             uint64_t extent) -> talos_rt_status {
            if (extent != sizeof(ReferencePathHeader))
              return TALOS_RT_INVALID_HANDLE;
            auto *update = static_cast<Update *>(opaque);
            auto *path = reinterpret_cast<ReferencePathHeader *>(object);
            if (path->descriptor != &referencePathDescriptorToken ||
                path->selector != ReferenceSelector::Index ||
                path->owner != update->container || path->detached)
              return TALOS_RT_OK;
            bool detach = false;
            if (update->mutation == SequentialReferenceMutation::Insert) {
              if (path->index >= 0 &&
                  static_cast<uint64_t>(path->index) >= update->index)
                ++path->index;
              return TALOS_RT_OK;
            }
            if (update->mutation == SequentialReferenceMutation::Erase) {
              if (path->index >= 0 &&
                  static_cast<uint64_t>(path->index) == update->index)
                detach = true;
              else if (path->index >= 0 &&
                       static_cast<uint64_t>(path->index) > update->index)
                --path->index;
            } else if (update->mutation ==
                       SequentialReferenceMutation::Shrink) {
              detach = path->index >= 0 &&
                       static_cast<uint64_t>(path->index) >= update->index;
            } else {
              detach = true;
            }
            if (!detach)
              return TALOS_RT_OK;
            if (path->index >= 0 &&
                static_cast<uint64_t>(path->index) < update->owner->size) {
              uint64_t stride = elementStride(path->element);
              talos_rt_status copied = accessSequentialStorage(
                  *update->owner, [&](uint8_t *source, uint64_t sourceSize) {
                    uint64_t sourceOffset =
                        physicalIndex(*update->owner,
                                      static_cast<uint64_t>(path->index)) *
                        stride;
                    if (sourceOffset > sourceSize ||
                        stride > sourceSize - sourceOffset)
                      return TALOS_RT_INVALID_HANDLE;
                    return accessBuffer(
                        path->detachedValue,
                        [&](uint8_t *destination, uint64_t destinationSize) {
                          if (stride > destinationSize)
                            return TALOS_RT_INVALID_HANDLE;
                          std::memcpy(destination, source + sourceOffset,
                                      static_cast<size_t>(stride));
                          return TALOS_RT_OK;
                        });
                  });
              if (copied != TALOS_RT_OK)
                return copied;
            }
            path->detached = 1;
            if (update->detached && path->detachedValue) {
              TALOS_RT_TRY {
                update->detached->push_back(path->detachedValue);
              }
              TALOS_RT_CATCH(const std::bad_alloc &) {
                return TALOS_RT_OUT_OF_MEMORY;
              }
            }
            return TALOS_RT_OK;
          },
          &update);
      if (status != TALOS_RT_OK)
        return status;
    }
    header.referenceCount = retained;
    header.referenceIndex = nullptr;
    header.referenceIndexCapacity = 0;
    return TALOS_RT_OK;
  });
}

talos_rt_status swapSequentialReferences(talos_rt_object_v1 *container,
                                         ContainerHeader &header, uint64_t left,
                                         uint64_t right) {
  if (header.referenceCount == 0 || left == right)
    return TALOS_RT_OK;
  return accessBuffer(header.referenceBuffer, [&](uint8_t *data,
                                                  uint64_t size) {
    if (header.referenceCount > size / sizeof(void *))
      return TALOS_RT_INVALID_HANDLE;
    auto *references = reinterpret_cast<talos_rt_object_v1 **>(data);
    uint64_t retained = 0;
    for (uint64_t ordinal = 0; ordinal != header.referenceCount; ++ordinal) {
      talos_rt_object_v1 *path = nullptr;
      talos_rt_status status = talos_rt_v1_weak_get(references[ordinal], &path);
      if (status != TALOS_RT_OK)
        return status;
      if (!path)
        continue;
      references[retained++] = references[ordinal];
      struct Swap {
        talos_rt_object_v1 *container;
        uint64_t left;
        uint64_t right;
      } swap{container, left, right};
      status = talos_rt_managed_object_access(
          path, TALOS_RT_MANAGED_REFERENCE_PATH,
          [](void *opaque, uint8_t *object,
             uint64_t extent) -> talos_rt_status {
            if (extent != sizeof(ReferencePathHeader))
              return TALOS_RT_INVALID_HANDLE;
            auto *swap = static_cast<Swap *>(opaque);
            auto *path = reinterpret_cast<ReferencePathHeader *>(object);
            if (path->descriptor != &referencePathDescriptorToken ||
                path->selector != ReferenceSelector::Index ||
                path->owner != swap->container || path->detached ||
                path->index < 0)
              return TALOS_RT_OK;
            uint64_t index = static_cast<uint64_t>(path->index);
            if (index == swap->left)
              path->index = static_cast<int64_t>(swap->right);
            else if (index == swap->right)
              path->index = static_cast<int64_t>(swap->left);
            return TALOS_RT_OK;
          },
          &swap);
      if (status != TALOS_RT_OK)
        return status;
    }
    header.referenceCount = retained;
    header.referenceIndex = nullptr;
    header.referenceIndexCapacity = 0;
    return TALOS_RT_OK;
  });
}

template <bool Interned = false>
talos_rt_status initializeContainer(talos_rt_gc_lane_v1 *lane,
                                    talos_rt_container_kind_v1 kind,
                                    const talos_rt_element_type_v1 *element,
                                    uint64_t size, uint64_t bound,
                                    talos_rt_object_v1 **outContainer,
                                    bool isMailbox = false,
                                    const uint8_t *initialValues = nullptr) {
  if (!outContainer ||
      (!Interned && talos_rt_v1_element_type_validate(element) != TALOS_RT_OK))
    return TALOS_RT_INVALID_ARGUMENT;
  *outContainer = nullptr;
  if (kind == TALOS_RT_CONTAINER_QUEUE)
    size = std::min(size, queueElementLimit(bound));
  uint64_t capacity =
      size == 0
          ? 0
          : (kind == TALOS_RT_CONTAINER_QUEUE ? nextPowerOfTwo(size) : size);
  if (size != 0 && capacity == 0)
    return TALOS_RT_OUT_OF_RESOURCES;

  talos_rt_object_v1 *container = nullptr;
  talos_rt_status status = talos_rt_managed_allocate(
      lane, TALOS_RT_MANAGED_CONTAINER, sizeof(ContainerHeader),
      alignof(ContainerHeader), &containerDescriptorToken, &container);
  if (status != TALOS_RT_OK)
    return status;
  // The interned descriptor belongs to this lane's context. An empty
  // container needs no backing allocation. From allocation to publication
  // the active lane crosses no safepoint and no other lane has its handle.
  if (Interned && !capacity) {
    auto *header = reinterpret_cast<ContainerHeader *>(container);
    *header = {};
    header->descriptor = &containerDescriptorToken;
    header->kind = kind;
    header->isMailbox = isMailbox;
    header->element = element;
    header->bound = bound;
    header->epoch = 1;
    *outContainer = container;
    return TALOS_RT_OK;
  }
  talos_rt_gc_root_v1 root{};
  status = talos_rt_v1_gc_root_push(lane, &root, &container);
  if (status != TALOS_RT_OK)
    return status;
  if constexpr (!Interned) {
    talos_rt_context *context = talos_rt_managed_object_context(container);
    status = talos_rt_v1_element_type_register(context, element);
    if (status == TALOS_RT_OK) {
      element = talos_rt_managed_element_type_lookup(context, element->type_id);
      if (!element)
        status = TALOS_RT_INVALID_DESIGN;
    }
  }
  talos_rt_object_v1 *buffer = nullptr;
  if (status == TALOS_RT_OK)
    status = allocateBuffer(lane, capacity, elementStride(element), &buffer);
  if constexpr (Interned) {
    // Both objects are private to this lane and no safepoint follows before
    // publication.
    if (status == TALOS_RT_OK) {
      if (size != 0) {
        uint8_t *data =
            reinterpret_cast<uint8_t *>(buffer) + sizeof(BufferHeader);
        if (initialValues)
          std::memcpy(data, initialValues,
                      static_cast<size_t>(size * elementStride(element)));
        else
          initializeElementRange(element, data, size);
      }
      auto *header = reinterpret_cast<ContainerHeader *>(container);
      header->descriptor = &containerDescriptorToken;
      header->kind = kind;
      header->isMailbox = isMailbox;
      header->element = element;
      header->buffer = buffer;
      header->parentContainer = nullptr;
      header->size = size;
      header->capacity = capacity;
      header->bound = bound;
      header->epoch = 1;
      header->boxTypeID = 0;
      header->referenceBuffer = nullptr;
      header->referenceCount = 0;
      header->referenceCapacity = 0;
      header->referenceIndex = nullptr;
      header->referenceIndexCapacity = 0;
    }
    talos_rt_status popStatus = talos_rt_v1_gc_root_pop(lane, &root);
    if (status == TALOS_RT_OK) {
      *outContainer = container;
      return popStatus;
    }
    return status;
  }
  if (status == TALOS_RT_OK && size != 0)
    status = accessBuffer(buffer, [&](uint8_t *data, uint64_t extent) {
      uint64_t bytes = size * elementStride(element);
      if (bytes > extent)
        return TALOS_RT_INVALID_HANDLE;
      if (initialValues)
        std::memcpy(data, initialValues, static_cast<size_t>(bytes));
      else
        initializeElementRange(element, data, size);
      return TALOS_RT_OK;
    });
  if (status == TALOS_RT_OK) {
    struct Initialize {
      talos_rt_container_kind_v1 kind;
      const talos_rt_element_type_v1 *element;
      talos_rt_object_v1 *buffer;
      uint64_t size;
      uint64_t capacity;
      uint64_t bound;
      bool isMailbox;
    } initialize{kind, element, buffer, size, capacity, bound, isMailbox};
    status = talos_rt_managed_object_access(
        container, TALOS_RT_MANAGED_CONTAINER,
        [](void *environment, uint8_t *object,
           uint64_t extent) -> talos_rt_status {
          if (extent != sizeof(ContainerHeader))
            return TALOS_RT_INVALID_HANDLE;
          auto *initialize = static_cast<Initialize *>(environment);
          auto *header = reinterpret_cast<ContainerHeader *>(object);
          header->descriptor = &containerDescriptorToken;
          header->kind = initialize->kind;
          header->isMailbox = initialize->isMailbox;
          header->element = initialize->element;
          header->buffer = initialize->buffer;
          header->parentContainer = nullptr;
          header->size = initialize->size;
          header->capacity = initialize->capacity;
          header->bound = initialize->bound;
          header->epoch = 1;
          header->boxTypeID = 0;
          header->referenceBuffer = nullptr;
          header->referenceCount = 0;
          header->referenceCapacity = 0;
          header->referenceIndex = nullptr;
          header->referenceIndexCapacity = 0;
          return TALOS_RT_OK;
        },
        &initialize);
  }
  talos_rt_status popStatus = talos_rt_v1_gc_root_pop(lane, &root);
  if (status == TALOS_RT_OK) {
    *outContainer = container;
    return popStatus;
  }
  return status;
}

// An Interned element is the descriptor the lane's context registered for its
// type, so it needs no validation or registration.
template <bool Interned = false>
talos_rt_status
initializeAssoc(talos_rt_gc_lane_v1 *lane,
                const talos_rt_element_type_v1 *element,
                talos_rt_assoc_key_kind_v1 keyKind, uint64_t keyWidth,
                talos_rt_object_v1 **outContainer,
                const talos_rt_element_type_v1 *keyElement = nullptr,
                const uint64_t *keyPlan = nullptr) {
  if (!lane || !outContainer ||
      (!Interned && talos_rt_v1_element_type_validate(element) != TALOS_RT_OK))
    return TALOS_RT_INVALID_ARGUMENT;
  if (keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    // Element keys come only from talos_rt_v1_assoc_create_element_keyed,
    // which interns the key type and its plan.
    if (!keyElement || !keyPlan || keyWidth != keyElement->value_size * 8)
      return TALOS_RT_INVALID_ARGUMENT;
  } else if (keyElement || keyPlan) {
    return TALOS_RT_INVALID_ARGUMENT;
  } else if (keyKind == TALOS_RT_ASSOC_KEY_STRING ||
             keyKind == TALOS_RT_ASSOC_KEY_CLASS ||
             keyKind == TALOS_RT_ASSOC_KEY_PROCESS ||
             keyKind == TALOS_RT_ASSOC_KEY_WILDCARD) {
    if (keyWidth != 0)
      return TALOS_RT_INVALID_ARGUMENT;
  } else if ((keyKind != TALOS_RT_ASSOC_KEY_UNSIGNED &&
              keyKind != TALOS_RT_ASSOC_KEY_SIGNED) ||
             keyWidth == 0 || keyWidth > UINT64_MAX - 7) {
    return TALOS_RT_INVALID_ARGUMENT;
  }
  *outContainer = nullptr;
  talos_rt_object_v1 *container = nullptr;
  talos_rt_status status = talos_rt_managed_allocate(
      lane, TALOS_RT_MANAGED_CONTAINER, sizeof(ContainerHeader),
      alignof(ContainerHeader), &containerDescriptorToken, &container);
  if (status != TALOS_RT_OK)
    return status;
  talos_rt_gc_root_v1 root{};
  status = talos_rt_v1_gc_root_push(lane, &root, &container);
  if (status != TALOS_RT_OK)
    return status;
  if constexpr (!Interned) {
    talos_rt_context *context = talos_rt_managed_object_context(container);
    status = talos_rt_v1_element_type_register(context, element);
    if (status == TALOS_RT_OK) {
      element = talos_rt_managed_element_type_lookup(context, element->type_id);
      if (!element)
        status = TALOS_RT_INVALID_DESIGN;
    }
  }
  struct Initialize {
    const talos_rt_element_type_v1 *element;
    talos_rt_assoc_key_kind_v1 keyKind;
    uint64_t keyWidth;
    const talos_rt_element_type_v1 *keyElement;
    const uint64_t *keyPlan;
  } initialize{element, keyKind, keyWidth, keyElement, keyPlan};
  if (status == TALOS_RT_OK)
    status = talos_rt_managed_object_access(
        container, TALOS_RT_MANAGED_CONTAINER,
        [](void *environment, uint8_t *object,
           uint64_t extent) -> talos_rt_status {
          if (extent != sizeof(ContainerHeader))
            return TALOS_RT_INVALID_HANDLE;
          auto *initialize = static_cast<Initialize *>(environment);
          auto *header = reinterpret_cast<ContainerHeader *>(object);
          header->descriptor = &containerDescriptorToken;
          header->kind = TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY;
          header->element = initialize->element;
          header->parentContainer = nullptr;
          header->epoch = 1;
          header->boxTypeID = 0;
          header->keyKind = initialize->keyKind;
          header->keyWidth = initialize->keyWidth;
          header->associativeKey.element = initialize->keyElement;
          header->associativeKey.plan = initialize->keyPlan;
          header->referenceBuffer = nullptr;
          header->referenceCount = 0;
          header->referenceCapacity = 0;
          header->referenceIndex = nullptr;
          header->referenceIndexCapacity = 0;
          return TALOS_RT_OK;
        },
        &initialize);
  talos_rt_status popStatus = talos_rt_v1_gc_root_pop(lane, &root);
  if (status == TALOS_RT_OK) {
    *outContainer = container;
    return popStatus;
  }
  return status;
}

uint64_t physicalIndex(const ContainerHeader &header, uint64_t logical) {
  return header.kind == TALOS_RT_CONTAINER_QUEUE
             ? (header.head + logical) & (header.capacity - 1)
             : logical;
}

talos_rt_status ensureCapacity(talos_rt_gc_lane_v1 *lane,
                               talos_rt_object_v1 *container,
                               uint64_t required) {
  if (!lane || !container)
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_managed_object_context(container) !=
      talos_rt_managed_lane_context(lane))
    return TALOS_RT_INVALID_HANDLE;
  talos_rt_gc_root_v1 ownerRoot{};
  talos_rt_status status =
      talos_rt_v1_gc_root_push(lane, &ownerRoot, &container);
  if (status != TALOS_RT_OK)
    return status;
  while (status == TALOS_RT_OK) {
    ContainerHeader snapshot;
    status = snapshotHeader(container, snapshot);
    if (status != TALOS_RT_OK || snapshot.capacity >= required)
      break;
    if (!snapshot.capacity &&
        required <= talos::runtime_detail::inlineQueueCapacity &&
        supportsInlineQueue(snapshot)) {
      status = withContainerHeader(container, [&](ContainerHeader &current) {
        return current.capacity
                   ? TALOS_RT_OK
                   : startInlineQueue(talos_rt_managed_lane_context(lane),
                                      current);
      });
      continue;
    }
    uint64_t capacity =
        snapshot.kind == TALOS_RT_CONTAINER_QUEUE
            ? nextPowerOfTwo(std::max<uint64_t>(required, 4))
            : std::max(required,
                       snapshot.capacity + snapshot.capacity / 2 + UINT64_C(1));
    if (capacity == 0) {
      status = TALOS_RT_OUT_OF_RESOURCES;
      break;
    }
    talos_rt_object_v1 *replacement = nullptr;
    status = allocateBuffer(lane, capacity, elementStride(snapshot.element),
                            &replacement);
    if (status != TALOS_RT_OK)
      break;
    struct Publish {
      ContainerHeader snapshot;
      talos_rt_object_v1 *replacement;
      uint64_t capacity;
      bool retry = false;
    } publish{snapshot, replacement, capacity};
    status = talos_rt_managed_object_access(
        container, TALOS_RT_MANAGED_CONTAINER,
        [](void *environment, uint8_t *object,
           uint64_t extent) -> talos_rt_status {
          auto *publish = static_cast<Publish *>(environment);
          if (extent != sizeof(ContainerHeader))
            return TALOS_RT_INVALID_HANDLE;
          auto *current = reinterpret_cast<ContainerHeader *>(object);
          if (current->epoch != publish->snapshot.epoch ||
              current->buffer != publish->snapshot.buffer ||
              current->capacity != publish->snapshot.capacity) {
            publish->retry = true;
            return TALOS_RT_OK;
          }
          uint64_t stride = elementStride(current->element);
          talos_rt_status copyStatus = TALOS_RT_OK;
          if (current->size != 0) {
            copyStatus = accessSequentialStorage(
                *current, [&](uint8_t *source, uint64_t sourceSize) {
                  return accessBuffer(
                      publish->replacement,
                      [&](uint8_t *destination, uint64_t destinationSize) {
                        if (sourceSize < current->capacity * stride ||
                            destinationSize < publish->capacity * stride)
                          return TALOS_RT_INVALID_HANDLE;
                        for (uint64_t index = 0; index != current->size;
                             ++index)
                          std::memcpy(destination + index * stride,
                                      source + physicalIndex(*current, index) *
                                                   stride,
                                      static_cast<size_t>(stride));
                        return TALOS_RT_OK;
                      });
                });
          }
          if (copyStatus != TALOS_RT_OK)
            return copyStatus;
          current->buffer = publish->replacement;
          current->capacity = publish->capacity;
          current->head = 0;
          ++current->epoch;
          return TALOS_RT_OK;
        },
        &publish);
    if (status == TALOS_RT_OK && !publish.retry)
      break;
  }
  talos_rt_status popStatus = talos_rt_v1_gc_root_pop(lane, &ownerRoot);
  return status == TALOS_RT_OK ? popStatus : status;
}

uint64_t hashBytes(const char *bytes, uint64_t size) {
  // Preserve the container table's established seed; only serialized hashes
  // use the canonical stable-hash offset basis.
  constexpr uint64_t stringHashSeed = UINT64_C(1469598103934665603);
  uint64_t hash = stringHashSeed;
  for (uint64_t index = 0; index != size; ++index)
    hash = talos_stable_hash_append_byte(
        hash, static_cast<unsigned char>(bytes[index]));
  return hash;
}

struct StringView {
  const char *bytes = "";
  uint64_t size = 0;
  char inlineBytes[8] = {};
};

// String bytes and length are sufficient for formatting and concatenation.
// Only hash consumers read or initialize the immutable string's cache.
struct HashedStringView : StringView {
  uint64_t hash = 0;
};

talos_rt_object_v1 *heapStringObject(talos_rt_string_v1 string) {
  return talos_rt_object_from_managed_word(string);
}

bool isValidInlineString(talos_rt_string_v1 string) {
  if ((string & stringTagMask) != stringInlineTag)
    return false;
  uint8_t control = static_cast<uint8_t>(string);
  uint64_t length = (string >> 2) & 7;
  if ((control & UINT8_C(0xe0)) != 0 || length == 0)
    return false;
  uint64_t usedBits = 8 + length * 8;
  return usedBits == 64 || (string >> usedBits) == 0;
}

bool stringBelongsTo(talos_rt_context *context, talos_rt_string_v1 string) {
  if (string == 0)
    return true;
  if ((string & stringTagMask) == stringInlineTag)
    return isValidInlineString(string);
  return (string & stringTagMask) == 0 &&
         talos_rt_managed_object_belongs_to(context,
                                            heapStringObject(string)) &&
         talos_rt_managed_object_kind(heapStringObject(string)) ==
             TALOS_RT_MANAGED_STRING;
}

talos_rt_string_v1 encodeInlineString(const char *bytes, uint64_t size) {
  talos_rt_string_v1 string = (size << 2) | stringInlineTag;
  for (uint64_t index = 0; index != size; ++index)
    string |= static_cast<uint64_t>(static_cast<unsigned char>(bytes[index]))
              << (8 + index * 8);
  return string;
}

template <typename View>
talos_rt_status readString(talos_rt_string_v1 string, View &view) {
  view = {};
  if (string == 0)
    return TALOS_RT_OK;
  uint64_t tag = string & stringTagMask;
  if (tag == stringInlineTag) {
    if (!isValidInlineString(string))
      return TALOS_RT_INVALID_HANDLE;
    view.size = (string >> 2) & 7;
    for (uint64_t index = 0; index != view.size; ++index)
      view.inlineBytes[index] = static_cast<char>(string >> (8 + index * 8));
    view.bytes = view.inlineBytes;
    if constexpr (std::is_same_v<View, HashedStringView>)
      view.hash = hashBytes(view.bytes, view.size);
    return TALOS_RT_OK;
  }
  if (tag != 0)
    return TALOS_RT_INVALID_HANDLE;
  talos_rt_object_v1 *object = heapStringObject(string);
  if (!object)
    return TALOS_RT_INVALID_HANDLE;
  struct Read {
    View *view;
  } read{&view};
  return talos_rt_managed_object_access(
      object, TALOS_RT_MANAGED_STRING,
      [](void *environment, uint8_t *object,
         uint64_t extent) -> talos_rt_status {
        auto *read = static_cast<Read *>(environment);
        if (extent < sizeof(StringHeader) + 1)
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<StringHeader *>(object);
        if (header->descriptor != &stringDescriptorToken)
          return TALOS_RT_INVALID_HANDLE;
        uint64_t length = extent - sizeof(StringHeader) - 1;
        const char *bytes =
            reinterpret_cast<const char *>(object + sizeof(StringHeader));
        if (bytes[length] != '\0')
          return TALOS_RT_INVALID_HANDLE;
        read->view->bytes = bytes;
        read->view->size = length;
        if constexpr (std::is_same_v<View, HashedStringView>) {
          uint64_t hash = header->hash.load(std::memory_order_relaxed);
          if (hash == 0) {
            hash = hashBytes(bytes, length);
            header->hash.store(hash, std::memory_order_relaxed);
          }
          read->view->hash = hash;
        }
        return TALOS_RT_OK;
      },
      &read);
}

talos_rt_status createString(talos_rt_gc_lane_v1 *lane, const char *bytes,
                             uint64_t size, talos_rt_string_v1 *outString) {
  if (!outString || (!bytes && size != 0))
    return TALOS_RT_INVALID_ARGUMENT;
  *outString = 0;
  if (size == 0)
    return TALOS_RT_OK;
  if (size <= 7) {
    *outString = encodeInlineString(bytes, size);
    return TALOS_RT_OK;
  }
  if (!lane || size > UINT64_MAX - sizeof(StringHeader) - 1)
    return TALOS_RT_OUT_OF_RESOURCES;

  talos_rt_object_v1 *result = nullptr;
  talos_rt_status status = talos_rt_managed_allocate(
      lane, TALOS_RT_MANAGED_STRING, sizeof(StringHeader) + size + 1,
      alignof(StringHeader), &stringDescriptorToken, &result);
  if (status != TALOS_RT_OK)
    return status;
  struct Initialize {
    const char *bytes;
    uint64_t size;
  } initialize{bytes, size};
  status = talos_rt_managed_object_access(
      result, TALOS_RT_MANAGED_STRING,
      [](void *environment, uint8_t *object,
         uint64_t extent) -> talos_rt_status {
        auto *initialize = static_cast<Initialize *>(environment);
        if (extent != sizeof(StringHeader) + initialize->size + 1)
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<StringHeader *>(object);
        header->descriptor = &stringDescriptorToken;
        header->hash.store(0, std::memory_order_relaxed);
        char *destination =
            reinterpret_cast<char *>(object + sizeof(StringHeader));
        std::memcpy(destination, initialize->bytes,
                    static_cast<size_t>(initialize->size));
        destination[initialize->size] = '\0';
        return TALOS_RT_OK;
      },
      &initialize);
  if (status == TALOS_RT_OK)
    *outString = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(result));
  return status;
}

int32_t compareViews(const StringView &left, const StringView &right,
                     bool insensitive) {
  uint64_t common = std::min(left.size, right.size);
  if (!insensitive && common != 0) {
    int compared =
        std::memcmp(left.bytes, right.bytes, static_cast<size_t>(common));
    if (compared != 0)
      return compared < 0 ? -1 : 1;
  }
  if (!insensitive)
    return left.size == right.size ? 0 : (left.size < right.size ? -1 : 1);
  for (uint64_t index = 0; index != common; ++index) {
    unsigned char a = static_cast<unsigned char>(left.bytes[index]);
    unsigned char b = static_cast<unsigned char>(right.bytes[index]);
    if (insensitive) {
      if (a >= 'A' && a <= 'Z')
        a = static_cast<unsigned char>(a + ('a' - 'A'));
      if (b >= 'A' && b <= 'Z')
        b = static_cast<unsigned char>(b + ('a' - 'A'));
    }
    if (a != b)
      return a < b ? -1 : 1;
  }
  if (left.size == right.size)
    return 0;
  return left.size < right.size ? -1 : 1;
}

} // namespace

talos_rt_status talos_rt_coverage_tuple_queue_snapshot(
    talos_rt_context *context, talos_rt_object_v1 *queue,
    uint64_t expectedElementType, uint64_t expectedProvenanceSpan,
    bool expectedFourState, uint64_t maximumElements,
    CoverageTupleQueueSnapshot &output) {
  output = {};
  if (!context || !expectedElementType || !expectedProvenanceSpan ||
      expectedProvenanceSpan > UINT64_MAX - 7)
    return TALOS_RT_INVALID_ARGUMENT;
  const uint64_t expectedValueSize = (expectedProvenanceSpan + 7) / 8;
  if (expectedValueSize > std::numeric_limits<size_t>::max() ||
      expectedValueSize > talos::coverage::ParseLimits{}.maxSectionBytes)
    return TALOS_RT_OUT_OF_RESOURCES;
  output.valueSize = expectedValueSize;
  output.fourState = expectedFourState;
  // A default-initialized queue is the canonical empty value. Its erased
  // handle carries no element descriptor, so the trusted static CrossValType
  // layout supplies the otherwise unobservable type.
  if (!queue)
    return TALOS_RT_OK;
  if (!talos_rt_managed_object_belongs_to(context, queue) ||
      talos_rt_managed_object_kind(queue) != TALOS_RT_MANAGED_CONTAINER)
    return TALOS_RT_INVALID_HANDLE;

  ContainerHeader header;
  talos_rt_status status = snapshotHeader(queue, header);
  if (status != TALOS_RT_OK)
    return status;
  if (header.kind != TALOS_RT_CONTAINER_QUEUE || header.bound != UINT64_MAX ||
      !header.element || header.element->kind != TALOS_RT_ELEMENT_AGGREGATE ||
      header.element->type_id != expectedElementType ||
      header.element->flags !=
          (expectedFourState ? TALOS_RT_ELEMENT_FOUR_STATE : 0) ||
      header.element->value_size != expectedValueSize ||
      header.element->bit_width != expectedValueSize * 8 ||
      header.element->trace || header.size > maximumElements)
    return TALOS_RT_INVALID_DESIGN;
  if (header.size && expectedValueSize > UINT64_MAX / header.size)
    return TALOS_RT_OUT_OF_RESOURCES;
  const uint64_t planeBytes = header.size * expectedValueSize;
  if (planeBytes > std::numeric_limits<size_t>::max() ||
      planeBytes > talos::coverage::ParseLimits{}.maxSectionBytes)
    return TALOS_RT_OUT_OF_RESOURCES;

  TALOS_RT_TRY {
    output.value.resize(static_cast<size_t>(planeBytes));
    if (expectedFourState)
      output.unknown.resize(static_cast<size_t>(planeBytes));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }

  if (header.size) {
    const uint64_t stride = elementStride(header.element);
    status = accessBuffer(header.buffer, [&](uint8_t *data, uint64_t size) {
      for (uint64_t index = 0; index != header.size; ++index) {
        const uint64_t physical = physicalIndex(header, index);
        if (physical > UINT64_MAX / stride)
          return TALOS_RT_INVALID_HANDLE;
        const uint64_t sourceOffset = physical * stride;
        if (sourceOffset > size || stride > size - sourceOffset)
          return TALOS_RT_INVALID_HANDLE;
        const uint64_t destinationOffset = index * expectedValueSize;
        std::memcpy(output.value.data() + destinationOffset,
                    data + sourceOffset, expectedValueSize);
        if (expectedFourState)
          std::memcpy(output.unknown.data() + destinationOffset,
                      data + sourceOffset + expectedValueSize,
                      expectedValueSize);
      }
      return TALOS_RT_OK;
    });
    if (status != TALOS_RT_OK) {
      output = {};
      return status;
    }
  }
  output.count = header.size;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_coverage_set_snapshot(talos_rt_context *context,
                                               talos_rt_object_v1 *container,
                                               uint64_t expectedBitWidth,
                                               uint32_t expectedElementKind,
                                               bool expectedFourState,
                                               uint64_t maximumElements,
                                               CoverageSetSnapshot &output) {
  output = {};
  const bool integral = expectedElementKind == TALOS_RT_ELEMENT_BITS ||
                        expectedElementKind == TALOS_RT_ELEMENT_LOGIC;
  const bool real = expectedElementKind == TALOS_RT_ELEMENT_REAL;
  if (!context || !expectedBitWidth || (!integral && !real) ||
      (expectedElementKind == TALOS_RT_ELEMENT_LOGIC) != expectedFourState ||
      (real && ((expectedBitWidth != 32 && expectedBitWidth != 64) ||
                expectedFourState)) ||
      expectedBitWidth > UINT64_MAX - 7)
    return TALOS_RT_INVALID_ARGUMENT;
  const uint64_t expectedValueSize = (expectedBitWidth + 7) / 8;
  if (expectedValueSize > std::numeric_limits<size_t>::max() ||
      expectedValueSize > talos::coverage::ParseLimits{}.maxSectionBytes)
    return TALOS_RT_OUT_OF_RESOURCES;
  output.valueSize = expectedValueSize;
  output.bitWidth = expectedBitWidth;
  output.elementKind = expectedElementKind;
  output.fourState = expectedFourState;
  // A default-initialized dynamic array or queue is the canonical empty
  // value. The trusted static expression descriptor supplies its otherwise
  // unavailable element shape.
  if (!container)
    return TALOS_RT_OK;
  if (!talos_rt_managed_object_belongs_to(context, container) ||
      talos_rt_managed_object_kind(container) != TALOS_RT_MANAGED_CONTAINER)
    return TALOS_RT_INVALID_HANDLE;

  ContainerHeader header;
  talos_rt_status status = snapshotHeader(container, header);
  if (status != TALOS_RT_OK)
    return status;
  const bool sequential = header.kind == TALOS_RT_CONTAINER_DYNAMIC_ARRAY ||
                          header.kind == TALOS_RT_CONTAINER_QUEUE;
  if (!sequential || !header.element ||
      header.element->kind != expectedElementKind ||
      header.element->flags !=
          (expectedFourState ? TALOS_RT_ELEMENT_FOUR_STATE : 0) ||
      header.element->value_size != expectedValueSize ||
      header.element->bit_width != expectedBitWidth || header.element->trace ||
      header.size > maximumElements)
    return TALOS_RT_INVALID_DESIGN;
  if (header.size && expectedValueSize > UINT64_MAX / header.size)
    return TALOS_RT_OUT_OF_RESOURCES;
  const uint64_t planeBytes = header.size * expectedValueSize;
  if (planeBytes > std::numeric_limits<size_t>::max() ||
      planeBytes > talos::coverage::ParseLimits{}.maxSectionBytes)
    return TALOS_RT_OUT_OF_RESOURCES;

  TALOS_RT_TRY {
    output.value.resize(static_cast<size_t>(planeBytes));
    if (expectedFourState)
      output.unknown.resize(static_cast<size_t>(planeBytes));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }

  if (header.size) {
    const uint64_t stride = elementStride(header.element);
    status = accessSequentialStorage(header, [&](uint8_t *data, uint64_t size) {
      for (uint64_t index = 0; index != header.size; ++index) {
        const uint64_t physical = physicalIndex(header, index);
        if (physical > UINT64_MAX / stride)
          return TALOS_RT_INVALID_HANDLE;
        const uint64_t sourceOffset = physical * stride;
        if (sourceOffset > size || stride > size - sourceOffset)
          return TALOS_RT_INVALID_HANDLE;
        const uint64_t destinationOffset = index * expectedValueSize;
        std::memcpy(output.value.data() + destinationOffset,
                    data + sourceOffset, expectedValueSize);
        if (expectedFourState)
          std::memcpy(output.unknown.data() + destinationOffset,
                      data + sourceOffset + expectedValueSize,
                      expectedValueSize);
      }
      return TALOS_RT_OK;
    });
    if (status != TALOS_RT_OK) {
      output = {};
      return status;
    }
  }

  if (integral && expectedBitWidth % 8) {
    const uint8_t padding =
        static_cast<uint8_t>(~((uint16_t{1} << (expectedBitWidth % 8)) - 1));
    for (uint64_t index = 0; index != header.size; ++index) {
      const uint64_t tail = (index + 1) * expectedValueSize - 1;
      if ((output.value[tail] & padding) ||
          (expectedFourState && (output.unknown[tail] & padding))) {
        output = {};
        return TALOS_RT_INVALID_DESIGN;
      }
    }
  }
  output.count = header.size;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_validate_string(talos_rt_context *context,
                                         talos_rt_string_v1 string) noexcept {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  return stringBelongsTo(context, string) ? TALOS_RT_OK
                                          : TALOS_RT_INVALID_HANDLE;
}

void talos_rt_managed_trace_runtime_object(talos_rt_managed_kind_v1 kind,
                                           uint8_t *object, uint64_t extent,
                                           ManagedTraceVisit visit,
                                           void *environment) noexcept {
  // Keeping this dispatch centralized prevents runtime values from being
  // interpreted as class descriptors.
  switch (kind) {
  case TALOS_RT_MANAGED_CONTAINER: {
    if (extent != sizeof(ContainerHeader))
      return;
    auto *header = reinterpret_cast<ContainerHeader *>(object);
    talos_rt_context *context = talos_rt_managed_object_context(
        reinterpret_cast<talos_rt_object_v1 *>(object));
    if (header->descriptor != &containerDescriptorToken || !header->element ||
        header->size > header->capacity)
      return;
    visit(environment, header->buffer);
    visit(environment, header->ordered);
    visit(environment, header->defaultValue);
    visit(environment, header->parentContainer);
    visit(environment, header->referenceBuffer);
    visit(environment, header->referenceIndex);
    std::pair<ManagedTraceVisit, void *> adapter{visit, environment};
    if (header->referenceBuffer && header->referenceCount != 0 &&
        header->referenceCount <= header->referenceCapacity &&
        talos_rt_managed_object_kind(header->referenceBuffer) ==
            TALOS_RT_MANAGED_BUFFER) {
      uint64_t referenceExtent =
          talos_rt_managed_object_extent(header->referenceBuffer);
      uint64_t referenceBytes = 0;
      if (multiplyFits(header->referenceCapacity, sizeof(void *),
                       referenceBytes) &&
          referenceExtent >= sizeof(BufferHeader) + referenceBytes) {
        auto *references = reinterpret_cast<talos_rt_object_v1 **>(
            reinterpret_cast<uint8_t *>(header->referenceBuffer) +
            sizeof(BufferHeader));
        for (uint64_t index = 0; index != header->referenceCount; ++index)
          visit(environment, references[index]);
      }
    }
    if (header->hasDefault && header->defaultValue &&
        talos_rt_managed_object_kind(header->defaultValue) ==
            TALOS_RT_MANAGED_BUFFER) {
      uint64_t defaultExtent =
          talos_rt_managed_object_extent(header->defaultValue);
      auto *defaultBuffer = reinterpret_cast<uint8_t *>(header->defaultValue);
      if (defaultExtent >=
              sizeof(BufferHeader) + elementStride(header->element) &&
          reinterpret_cast<BufferHeader *>(defaultBuffer)->descriptor ==
              &bufferDescriptorToken)
        enumerateTraceSlots(
            context, defaultBuffer + sizeof(BufferHeader),
            header->element->trace,
            [](void *opaque, talos_rt_object_v1 **root) {
              auto *pair =
                  static_cast<std::pair<ManagedTraceVisit, void *> *>(opaque);
              pair->first(pair->second, root ? *root : nullptr);
            },
            &adapter);
    }
    if (!header->buffer || header->size == 0 ||
        talos_rt_managed_object_kind(header->buffer) != TALOS_RT_MANAGED_BUFFER)
      return;
    uint64_t bufferExtent = talos_rt_managed_object_extent(header->buffer);
    if (bufferExtent < sizeof(BufferHeader))
      return;
    auto *buffer = reinterpret_cast<uint8_t *>(header->buffer);
    auto *bufferHeader = reinterpret_cast<BufferHeader *>(buffer);
    bool associative = header->kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY;
    uint64_t stride = associative ? assocSlotStride(header->element)
                                  : elementStride(header->element);
    uint64_t required = 0;
    if (bufferHeader->descriptor != &bufferDescriptorToken ||
        !multiplyFits(header->capacity, stride, required) ||
        required > bufferExtent - sizeof(BufferHeader))
      return;
    uint8_t *data = buffer + sizeof(BufferHeader);
    if (associative) {
      uint64_t valueOffset = assocValueOffset(header->element);
      for (uint64_t index = 0; index != header->capacity; ++index) {
        auto *slot = reinterpret_cast<AssocSlot *>(data + index * stride);
        if (slot->hash == emptyAssocHash)
          continue;
        if (header->keyKind == TALOS_RT_ASSOC_KEY_CLASS ||
            header->keyKind == TALOS_RT_ASSOC_KEY_WILDCARD ||
            header->keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
          visit(environment, slot->object);
        } else if (slot->string != 0 && (slot->string & stringTagMask) == 0) {
          visit(environment, heapStringObject(slot->string));
        }
        enumerateTraceSlots(
            context, reinterpret_cast<uint8_t *>(slot) + valueOffset,
            header->element->trace,
            [](void *opaque, talos_rt_object_v1 **root) {
              auto *pair =
                  static_cast<std::pair<ManagedTraceVisit, void *> *>(opaque);
              pair->first(pair->second, root ? *root : nullptr);
            },
            &adapter);
      }
    } else {
      for (uint64_t index = 0; index != header->size; ++index)
        enumerateTraceSlots(
            context, data + physicalIndex(*header, index) * stride,
            header->element->trace,
            [](void *opaque, talos_rt_object_v1 **slot) {
              auto *pair =
                  static_cast<std::pair<ManagedTraceVisit, void *> *>(opaque);
              pair->first(pair->second, slot ? *slot : nullptr);
            },
            &adapter);
    }
    return;
  }
  case TALOS_RT_MANAGED_STRING:
  case TALOS_RT_MANAGED_BUFFER:
  case TALOS_RT_MANAGED_KEY_BLOB:
    return;
  case TALOS_RT_MANAGED_REFERENCE_PATH: {
    if (extent != sizeof(ReferencePathHeader))
      return;
    auto *path = reinterpret_cast<ReferencePathHeader *>(object);
    talos_rt_context *context = talos_rt_managed_object_context(
        reinterpret_cast<talos_rt_object_v1 *>(object));
    std::pair<ManagedTraceVisit, void *> adapter{visit, environment};
    if (path->descriptor != &referencePathDescriptorToken || !path->element ||
        (path->selector != ReferenceSelector::StringCharacter &&
         path->selector != ReferenceSelector::AggregateElement &&
         !isCovergroupReference(path->selector) && !path->owner))
      return;
    if (path->owner)
      visit(environment, path->owner);
    visit(environment, path->watchOwner);
    visit(environment, path->detachedValue);
    if (path->selector == ReferenceSelector::Associative &&
        path->key.string != 0 && (path->key.string & stringTagMask) == 0)
      visit(environment, heapStringObject(path->key.string));
    if (path->selector == ReferenceSelector::Associative &&
        path->keyUnknown != 0 && (path->keyUnknown & stringTagMask) == 0)
      visit(environment, heapStringObject(path->keyUnknown));
    if (path->selector == ReferenceSelector::Associative &&
        (path->key.kind == TALOS_RT_ASSOC_KEY_CLASS ||
         path->key.kind == TALOS_RT_ASSOC_KEY_WILDCARD ||
         path->key.kind == TALOS_RT_ASSOC_KEY_ELEMENT))
      visit(environment, path->key.object);
    if (path->detachedValue &&
        talos_rt_managed_object_kind(path->detachedValue) ==
            TALOS_RT_MANAGED_BUFFER) {
      uint64_t detachedExtent =
          talos_rt_managed_object_extent(path->detachedValue);
      uint64_t stride = elementStride(path->element);
      if (detachedExtent >= sizeof(BufferHeader) + stride) {
        uint8_t *value = reinterpret_cast<uint8_t *>(path->detachedValue) +
                         sizeof(BufferHeader);
        enumerateTraceSlots(
            context, value, path->element->trace,
            [](void *opaque, talos_rt_object_v1 **root) {
              auto *pair =
                  static_cast<std::pair<ManagedTraceVisit, void *> *>(opaque);
              pair->first(pair->second, root ? *root : nullptr);
            },
            &adapter);
      }
    }
    return;
  }
  default:
    return;
  }
}

extern "C" talos_rt_status
talos_rt_v1_string_create(talos_rt_gc_lane_v1 *lane, const char *bytes,
                          uint64_t size, talos_rt_string_v1 *outString) {
  return createString(lane, bytes, size, outString);
}

namespace {

/// Roots the heap strings a string default table has created so far.
struct CreatedStringRoots {
  std::vector<talos_rt_object_v1 *> objects;

  static void enumerate(void *opaque, ManagedRootVisit visit,
                        void *environment) {
    for (talos_rt_object_v1 *&object :
         static_cast<CreatedStringRoots *>(opaque)->objects)
      visit(environment, &object);
  }
};

/// Stores `word` at bit `offset` of `value`, whose bit k is bit k % 8 of
/// byte k / 8.
void storeWordAtBit(uint8_t *value, uint64_t offset, uint64_t word) {
  if (offset % 8 == 0) {
    std::memcpy(value + offset / 8, &word, sizeof(word));
    return;
  }
  for (unsigned bit = 0; bit != 64; ++bit) {
    uint8_t mask = static_cast<uint8_t>(1u << ((offset + bit) % 8));
    uint8_t &byte = value[(offset + bit) / 8];
    byte = ((word >> bit) & 1) ? (byte | mask) : (byte & ~mask);
  }
}

/// Stores the strings of a string default table (see
/// talos_rt_v1_strings_create_at) into `value`, and appends the heap objects
/// it creates to `created`, if given, while they are still rooted.
talos_rt_status createStringsAt(talos_rt_gc_lane_v1 *lane, uint8_t *value,
                                uint64_t valueSize, const uint64_t *table,
                                uint64_t words,
                                std::vector<talos_rt_object_v1 *> *created) {
  if (!table || words == 0 || (!value && valueSize != 0) ||
      valueSize > UINT64_MAX / 8)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t position = 0;
  auto next = [&](uint64_t &word) {
    if (position == words)
      return false;
    word = table[position++];
    return true;
  };
  uint64_t literalCount = 0;
  if (!next(literalCount) || literalCount > words)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::vector<std::string> literals(static_cast<size_t>(literalCount));
    for (std::string &literal : literals) {
      uint64_t size = 0;
      if (!next(size) || size == 0 || (size - 1) / 8 >= words - position)
        return TALOS_RT_INVALID_ARGUMENT;
      literal.resize(static_cast<size_t>(size));
      for (uint64_t begin = 0; begin < size; begin += 8) {
        uint64_t word = 0;
        if (!next(word))
          return TALOS_RT_INVALID_ARGUMENT;
        for (uint64_t byte = 0; byte != 8 && begin + byte < size; ++byte)
          literal[static_cast<size_t>(begin + byte)] =
              static_cast<char>(word >> (byte * 8));
      }
    }
    uint64_t placementCount = 0;
    if (!next(placementCount) || placementCount > (words - position) / 2 ||
        (words - position) != placementCount * 2)
      return TALOS_RT_INVALID_ARGUMENT;
    for (uint64_t index = 0; index != placementCount; ++index) {
      uint64_t offset = table[position + index * 2];
      if (offset > valueSize * 8 || valueSize * 8 - offset < 64 ||
          table[position + index * 2 + 1] >= literalCount)
        return TALOS_RT_INVALID_ARGUMENT;
    }
    // Allocating a string may collect, so the strings already created stay
    // rooted until they are stored.
    CreatedStringRoots roots;
    roots.objects.reserve(literals.size());
    ManagedRootProvider provider{};
    if (lane) {
      talos_rt_status pushed = talos_rt_managed_roots_push(
          lane, &provider, CreatedStringRoots::enumerate, &roots);
      if (pushed != TALOS_RT_OK)
        return pushed;
    }
    std::vector<talos_rt_string_v1> strings(literals.size(), 0);
    talos_rt_status status = TALOS_RT_OK;
    for (size_t index = 0; index != literals.size() && status == TALOS_RT_OK;
         ++index) {
      status = createString(lane, literals[index].data(),
                            literals[index].size(), &strings[index]);
      if (status == TALOS_RT_OK && (strings[index] & stringTagMask) == 0)
        roots.objects.push_back(heapStringObject(strings[index]));
    }
    if (status == TALOS_RT_OK) {
      for (uint64_t index = 0; index != placementCount; ++index)
        storeWordAtBit(value, table[position + index * 2],
                       strings[table[position + index * 2 + 1]]);
      if (created)
        created->insert(created->end(), roots.objects.begin(),
                        roots.objects.end());
    }
    if (lane) {
      talos_rt_status popped = talos_rt_managed_roots_pop(lane, &provider);
      if (status == TALOS_RT_OK)
        status = popped;
    }
    return status;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

} // namespace

extern "C" talos_rt_status
talos_rt_v1_strings_create_at(talos_rt_gc_lane_v1 *lane, uint8_t *value,
                              uint64_t valueSize, const uint64_t *table,
                              uint64_t words) {
  return createStringsAt(lane, value, valueSize, table, words, nullptr);
}

extern "C" talos_rt_status
talos_rt_v1_string_concat(talos_rt_gc_lane_v1 *lane, talos_rt_string_v1 left,
                          talos_rt_string_v1 right,
                          talos_rt_string_v1 *outString) {
  const talos_rt_string_span_v1 spans[] = {{left}, {right}};
  return talos_rt_v1_string_concat_many(lane, spans, 2, outString);
}

extern "C" talos_rt_status talos_rt_v1_string_concat_many(
    talos_rt_gc_lane_v1 *lane, const talos_rt_string_span_v1 *spans,
    uint64_t spanCount, talos_rt_string_v1 *outString) {
  static_assert(sizeof(talos_rt_string_span_v1) ==
                sizeof(talos_rt_managed_word_v1));
  if (!outString || (!spans && spanCount != 0))
    return TALOS_RT_INVALID_ARGUMENT;
  if (spanCount > std::numeric_limits<size_t>::max())
    return TALOS_RT_OUT_OF_RESOURCES;
  *outString = 0;
  uint64_t total = 0;
  uint64_t nonempty = 0;
  talos_rt_string_v1 only = 0;
  for (uint64_t index = 0; index != spanCount; ++index) {
    StringView view;
    talos_rt_status status = readString(spans[index].string, view);
    if (status != TALOS_RT_OK)
      return status;
    if (view.size > UINT64_MAX - total)
      return TALOS_RT_OUT_OF_RESOURCES;
    total += view.size;
    if (view.size != 0) {
      ++nonempty;
      only = spans[index].string;
    }
  }
  if (nonempty == 0)
    return TALOS_RT_OK;
  if (nonempty == 1) {
    *outString = only;
    return TALOS_RT_OK;
  }
  if (total <= 7) {
    char bytes[7];
    uint64_t offset = 0;
    for (uint64_t index = 0; index != spanCount; ++index) {
      StringView view;
      talos_rt_status status = readString(spans[index].string, view);
      if (status != TALOS_RT_OK)
        return status;
      std::memcpy(bytes + offset, view.bytes, static_cast<size_t>(view.size));
      offset += view.size;
    }
    *outString = encodeInlineString(bytes, total);
    return TALOS_RT_OK;
  }
  if (!lane || total > UINT64_MAX - sizeof(StringHeader) - 1)
    return TALOS_RT_OUT_OF_RESOURCES;

  std::vector<talos_rt_managed_word_v1> rootWords;
  rootWords.reserve(static_cast<size_t>(spanCount));
  for (uint64_t index = 0; index != spanCount; ++index)
    rootWords.push_back(spans[index].string);
  talos_rt_gc_managed_root_range_v1 rootRange{};
  talos_rt_status status = talos_rt_v1_gc_managed_root_range_push(
      lane, &rootRange, rootWords.data(), spanCount);
  if (status != TALOS_RT_OK)
    return status;
  talos_rt_object_v1 *result = nullptr;
  status = talos_rt_managed_allocate(
      lane, TALOS_RT_MANAGED_STRING, sizeof(StringHeader) + total + 1,
      alignof(StringHeader), &stringDescriptorToken, &result);
  if (status == TALOS_RT_OK) {
    struct Initialize {
      const talos_rt_managed_word_v1 *strings;
      uint64_t count;
      uint64_t total;
    } initialize{rootWords.data(), spanCount, total};
    status = talos_rt_managed_object_access(
        result, TALOS_RT_MANAGED_STRING,
        [](void *environment, uint8_t *object,
           uint64_t extent) -> talos_rt_status {
          auto *initialize = static_cast<Initialize *>(environment);
          if (extent != sizeof(StringHeader) + initialize->total + 1)
            return TALOS_RT_INVALID_HANDLE;
          auto *header = reinterpret_cast<StringHeader *>(object);
          header->descriptor = &stringDescriptorToken;
          header->hash.store(0, std::memory_order_relaxed);
          char *destination =
              reinterpret_cast<char *>(object + sizeof(StringHeader));
          uint64_t offset = 0;
          for (uint64_t index = 0; index != initialize->count; ++index) {
            StringView view;
            talos_rt_status readStatus =
                readString(initialize->strings[index], view);
            if (readStatus != TALOS_RT_OK)
              return readStatus;
            std::memcpy(destination + offset, view.bytes,
                        static_cast<size_t>(view.size));
            offset += view.size;
          }
          destination[initialize->total] = '\0';
          return TALOS_RT_OK;
        },
        &initialize);
    if (status == TALOS_RT_OK)
      *outString = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(result));
  }
  talos_rt_status popStatus =
      talos_rt_v1_gc_managed_root_range_pop(lane, &rootRange);
  return status == TALOS_RT_OK ? popStatus : status;
}

extern "C" talos_rt_status
talos_rt_v1_string_repeat(talos_rt_gc_lane_v1 *lane, talos_rt_string_v1 string,
                          uint64_t count, talos_rt_string_v1 *outString) {
  if (!outString)
    return TALOS_RT_INVALID_ARGUMENT;
  *outString = 0;
  StringView view;
  talos_rt_status status = readString(string, view);
  if (status != TALOS_RT_OK)
    return status;
  if (count == 0 || view.size == 0)
    return TALOS_RT_OK;
  if (count == 1) {
    *outString = string;
    return TALOS_RT_OK;
  }
  if (view.size > UINT64_MAX / count)
    return TALOS_RT_OUT_OF_RESOURCES;
  uint64_t total = view.size * count;
  if (total > std::string{}.max_size())
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY {
    std::string bytes;
    bytes.reserve(static_cast<size_t>(total));
    for (uint64_t index = 0; index != count; ++index)
      bytes.append(view.bytes, static_cast<size_t>(view.size));
    return createString(lane, bytes.data(), total, outString);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

template <bool PreserveNulls>
static talos_rt_status stringFromPacked(talos_rt_gc_lane_v1 *lane,
                                       const void *value, const void *unknown,
                                       uint64_t bitWidth,
                                       talos_rt_string_v1 *outString) {
  if (!outString || bitWidth == 0 || !value)
    return TALOS_RT_INVALID_ARGUMENT;
  *outString = 0;
  if (bitWidth > UINT64_MAX - 7)
    return TALOS_RT_OUT_OF_RESOURCES;
  uint64_t byteCount = (bitWidth + 7) / 8;
  if (byteCount > std::string{}.max_size())
    return TALOS_RT_OUT_OF_RESOURCES;
  const auto *valueBytes = static_cast<const uint8_t *>(value);
  const auto *unknownBytes = static_cast<const uint8_t *>(unknown);
  TALOS_RT_TRY {
    std::string bytes;
    bytes.reserve(static_cast<size_t>(byteCount));
    // Packed planes are little-endian. Start at the most-significant byte.
    // Ordinary string conversion drops NUL bytes. $sscanf treats them as
    // whitespace (IEEE 1800-2023 21.3.4.3, lrm-2023.txt:44144-44146).
    for (uint64_t index = 0; index != byteCount; ++index) {
      uint64_t source = byteCount - index - 1;
      uint8_t byte = valueBytes[source];
      if (unknownBytes)
        byte &= static_cast<uint8_t>(~unknownBytes[source]);
      if (index == 0 && (bitWidth & 7) != 0)
        byte &= static_cast<uint8_t>((UINT32_C(1) << (bitWidth & 7)) - 1);
      if (PreserveNulls || byte != 0)
        bytes.push_back(static_cast<char>(byte));
    }
    return createString(lane, bytes.data(), bytes.size(), outString);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) {
    return TALOS_RT_OUT_OF_RESOURCES;
  }
}

extern "C" talos_rt_status talos_rt_v1_string_from_packed(
    talos_rt_gc_lane_v1 *lane, const void *value, const void *unknown,
    uint64_t bitWidth, talos_rt_string_v1 *outString) {
  return stringFromPacked<false>(lane, value, unknown, bitWidth, outString);
}

extern "C" talos_rt_status talos_rt_v1_string_scan_source_packed(
    talos_rt_gc_lane_v1 *lane, const void *value, const void *unknown,
    uint64_t bitWidth, talos_rt_string_v1 *outString) {
  return stringFromPacked<true>(lane, value, unknown, bitWidth, outString);
}

extern "C" talos_rt_status
talos_rt_v1_string_to_packed(talos_rt_string_v1 string, void *value,
                             void *unknown, uint64_t bitWidth) {
  if (!value || bitWidth == 0 || bitWidth > UINT64_MAX - 7)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t byteCount = (bitWidth + 7) / 8;
  std::memset(value, 0, static_cast<size_t>(byteCount));
  if (unknown)
    std::memset(unknown, 0, static_cast<size_t>(byteCount));
  StringView view;
  talos_rt_status status = readString(string, view);
  if (status != TALOS_RT_OK)
    return status;
  uint64_t copied = std::min(view.size, byteCount);
  auto *output = static_cast<uint8_t *>(value);
  // Assignment to a narrower packed destination retains the rightmost bytes.
  for (uint64_t index = 0; index != copied; ++index)
    output[index] = static_cast<uint8_t>(view.bytes[view.size - index - 1]);
  if ((bitWidth & 7) != 0)
    output[byteCount - 1] &=
        static_cast<uint8_t>((UINT32_C(1) << (bitWidth & 7)) - 1);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_string_view(talos_rt_string_v1 string,
                                                   char scratch[8],
                                                   const char **outBytes,
                                                   uint64_t *outSize) {
  if (!scratch || !outBytes || !outSize)
    return TALOS_RT_INVALID_ARGUMENT;
  *outBytes = "";
  *outSize = 0;
  StringView view;
  talos_rt_status status = readString(string, view);
  if (status == TALOS_RT_OK) {
    *outSize = view.size;
    if (string != 0 && (string & stringTagMask) == stringInlineTag) {
      std::memcpy(scratch, view.bytes, static_cast<size_t>(view.size));
      scratch[view.size] = '\0';
      *outBytes = scratch;
    } else {
      *outBytes = view.bytes;
    }
  }
  return status;
}

extern "C" uint64_t talos_rt_v1_string_length(talos_rt_string_v1 string) {
  StringView view;
  return readString(string, view) == TALOS_RT_OK ? view.size : 0;
}

extern "C" uint64_t talos_rt_v1_string_hash(talos_rt_string_v1 string) {
  HashedStringView view;
  return readString(string, view) == TALOS_RT_OK ? view.hash : hashBytes("", 0);
}

extern "C" uint32_t talos_rt_v1_string_getc(talos_rt_string_v1 string,
                                            int64_t index) {
  StringView view;
  if (index < 0 || readString(string, view) != TALOS_RT_OK ||
      static_cast<uint64_t>(index) >= view.size)
    return 0;
  return static_cast<unsigned char>(view.bytes[index]);
}

extern "C" talos_rt_status
talos_rt_v1_string_putc(talos_rt_gc_lane_v1 *lane, talos_rt_string_v1 string,
                        int64_t index, uint32_t character,
                        talos_rt_string_v1 *outString) {
  if (!outString)
    return TALOS_RT_INVALID_ARGUMENT;
  *outString = 0;
  StringView view;
  talos_rt_status status = readString(string, view);
  if (status != TALOS_RT_OK)
    return status;
  if ((character & 0xff) == 0 || index < 0 ||
      static_cast<uint64_t>(index) >= view.size) {
    *outString = string;
    return TALOS_RT_OK;
  }
  if (static_cast<unsigned char>(view.bytes[index]) ==
      static_cast<unsigned char>(character)) {
    *outString = string;
    return TALOS_RT_OK;
  }
  TALOS_RT_TRY {
    std::string bytes(view.bytes, static_cast<size_t>(view.size));
    bytes[static_cast<size_t>(index)] = static_cast<char>(character);
    return createString(lane, bytes.data(), view.size, outString);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

extern "C" talos_rt_status
talos_rt_v1_string_substr(talos_rt_gc_lane_v1 *lane, talos_rt_string_v1 string,
                          int64_t left, int64_t right,
                          talos_rt_string_v1 *outString) {
  if (!outString)
    return TALOS_RT_INVALID_ARGUMENT;
  *outString = 0;
  StringView view;
  talos_rt_status status = readString(string, view);
  if (status != TALOS_RT_OK)
    return status;
  if (left < 0 || right < left || static_cast<uint64_t>(right) >= view.size)
    return TALOS_RT_OK;
  if (left == 0 && static_cast<uint64_t>(right) + 1 == view.size) {
    *outString = string;
    return TALOS_RT_OK;
  }
  TALOS_RT_TRY {
    uint64_t size = static_cast<uint64_t>(right - left) + 1;
    std::string bytes(view.bytes + left, static_cast<size_t>(size));
    return createString(lane, bytes.data(), size, outString);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

extern "C" int32_t talos_rt_v1_string_compare(talos_rt_string_v1 left,
                                              talos_rt_string_v1 right) {
  if (left == right)
    return 0;
  StringView leftView;
  StringView rightView;
  if (readString(left, leftView) != TALOS_RT_OK ||
      readString(right, rightView) != TALOS_RT_OK)
    return 0;
  return compareViews(leftView, rightView, false);
}

extern "C" int32_t
talos_rt_v1_string_compare_insensitive(talos_rt_string_v1 left,
                                       talos_rt_string_v1 right) {
  StringView leftView;
  StringView rightView;
  if (readString(left, leftView) != TALOS_RT_OK ||
      readString(right, rightView) != TALOS_RT_OK)
    return 0;
  return compareViews(leftView, rightView, true);
}

extern "C" talos_rt_status
talos_rt_v1_string_case_convert(talos_rt_gc_lane_v1 *lane,
                                talos_rt_string_v1 string, uint32_t toUpper,
                                talos_rt_string_v1 *outString) {
  if (!outString || toUpper > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  *outString = 0;
  StringView view;
  talos_rt_status status = readString(string, view);
  if (status != TALOS_RT_OK || view.size == 0)
    return status;
  TALOS_RT_TRY {
    std::string bytes(view.bytes, static_cast<size_t>(view.size));
    bool changed = false;
    for (char &character : bytes) {
      unsigned char value = static_cast<unsigned char>(character);
      unsigned char converted = value;
      if (toUpper && value >= 'a' && value <= 'z')
        converted = static_cast<unsigned char>(value - ('a' - 'A'));
      if (!toUpper && value >= 'A' && value <= 'Z')
        converted = static_cast<unsigned char>(value + ('a' - 'A'));
      changed |= converted != value;
      character = static_cast<char>(converted);
    }
    if (!changed) {
      *outString = string;
      return TALOS_RT_OK;
    }
    return createString(lane, bytes.data(), view.size, outString);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

namespace {

// Scanning skips NUL along with whitespace: converting a packed variable to a
// string left-pads it with NUL bytes, and those are padding rather than input.
bool scanSpace(char character) {
  return character == ' ' || character == '\t' || character == '\n' ||
         character == '\r' || character == '\f' || character == '\v' ||
         character == '\0';
}

bool scanDigit(char character, uint32_t radix) {
  unsigned char value = static_cast<unsigned char>(character);
  if (character == '_')
    return true;
  if (radix != 10 && (character == 'x' || character == 'X' ||
                      character == 'z' || character == 'Z' || character == '?'))
    return true;
  uint32_t digit = value >= '0' && value <= '9'   ? value - '0'
                   : value >= 'a' && value <= 'f' ? value - 'a' + 10
                   : value >= 'A' && value <= 'F' ? value - 'A' + 10
                                                  : 0xffffffffu;
  return digit < radix;
}

// The span the conversion letter claims, starting at `index`, or an empty
// span when nothing matched. Every conversion but %c first skips whitespace.
uint64_t scanFieldExtent(const StringView &view, uint64_t &index,
                         uint32_t specifier, uint64_t width) {
  char letter =
      static_cast<char>(std::tolower(static_cast<unsigned char>(specifier)));
  if (letter == 'c') {
    if (index >= view.size)
      return 0;
    uint64_t extent = width == 0 ? 1 : std::min(width, view.size - index);
    index += extent;
    return extent;
  }
  while (index < view.size && scanSpace(view.bytes[index]))
    ++index;
  uint64_t start = index;
  uint64_t limit =
      width == 0 || width >= view.size - index ? view.size : index + width;
  if (letter == 's') {
    while (index < limit && !scanSpace(view.bytes[index]))
      ++index;
    return index - start;
  }
  if (letter == 'v') {
    char logic = 0;
    if (limit - index < 3 ||
        !talos_rt_parse_strength_field(view.bytes + index, 3, logic))
      return 0;
    index += 3;
    return 3;
  }
  bool real = letter == 'e' || letter == 'f' || letter == 'g' || letter == 't';
  if (index < limit && (real || letter == 'd') &&
      (view.bytes[index] == '+' || view.bytes[index] == '-'))
    ++index;
  // Decimal represents an unknown whole value with exactly one X/Z/? field;
  // unlike the power-of-two formats, it does not admit unknown digits mixed
  // with known digits.
  if (letter == 'd' && index == start && index < limit &&
      (view.bytes[index] == 'x' || view.bytes[index] == 'X' ||
       view.bytes[index] == 'z' || view.bytes[index] == 'Z' ||
       view.bytes[index] == '?')) {
    ++index;
  } else if (real) {
    while (index < limit &&
           (scanDigit(view.bytes[index], 10) || view.bytes[index] == '.'))
      ++index;
    if (index < limit &&
        (view.bytes[index] == 'e' || view.bytes[index] == 'E')) {
      uint64_t exponent = index + 1;
      if (exponent < limit &&
          (view.bytes[exponent] == '+' || view.bytes[exponent] == '-'))
        ++exponent;
      if (exponent < limit && scanDigit(view.bytes[exponent], 10)) {
        index = exponent;
        while (index < limit && scanDigit(view.bytes[index], 10))
          ++index;
      }
    }
  } else {
    uint32_t radix = letter == 'b'   ? 2
                     : letter == 'o' ? 8
                     : letter == 'd' ? 10
                                     : 16;
    bool haveDigit = false;
    while (index < limit && scanDigit(view.bytes[index], radix)) {
      haveDigit |= view.bytes[index] != '_';
      ++index;
    }
    if (!haveDigit)
      index = start;
  }
  // A lone sign is not a field.
  return index == start || (index == start + 1 && (view.bytes[start] == '+' ||
                                                   view.bytes[start] == '-'))
             ? (index = start, 0)
             : index - start;
}

// Keep the first unconsumed byte on a failed match. At end of input the
// cursor therefore reaches the length even if the directive assigned nothing
// (IEEE 1800-2023 21.3.4.3, lrm-2023.txt:44292-44296 and 44311-44318).
talos_rt_status recordStringScanCursor(uint64_t index, uint32_t *outCursor) {
  if (index > UINT32_MAX)
    return TALOS_RT_OUT_OF_RESOURCES;
  *outCursor = static_cast<uint32_t>(index);
  return TALOS_RT_OK;
}

} // namespace

extern "C" talos_rt_status talos_rt_v1_string_scan_field(
    talos_rt_gc_lane_v1 *lane, talos_rt_string_v1 input, uint32_t cursor,
    const char *prefix, uint64_t prefixSize, uint32_t specifier, uint64_t width,
    talos_rt_string_v1 *outField, uint32_t *outCursor, uint32_t *outOk) {
  if (!outField || !outCursor || !outOk || (!prefix && prefixSize != 0))
    return TALOS_RT_INVALID_ARGUMENT;
  *outField = 0;
  *outCursor = cursor;
  *outOk = 0;
  StringView view;
  talos_rt_status status = readString(input, view);
  if (status != TALOS_RT_OK)
    return status;
  if (cursor > view.size)
    return TALOS_RT_OK;
  uint64_t index = cursor;
  for (uint64_t position = 0; position != prefixSize; ++position) {
    if (scanSpace(prefix[position])) {
      while (index < view.size && scanSpace(view.bytes[index]))
        ++index;
      continue;
    }
    if (index >= view.size || view.bytes[index] != prefix[position])
      return recordStringScanCursor(index, outCursor);
    ++index;
  }
  // IEEE 1800-2017 21.3.4.3: %m returns the current hierarchical path but
  // consumes no field bytes. The compiler supplies the path; this primitive
  // only matches the preceding format text and advances past that prefix.
  char letter =
      static_cast<char>(std::tolower(static_cast<unsigned char>(specifier)));
  if (letter == 'm') {
    *outCursor = static_cast<uint32_t>(index);
    *outOk = 1;
    return TALOS_RT_OK;
  }
  uint64_t extent = scanFieldExtent(view, index, specifier, width);
  if (extent == 0)
    return recordStringScanCursor(index, outCursor);
  if (letter == 'v') {
    char logic = 0;
    if (!talos_rt_parse_strength_field(view.bytes + index - extent, extent,
                                       logic))
      return TALOS_RT_OK;
    status = createString(lane, &logic, 1, outField);
  } else {
    status = createString(lane, view.bytes + index - extent, extent, outField);
  }
  if (status != TALOS_RT_OK)
    return status;
  *outCursor = static_cast<uint32_t>(index);
  *outOk = 1;
  return TALOS_RT_OK;
}

extern "C" TALOS_RT_FEATURE_TEXT talos_rt_status
talos_rt_v1_string_scan_dynamic(
    talos_rt_context *context, talos_rt_gc_lane_v1 *lane,
    talos_rt_string_v1 input, uint32_t cursor, talos_rt_string_v1 format,
    uint32_t planCursor, uint32_t enabled, uint32_t finalize,
    uint64_t allowedSpecifiers, uint64_t rawTwoStateBytes,
    uint64_t rawFourStateBytes, talos_rt_string_v1 *outField,
    uint32_t *outCursor, uint32_t *outPlanCursor, uint32_t *outSpecifier,
    uint32_t *outOk) {
  if (!context || !lane || !outField || !outCursor || !outPlanCursor ||
      !outSpecifier || !outOk || enabled > 1 || finalize > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_managed_lane_context(lane) != context)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_status ownership = talos_rt_validate_string(context, input);
  if (ownership != TALOS_RT_OK)
    return ownership;
  ownership = talos_rt_validate_string(context, format);
  if (ownership != TALOS_RT_OK)
    return ownership;
  *outField = 0;
  *outCursor = cursor;
  *outPlanCursor = planCursor;
  *outSpecifier = 0;
  *outOk = 0;
  if (!enabled)
    return TALOS_RT_OK;

  std::shared_ptr<const DynamicScanPlan> plan;
  talos_rt_status status = talos_rt_dynamic_scan_plan(context, format, plan);
  if (status != TALOS_RT_OK)
    return status;
  if (!plan->error.empty()) {
    std::fprintf(stderr, "talos: malformed dynamic $sscanf conversion '%s'\n",
                 plan->error.c_str());
    return TALOS_RT_INVALID_ARGUMENT;
  }
  if (planCursor > plan->conversions.size()) {
    std::fprintf(stderr, "talos: invalid dynamic $sscanf format cursor\n");
    return TALOS_RT_INVALID_ARGUMENT;
  }
  StringView view;
  status = readString(input, view);
  if (status != TALOS_RT_OK)
    return status;
  uint64_t index = cursor;

  auto matchPrefix = [&](std::string_view prefix, uint64_t &position) {
    uint64_t candidate = position;
    for (char expected : prefix) {
      if (scanSpace(expected)) {
        while (candidate < view.size && scanSpace(view.bytes[candidate]))
          ++candidate;
      } else if (candidate == view.size || view.bytes[candidate] != expected) {
        position = candidate;
        return false;
      } else {
        ++candidate;
      }
    }
    position = candidate;
    return true;
  };
  auto letter = [](uint32_t specifier) {
    return static_cast<char>(
        std::tolower(static_cast<unsigned char>(static_cast<char>(specifier))));
  };
  auto allowed = [&](uint32_t specifier) {
    char normalized = letter(specifier);
    return normalized >= 'a' && normalized <= 'z' &&
           (allowedSpecifiers &
            (UINT64_C(1) << static_cast<unsigned>(normalized - 'a'))) != 0;
  };
  auto conversionKind = [&](uint32_t specifier) {
    switch (letter(specifier)) {
    case 's':
    case 'c':
      return TALOS_RT_SCAN_DYNAMIC_TEXT;
    case 'm':
      return TALOS_RT_SCAN_DYNAMIC_HIERARCHY;
    case 'e':
    case 'f':
    case 'g':
      return TALOS_RT_SCAN_DYNAMIC_REAL;
    case 't':
      return TALOS_RT_SCAN_DYNAMIC_TIME;
    case 'b':
    case 'v':
      return TALOS_RT_SCAN_DYNAMIC_LOGIC2;
    case 'o':
      return TALOS_RT_SCAN_DYNAMIC_LOGIC8;
    case 'd':
      return TALOS_RT_SCAN_DYNAMIC_LOGIC10;
    case 'u':
      return TALOS_RT_SCAN_DYNAMIC_RAW2;
    case 'z':
      return TALOS_RT_SCAN_DYNAMIC_RAW4;
    default:
      return TALOS_RT_SCAN_DYNAMIC_LOGIC16;
    }
  };

  for (size_t ordinal = planCursor; ordinal != plan->conversions.size();
       ++ordinal) {
    const DynamicScanConversion &conversion = plan->conversions[ordinal];
    char normalized = letter(conversion.specifier);
    if (!conversion.suppressed) {
      if (finalize) {
        std::fprintf(stderr,
                     "talos: dynamic $sscanf format has more conversions "
                     "than destinations\n");
        return TALOS_RT_INVALID_ARGUMENT;
      }
      if (!allowed(conversion.specifier)) {
        std::fprintf(stderr,
                     "talos: dynamic $sscanf %%%c is incompatible with "
                     "destination %u\n",
                     static_cast<char>(conversion.specifier), planCursor + 1);
        return TALOS_RT_INVALID_ARGUMENT;
      }
    }

    uint64_t next = index;
    if (!matchPrefix(conversion.prefix, next))
      return recordStringScanCursor(next, outCursor);
    if (normalized == 'u' || normalized == 'z') {
      uint64_t rawSize =
          normalized == 'u' ? rawTwoStateBytes : rawFourStateBytes;
      if (conversion.suppressed)
        rawSize = conversion.width;
      if (rawSize == 0) {
        std::fprintf(stderr,
                     "talos: dynamic $sscanf assignment suppression for "
                     "raw %%%c requires an explicit byte count\n",
                     static_cast<char>(conversion.specifier));
        return TALOS_RT_INVALID_ARGUMENT;
      }
      if (!conversion.suppressed && conversion.width != 0 &&
          rawSize > conversion.width)
        return TALOS_RT_OK;
      if (rawSize > view.size - std::min<uint64_t>(next, view.size))
        return recordStringScanCursor(next, outCursor);
      if (!conversion.suppressed) {
        status = createString(lane, view.bytes + next, rawSize, outField);
        if (status != TALOS_RT_OK)
          return status;
      }
      next += rawSize;
    } else if (normalized != 'm') {
      uint64_t fieldBegin = next;
      uint64_t extent =
          scanFieldExtent(view, next, conversion.specifier, conversion.width);
      if (extent == 0)
        return recordStringScanCursor(next, outCursor);
      if (!conversion.suppressed) {
        if (normalized == 'v') {
          char logic = 0;
          if (!talos_rt_parse_strength_field(view.bytes + fieldBegin, extent,
                                             logic))
            return TALOS_RT_OK;
          status = createString(lane, &logic, 1, outField);
        } else {
          status =
              createString(lane, view.bytes + fieldBegin, extent, outField);
        }
        if (status != TALOS_RT_OK)
          return status;
      }
    }
    index = next;
    *outPlanCursor = static_cast<uint32_t>(ordinal + 1);
    if (!conversion.suppressed) {
      if (index > UINT32_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
      *outCursor = static_cast<uint32_t>(index);
      *outSpecifier = conversionKind(conversion.specifier);
      *outOk = 1;
      return TALOS_RT_OK;
    }
  }

  if (!finalize) {
    std::fprintf(stderr,
                 "talos: dynamic $sscanf format has fewer conversions than "
                 "destinations\n");
    return TALOS_RT_INVALID_ARGUMENT;
  }
  uint64_t next = index;
  if (!matchPrefix(plan->suffix, next))
    return recordStringScanCursor(next, outCursor);
  if (next > UINT32_MAX)
    return TALOS_RT_OUT_OF_RESOURCES;
  *outCursor = static_cast<uint32_t>(next);
  *outPlanCursor = static_cast<uint32_t>(plan->conversions.size());
  *outOk = 1;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_string_scan_raw(
    talos_rt_string_v1 input, uint32_t cursor, const char *prefix,
    uint64_t prefixSize, uint64_t rawSize, uint64_t bitWidth,
    uint32_t fourState, uint64_t maxWidth, void *value, uint64_t valueSize,
    void *unknown, uint64_t unknownSize, uint32_t *outCursor, uint32_t *outOk) {
  auto expectedSize = bitWidth
                          ? talos_rt_scan_raw_size(bitWidth, fourState != 0)
                          : std::optional<uint64_t>(rawSize);
  uint64_t packedSize = bitWidth / 8 + (bitWidth % 8 != 0);
  if (!outCursor || !outOk || fourState > 1 || !expectedSize || rawSize == 0 ||
      *expectedSize != rawSize ||
      rawSize > std::numeric_limits<size_t>::max() ||
      packedSize > std::numeric_limits<size_t>::max() ||
      !validBytes(prefix, prefixSize) ||
      (bitWidth &&
       (!validBytes(value, valueSize) || !validBytes(unknown, unknownSize) ||
        valueSize < packedSize || unknownSize < packedSize)))
    return TALOS_RT_INVALID_ARGUMENT;
  *outCursor = cursor;
  *outOk = 0;
  if (bitWidth) {
    std::memset(value, 0, static_cast<size_t>(packedSize));
    std::memset(unknown, 0, static_cast<size_t>(packedSize));
  }
  StringView view;
  talos_rt_status status = readString(input, view);
  if (status != TALOS_RT_OK)
    return status;
  if (cursor > view.size)
    return TALOS_RT_OK;
  uint64_t index = cursor;
  for (uint64_t position = 0; position != prefixSize; ++position) {
    if (scanSpace(prefix[position])) {
      while (index < view.size && scanSpace(view.bytes[index]))
        ++index;
      continue;
    }
    if (index >= view.size || view.bytes[index] != prefix[position])
      return recordStringScanCursor(index, outCursor);
    ++index;
  }
  if (maxWidth != 0 && rawSize > maxWidth)
    return TALOS_RT_OK;
  if (rawSize > view.size - index)
    return recordStringScanCursor(index, outCursor);
  if (bitWidth && !talos_rt_decode_scan_raw(view.bytes + index, rawSize,
                                            bitWidth, fourState != 0, value,
                                            valueSize, unknown, unknownSize))
    return TALOS_RT_INVALID_ARGUMENT;
  index += rawSize;
  if (index > UINT32_MAX)
    return TALOS_RT_OUT_OF_RESOURCES;
  *outCursor = static_cast<uint32_t>(index);
  *outOk = 1;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_string_parse_integer(talos_rt_string_v1 string, uint32_t radix,
                                 uint64_t *outValue) {
  if (!outValue || (radix != 2 && radix != 8 && radix != 10 && radix != 16))
    return TALOS_RT_INVALID_ARGUMENT;
  *outValue = 0;
  StringView view;
  talos_rt_status status = readString(string, view);
  if (status != TALOS_RT_OK)
    return status;
  // IEEE 1800-2023 6.16.9: the scan accepts only leading digits and
  // underscores. It does not skip white space or parse a sign.
  uint64_t value = 0;
  for (uint64_t index = 0; index < view.size; ++index) {
    unsigned char character = static_cast<unsigned char>(view.bytes[index]);
    if (character == '_')
      continue;
    uint32_t digit =
        character >= '0' && character <= '9'   ? character - '0'
        : character >= 'a' && character <= 'f' ? character - 'a' + 10
        : character >= 'A' && character <= 'F' ? character - 'A' + 10
                                               : UINT32_MAX;
    if (digit >= radix)
      break;
    value = value * radix + digit;
  }
  *outValue = value;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_string_parse_logic(talos_rt_string_v1 string, uint32_t radix,
                               uint64_t *outValue, uint64_t *outUnknown) {
  if (!outValue || !outUnknown ||
      (radix != 2 && radix != 8 && radix != 10 && radix != 16))
    return TALOS_RT_INVALID_ARGUMENT;
  *outValue = 0;
  *outUnknown = 0;
  StringView view;
  talos_rt_status status = readString(string, view);
  if (status != TALOS_RT_OK)
    return status;
  uint64_t index = 0;
  while (index < view.size && scanSpace(view.bytes[index]))
    ++index;
  bool negative = false;
  if (index < view.size &&
      (view.bytes[index] == '+' || view.bytes[index] == '-')) {
    negative = view.bytes[index] == '-';
    ++index;
  }
  uint64_t value = 0;
  uint64_t unknown = 0;
  for (; index < view.size; ++index) {
    unsigned char character = static_cast<unsigned char>(view.bytes[index]);
    if (character == '_')
      continue;
    bool isX = character == 'x' || character == 'X';
    bool isZ = character == 'z' || character == 'Z' || character == '?';
    if ((isX || isZ) && radix != 10) {
      value *= radix;
      unknown = unknown * radix + (radix - 1);
      if (isZ)
        value += radix - 1;
      continue;
    }
    uint32_t digit =
        character >= '0' && character <= '9'   ? character - '0'
        : character >= 'a' && character <= 'f' ? character - 'a' + 10
        : character >= 'A' && character <= 'F' ? character - 'A' + 10
                                               : UINT32_MAX;
    if (digit >= radix)
      break;
    value = value * radix + digit;
    unknown *= radix;
  }
  if (negative) {
    if (unknown) {
      value = 0;
      unknown = UINT64_MAX;
    } else {
      value = uint64_t{0} - value;
    }
  }
  *outValue = value;
  *outUnknown = unknown;
  return TALOS_RT_OK;
}

// Converts a matched decimal subject sequence independently of setlocale(),
// as std::from_chars does. Emscripten's musl always uses '.'.
double talos_rt_parse_real_in_c_locale(const char *spelling) {
#if defined(_WIN32)
  static const _locale_t locale = _create_locale(LC_ALL, "C");
  if (locale)
    return _strtod_l(spelling, nullptr, locale);
#elif !defined(__EMSCRIPTEN__)
  static const locale_t locale = newlocale(LC_ALL_MASK, "C", locale_t{});
  if (locale)
    return strtod_l(spelling, nullptr, locale);
#endif
  return std::strtod(spelling, nullptr);
}

std::from_chars_result
talos_rt_from_chars_real(const char *first, const char *last, double &value) {
  auto isDigit = [](char byte) { return byte >= '0' && byte <= '9'; };
  auto startsWith = [&](const char *at, std::string_view word) {
    if (static_cast<size_t>(last - at) < word.size())
      return false;
    for (size_t index = 0; index != word.size(); ++index)
      if ((at[index] | 0x20) != word[index])
        return false;
    return true;
  };
  // The general format admits no leading white space, '+' or hexadecimal
  // form; a value takes its sign only from a leading '-'.
  const char *cursor = first;
  bool negative = cursor != last && *cursor == '-';
  if (negative)
    ++cursor;
  if (startsWith(cursor, "inf")) {
    cursor += startsWith(cursor, "infinity") ? 8 : 3;
    value = negative ? -std::numeric_limits<double>::infinity()
                     : std::numeric_limits<double>::infinity();
    return {cursor, std::errc{}};
  }
  if (startsWith(cursor, "nan")) {
    cursor += 3;
    if (cursor != last && *cursor == '(') {
      const char *close = cursor + 1;
      while (close != last &&
             (isDigit(*close) || *close == '_' ||
              ((*close | 0x20) >= 'a' && (*close | 0x20) <= 'z')))
        ++close;
      if (close != last && *close == ')')
        cursor = close + 1;
    }
    value = std::copysign(std::numeric_limits<double>::quiet_NaN(),
                          negative ? -1.0 : 1.0);
    return {cursor, std::errc{}};
  }
  bool digits = false;
  bool nonzero = false;
  auto scanDigits = [&] {
    for (; cursor != last && isDigit(*cursor); ++cursor) {
      digits = true;
      nonzero |= *cursor != '0';
    }
  };
  scanDigits();
  if (cursor != last && *cursor == '.') {
    ++cursor;
    scanDigits();
  }
  if (!digits)
    return {first, std::errc::invalid_argument};
  // An exponent without digits is not part of the subject sequence.
  if (cursor != last && (*cursor == 'e' || *cursor == 'E')) {
    const char *exponent = cursor + 1;
    if (exponent != last && (*exponent == '+' || *exponent == '-'))
      ++exponent;
    if (exponent != last && isDigit(*exponent)) {
      while (exponent != last && isDigit(*exponent))
        ++exponent;
      cursor = exponent;
    }
  }
  double parsed =
      talos_rt_parse_real_in_c_locale(std::string(first, cursor).c_str());
  // Overflow rounds to infinity and underflow to zero; subnormals are values.
  if (std::isinf(parsed) || (parsed == 0.0 && nonzero))
    return {cursor, std::errc::result_out_of_range};
  value = parsed;
  return {cursor, std::errc{}};
}

extern "C" talos_rt_status
talos_rt_v1_string_parse_real(talos_rt_string_v1 string, double *outValue) {
  if (!outValue)
    return TALOS_RT_INVALID_ARGUMENT;
  *outValue = 0.0;
  StringView view;
  talos_rt_status status = readString(string, view);
  if (status != TALOS_RT_OK)
    return status;
  TALOS_RT_TRY {
    std::string spelling;
    spelling.reserve(static_cast<size_t>(view.size));
    for (uint64_t index = 0; index != view.size; ++index)
      if (view.bytes[index] != '_')
        spelling.push_back(view.bytes[index]);
    const char *begin = spelling.data();
    const char *end = begin + spelling.size();
    while (begin != end && (*begin == ' ' || *begin == '\t' || *begin == '\n' ||
                            *begin == '\r' || *begin == '\f' || *begin == '\v'))
      ++begin;
    double value = 0.0;
    auto parsed = talos_rt_from_chars_real(begin, end, value);
    if (parsed.ec == std::errc{})
      *outValue = value;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

extern "C" talos_rt_status
talos_rt_v1_string_parse_real_constant(talos_rt_string_v1 string,
                                       double *outValue) {
  if (!outValue)
    return TALOS_RT_INVALID_ARGUMENT;
  *outValue = 0.0;
  StringView view;
  talos_rt_status status = readString(string, view);
  if (status != TALOS_RT_OK)
    return status;
  // IEEE 1800-2023 6.16.10 scans the real-constant syntax of 5.7.2,
  //   unsigned_number [. unsigned_number] [exp [sign] unsigned_number],
  // and stops before the first character that cannot extend it. White space,
  // a sign and a leading decimal point never conform, and a fraction or an
  // exponent without its digits is not part of the constant.
  auto isDigit = [&](uint64_t index) {
    return index < view.size && view.bytes[index] >= '0' &&
           view.bytes[index] <= '9';
  };
  auto scanNumber = [&](uint64_t index) {
    if (!isDigit(index))
      return index;
    while (isDigit(index) || (index < view.size && view.bytes[index] == '_'))
      ++index;
    return index;
  };
  uint64_t end = scanNumber(0);
  if (end == 0)
    return TALOS_RT_OK;
  if (end < view.size && view.bytes[end] == '.')
    if (uint64_t fraction = scanNumber(end + 1); fraction != end + 1)
      end = fraction;
  bool negativeExponent = false;
  if (end < view.size && (view.bytes[end] == 'e' || view.bytes[end] == 'E')) {
    uint64_t exponent = end + 1;
    bool negative = exponent < view.size && view.bytes[exponent] == '-';
    if (exponent < view.size &&
        (view.bytes[exponent] == '+' || view.bytes[exponent] == '-'))
      ++exponent;
    if (uint64_t digits = scanNumber(exponent); digits != exponent) {
      end = digits;
      negativeExponent = negative;
    }
  }
  TALOS_RT_TRY {
    std::string spelling;
    spelling.reserve(static_cast<size_t>(end));
    for (uint64_t index = 0; index != end; ++index)
      if (view.bytes[index] != '_')
        spelling.push_back(view.bytes[index]);
    double value = 0.0;
    auto parsed = talos_rt_from_chars_real(
        spelling.data(), spelling.data() + spelling.size(), value);
    if (parsed.ec == std::errc{}) {
      *outValue = value;
    } else if (parsed.ec == std::errc::result_out_of_range) {
      // A conforming spelling is out of range only by magnitude, which the
      // decimal exponent of its leading nonzero digit decides: it rounds to
      // infinity above the largest double and to zero below the smallest.
      size_t exponentStart = spelling.find_first_of("eE");
      std::string_view mantissa(spelling.data(),
                                std::min(exponentStart, spelling.size()));
      size_t point = std::min(mantissa.find('.'), mantissa.size());
      size_t leading = mantissa.find_first_of("123456789");
      int64_t magnitude = leading < point
                              ? static_cast<int64_t>(point - leading) - 1
                              : -static_cast<int64_t>(leading - point);
      int64_t exponent = 0;
      if (exponentStart != std::string::npos)
        for (char digit : std::string_view(spelling).substr(exponentStart + 1))
          if (digit >= '0' && digit <= '9')
            exponent = std::min<int64_t>(exponent * 10 + (digit - '0'),
                                         int64_t{1} << 40);
      magnitude += negativeExponent ? -exponent : exponent;
      *outValue = magnitude > 0 ? std::numeric_limits<double>::infinity() : 0.0;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

extern "C" talos_rt_status
talos_rt_v1_string_format_integer(talos_rt_gc_lane_v1 *lane, uint64_t value,
                                  uint32_t radix, uint32_t isSigned,
                                  talos_rt_string_v1 *outString) {
  if (!outString || isSigned > 1 ||
      (radix != 2 && radix != 8 && radix != 10 && radix != 16))
    return TALOS_RT_INVALID_ARGUMENT;
  *outString = 0;
  char buffer[66];
  std::to_chars_result formatted;
  // IEEE 1800-2017 6.16.11 through 6.16.14 take the same signed `integer` and
  // differ only in base, so a negative value keeps its sign in every radix:
  // hextoa(-11) is "-b", not the unsigned reading of the two's-complement
  // pattern. std::to_chars spells that for any base it accepts.
  if (isSigned)
    formatted = std::to_chars(std::begin(buffer), std::end(buffer),
                              static_cast<int64_t>(value), radix);
  else
    formatted =
        std::to_chars(std::begin(buffer), std::end(buffer), value, radix);
  if (formatted.ec != std::errc{})
    return TALOS_RT_OUT_OF_RESOURCES;
  return createString(lane, buffer,
                      static_cast<uint64_t>(formatted.ptr - buffer), outString);
}

extern "C" talos_rt_status
talos_rt_v1_string_format_real(talos_rt_gc_lane_v1 *lane, double value,
                               talos_rt_string_v1 *outString) {
  if (!outString)
    return TALOS_RT_INVALID_ARGUMENT;
  *outString = 0;
  char buffer[128];
  auto formatted = std::to_chars(std::begin(buffer), std::end(buffer), value,
                                 std::chars_format::general);
  if (formatted.ec != std::errc{})
    return TALOS_RT_OUT_OF_RESOURCES;
  return createString(lane, buffer,
                      static_cast<uint64_t>(formatted.ptr - buffer), outString);
}

namespace {

talos_rt_status cloneContainerImpl(talos_rt_gc_lane_v1 *lane,
                                   talos_rt_object_v1 *container,
                                   talos_rt_object_v1 **outContainer,
                                   talos_rt_object_v1 *current = nullptr);

talos_rt_status prepareElementValue(talos_rt_gc_lane_v1 *lane,
                                    talos_rt_context *context,
                                    const talos_rt_element_type_v1 *element,
                                    const void *value, const void *unknown,
                                    std::vector<uint8_t> &storage) {
  if (!lane || !element || !value ||
      ((element->flags & TALOS_RT_ELEMENT_FOUR_STATE) && !unknown))
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t stride = elementStride(element);
  if (stride > std::numeric_limits<size_t>::max())
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY { storage.assign(static_cast<size_t>(stride), 0); }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  std::memcpy(storage.data(), value, static_cast<size_t>(element->value_size));
  if (element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
    std::memcpy(storage.data() + element->value_size, unknown,
                static_cast<size_t>(element->value_size));
  talos_rt_status status =
      validateManagedSlots(context, element, storage.data());
  if (status != TALOS_RT_OK || !element->trace)
    return status;

  ValueRootEnvironment roots{context, storage.data(), 1, stride, element};
  ManagedRootProvider provider{};
  status =
      talos_rt_managed_roots_push(lane, &provider, enumerateValueRoots, &roots);
  if (status != TALOS_RT_OK)
    return status;
  status =
      talos_rt_clone_traced_containers(lane, storage.data(), element->trace);
  talos_rt_status popStatus = talos_rt_managed_roots_pop(lane, &provider);
  return status == TALOS_RT_OK ? popStatus : status;
}

struct NormalizedAssocKey {
  uint64_t hash = 0;
  uint64_t integral = 0;
  std::vector<uint8_t> wideIntegral;
  talos_rt_string_v1 string = 0;
  talos_rt_object_v1 *object = nullptr;
  bool ignored = false;
};

uint64_t mixAssocHash(uint64_t value) {
  value ^= value >> 30;
  value *= UINT64_C(0xbf58476d1ce4e5b9);
  value ^= value >> 27;
  value *= UINT64_C(0x94d049bb133111eb);
  value ^= value >> 31;
  return value == emptyAssocHash ? UINT64_C(1) : value;
}

talos_rt_status normalizeWildcardAssocObject(talos_rt_context *context,
                                             talos_rt_object_v1 *object,
                                             NormalizedAssocKey &normalized) {
  if (!object || !talos_rt_managed_object_belongs_to(context, object) ||
      talos_rt_managed_object_kind(object) != TALOS_RT_MANAGED_CONTAINER)
    return TALOS_RT_INVALID_HANDLE;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(object, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  const talos_rt_element_type_v1 *element = snapshot.element;
  if (snapshot.kind != TALOS_RT_CONTAINER_DYNAMIC_ARRAY || snapshot.size != 1 ||
      !element || element->bit_width == 0 ||
      (element->kind != TALOS_RT_ELEMENT_BITS &&
       element->kind != TALOS_RT_ELEMENT_LOGIC) ||
      element->value_size == 0 || element->value_size > SIZE_MAX)
    return TALOS_RT_INVALID_HANDLE;
  std::vector<uint8_t> value;
  std::vector<uint8_t> unknown;
  TALOS_RT_TRY {
    value.resize(static_cast<size_t>(element->value_size));
    if (element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
      unknown.resize(static_cast<size_t>(element->value_size));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  status = talos_rt_v1_container_read(
      object, 0, value.data(), unknown.empty() ? nullptr : unknown.data());
  if (status != TALOS_RT_OK)
    return status;
  uint8_t finalMask =
      element->bit_width % 8 == 0
          ? UINT8_MAX
          : static_cast<uint8_t>((1u << (element->bit_width % 8)) - 1);
  if (!unknown.empty()) {
    for (size_t index = 0; index != unknown.size(); ++index) {
      uint8_t bits = unknown[index];
      if (index + 1 == unknown.size())
        bits &= finalMask;
      if (bits != 0) {
        normalized.object = object;
        normalized.ignored = true;
        return TALOS_RT_OK;
      }
    }
  }
  value.back() &= finalMask;
  size_t canonicalSize = value.size();
  while (canonicalSize > 1 && value[canonicalSize - 1] == 0)
    --canonicalSize;
  unsigned highBits = 0;
  for (uint8_t high = value[canonicalSize - 1]; high != 0; high >>= 1)
    ++highBits;
  uint64_t canonicalWidth =
      uint64_t(canonicalSize - 1) * 8 + std::max(highBits, 1u);

  TALOS_RT_TRY { normalized.wideIntegral.resize(24 + canonicalSize); }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  // IEEE 1800-2017 7.8.1 treats every wildcard index as unsigned and removes
  // its leading zeroes. The original boxed type is deliberately absent from
  // this descriptor so equal numerical values of different widths and types
  // hash and compare identically.
  uint64_t descriptor[3]{0, canonicalWidth,
                         uint64_t{TALOS_RT_ELEMENT_BITS} << 32};
  std::memcpy(normalized.wideIntegral.data(), descriptor, sizeof(descriptor));
  std::memcpy(normalized.wideIntegral.data() + sizeof(descriptor), value.data(),
              canonicalSize);
  normalized.object = object;
  normalized.hash = mixAssocHash(
      hashBytes(reinterpret_cast<const char *>(normalized.wideIntegral.data()),
                normalized.wideIntegral.size()) ^
      (uint64_t{TALOS_RT_ASSOC_KEY_WILDCARD} << 56));
  return TALOS_RT_OK;
}

// IEEE 1800-2023 7.8.5: an index of any type that has an equality operator.
// The key type's equality plan (TALOS_RT_ASSOC_KEY_PLAN_*) maps each index
// to a canonical byte string that two indices share exactly when they are
// equal. The array hashes, compares and orders element keys by that string;
// object identities, and therefore the order, are fixed for the run.
struct AssocKeyPlanRecord {
  uint32_t opcode;
  uint64_t body;
  uint64_t offset;
  uint64_t operand0;
  uint64_t operand1;
};

AssocKeyPlanRecord assocKeyPlanRecord(const uint64_t *plan, uint64_t index) {
  const uint64_t *record = plan + TALOS_RT_ASSOC_KEY_PLAN_HEADER_WORDS +
                           index * TALOS_RT_ASSOC_KEY_PLAN_RECORD_WORDS;
  return {static_cast<uint32_t>(record[0]), record[0] >> 32, record[1],
          record[2], record[3]};
}

bool assocKeyRangeFits(uint64_t offset, uint64_t width, uint64_t limit) {
  return offset <= limit && width <= limit - offset;
}

// Check records [begin, end) against a frame of `bits` bits. A TAGGED body is
// exactly its ALTERNATIVE records.
bool validateAssocKeyPlan(const uint64_t *plan, uint64_t begin, uint64_t end,
                          uint64_t bits, bool alternatives, unsigned depth,
                          bool arrayLocator = false) {
  if (depth > TALOS_RT_ASSOC_KEY_PLAN_MAX_DEPTH)
    return false;
  for (uint64_t index = begin; index != end;) {
    AssocKeyPlanRecord record = assocKeyPlanRecord(plan, index);
    uint64_t bodyBegin = index + 1;
    if (record.body > end - bodyBegin ||
        (record.opcode == TALOS_RT_ASSOC_KEY_PLAN_ALTERNATIVE) != alternatives)
      return false;
    uint64_t bodyEnd = bodyBegin + record.body;
    bool valid = false;
    switch (record.opcode) {
    case TALOS_RT_ASSOC_KEY_PLAN_BITS:
      valid = record.body == 0 && record.operand0 != 0 &&
              record.operand1 <= 1 &&
              assocKeyRangeFits(record.offset, record.operand0, bits);
      break;
    case TALOS_RT_ASSOC_KEY_PLAN_CASE_BITS:
      valid = arrayLocator && record.body == 0 && record.operand0 != 0 &&
              record.operand1 == 0 &&
              assocKeyRangeFits(record.offset, record.operand0, bits);
      break;
    case TALOS_RT_ASSOC_KEY_PLAN_REAL:
      valid = arrayLocator && record.body == 0 && record.operand1 == 0 &&
              (record.operand0 == 32 || record.operand0 == 64) &&
              assocKeyRangeFits(record.offset, record.operand0, bits);
      break;
    case TALOS_RT_ASSOC_KEY_PLAN_STRING:
    case TALOS_RT_ASSOC_KEY_PLAN_OBJECT:
      valid = record.body == 0 && record.operand0 == 0 &&
              record.operand1 == 0 && record.offset % 64 == 0 &&
              assocKeyRangeFits(record.offset, 64, bits);
      break;
    case TALOS_RT_ASSOC_KEY_PLAN_SEQUENCE:
    case TALOS_RT_ASSOC_KEY_PLAN_ASSOCIATIVE:
      valid = record.body != 0 && record.operand0 != 0 &&
              record.operand0 <= UINT64_MAX / 8 && record.operand1 == 0 &&
              record.offset % 64 == 0 &&
              assocKeyRangeFits(record.offset, 64, bits) &&
              validateAssocKeyPlan(plan, bodyBegin, bodyEnd,
                                   record.operand0 * 8, false, depth + 1,
                                   arrayLocator);
      break;
    case TALOS_RT_ASSOC_KEY_PLAN_REPEAT:
      valid = record.body != 0 && record.operand0 != 0 &&
              record.operand1 != 0 &&
              record.operand0 <= UINT64_MAX / record.operand1 &&
              assocKeyRangeFits(record.offset,
                                record.operand0 * record.operand1, bits) &&
              validateAssocKeyPlan(plan, bodyBegin, bodyEnd, record.operand1,
                                   false, depth + 1, arrayLocator);
      break;
    case TALOS_RT_ASSOC_KEY_PLAN_TAGGED:
      valid = record.body != 0 && record.operand1 != 0 &&
              record.operand1 <= 64 && record.offset <= bits &&
              assocKeyRangeFits(record.operand0, record.operand1,
                                bits - record.offset) &&
              validateAssocKeyPlan(plan, bodyBegin, bodyEnd,
                                   bits - record.offset, true, depth + 1,
                                   arrayLocator);
      break;
    case TALOS_RT_ASSOC_KEY_PLAN_ALTERNATIVE:
      valid = record.operand1 == 0 && record.offset <= bits &&
              validateAssocKeyPlan(plan, bodyBegin, bodyEnd,
                                   bits - record.offset, false, depth + 1,
                                   arrayLocator);
      break;
    default:
      break;
    }
    if (!valid)
      return false;
    index = bodyEnd;
  }
  return true;
}

void appendAssocKeyWord(std::vector<uint8_t> &bytes, uint64_t word) {
  for (unsigned byte = 0; byte != 8; ++byte)
    bytes.push_back(static_cast<uint8_t>(word >> (byte * 8)));
}

// Copy the `width` bits at bit `offset` of `plane` to the low bits of `out`.
void extractAssocKeyBits(const uint8_t *plane, uint64_t offset, uint64_t width,
                         uint8_t *out) {
  uint64_t first = offset / 8;
  uint64_t last = (offset + width - 1) / 8;
  unsigned shift = offset % 8;
  uint64_t bytes = (width + 7) / 8;
  for (uint64_t index = 0; index != bytes; ++index) {
    uint64_t source = first + index;
    unsigned bits = plane[source] >> shift;
    if (shift != 0 && source < last)
      bits |= unsigned{plane[source + 1]} << (8 - shift);
    out[index] = static_cast<uint8_t>(bits);
  }
  if (width % 8 != 0)
    out[bytes - 1] &= static_cast<uint8_t>((1u << (width % 8)) - 1);
}

talos_rt_status readIntegralSlot(const ContainerHeader &header,
                                 const AssocSlot &slot, StringView &view);
talos_rt_status normalizeWildcardAssocObject(talos_rt_context *context,
                                             talos_rt_object_v1 *object,
                                             NormalizedAssocKey &normalized);

class AssocKeySerializer {
public:
  AssocKeySerializer(talos_rt_context *context, const uint64_t *plan,
                     std::vector<uint8_t> &bytes, bool arrayLocator = false)
      : context(context), plan(plan), bytes(bytes), arrayLocator(arrayLocator) {}

  // Append the canonical bytes of the value whose planes start at `base`
  // bits. An X or Z bit in a four-state part sets `invalid` and stops.
  talos_rt_status serialize(uint64_t begin, uint64_t end, const uint8_t *value,
                            const uint8_t *unknown, uint64_t base,
                            unsigned depth);
  talos_rt_status serialize(const uint8_t *value, const uint8_t *unknown,
                            unsigned depth) {
    return serialize(0, plan[1], value, unknown, 0, depth);
  }

  bool invalid = false;

private:
  talos_rt_status container(const AssocKeyPlanRecord &record,
                            uint64_t bodyBegin, uint64_t bodyEnd,
                            talos_rt_managed_word_v1 word, unsigned depth);

  talos_rt_context *context;
  const uint64_t *plan;
  std::vector<uint8_t> &bytes;
  bool arrayLocator;
};

// Read a stored element key's planes into `storage` and describe them as a
// key. The planes share the stored key's dynamic members. Only the key's own
// one-element array is accessed, so this is safe while its owner is locked.
talos_rt_status readAssocKeyBox(talos_rt_object_v1 *box,
                                std::vector<uint8_t> &storage,
                                talos_rt_assoc_key_v1 &key) {
  if (!box)
    return TALOS_RT_INVALID_HANDLE;
  ContainerHeader stored;
  talos_rt_status status = snapshotHeader(box, stored);
  if (status != TALOS_RT_OK)
    return status;
  const talos_rt_element_type_v1 *element = stored.element;
  if (stored.kind != TALOS_RT_CONTAINER_DYNAMIC_ARRAY || stored.size != 1)
    return TALOS_RT_INVALID_HANDLE;
  TALOS_RT_TRY {
    storage.assign(static_cast<size_t>(elementStride(element)), 0);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  bool fourState = element->flags & TALOS_RT_ELEMENT_FOUR_STATE;
  status = talos_rt_v1_container_read(
      box, 0, storage.data(),
      fourState ? storage.data() + element->value_size : nullptr);
  if (status != TALOS_RT_OK)
    return status;
  key = {};
  key.kind = TALOS_RT_ASSOC_KEY_ELEMENT;
  key.width = element->value_size * 8;
  key.value_data = storage.data();
  key.unknown_data = fourState ? storage.data() + element->value_size : nullptr;
  return TALOS_RT_OK;
}

// The canonical bytes of an element key stored as a one-element array.
talos_rt_status serializeAssocKeyBox(const ContainerHeader &header,
                                     talos_rt_object_v1 *box,
                                     std::vector<uint8_t> &bytes,
                                     unsigned depth) {
  std::vector<uint8_t> storage;
  talos_rt_assoc_key_v1 key;
  talos_rt_status status = readAssocKeyBox(box, storage, key);
  if (status != TALOS_RT_OK)
    return status;
  if (!header.associativeKey.element || key.width != header.keyWidth)
    return TALOS_RT_INVALID_HANDLE;
  AssocKeySerializer serializer(talos_rt_managed_object_context(box),
                                header.associativeKey.plan, bytes);
  status = serializer.serialize(static_cast<const uint8_t *>(key.value_data),
                                static_cast<const uint8_t *>(key.unknown_data),
                                depth);
  // An invalid index is never stored.
  return status == TALOS_RT_OK && serializer.invalid ? TALOS_RT_INVALID_HANDLE
                                                     : status;
}

// The canonical bytes of any stored index, for an associative array nested
// in an element key.
talos_rt_status serializeStoredAssocKey(const ContainerHeader &header,
                                        const AssocSlot &slot,
                                        std::vector<uint8_t> &bytes,
                                        unsigned depth) {
  switch (header.keyKind) {
  case TALOS_RT_ASSOC_KEY_STRING: {
    StringView view;
    talos_rt_status status = readString(slot.string, view);
    if (status != TALOS_RT_OK)
      return status;
    appendAssocKeyWord(bytes, view.size);
    bytes.insert(bytes.end(), view.bytes, view.bytes + view.size);
    return TALOS_RT_OK;
  }
  case TALOS_RT_ASSOC_KEY_WILDCARD: {
    NormalizedAssocKey normalized;
    talos_rt_status status = normalizeWildcardAssocObject(
        talos_rt_managed_object_context(slot.object), slot.object, normalized);
    if (status != TALOS_RT_OK)
      return status;
    bytes.insert(bytes.end(), normalized.wideIntegral.begin(),
                 normalized.wideIntegral.end());
    return TALOS_RT_OK;
  }
  case TALOS_RT_ASSOC_KEY_ELEMENT:
    return serializeAssocKeyBox(header, slot.object, bytes, depth);
  default:
    break;
  }
  // Class and process keys store their identity in `integral`.
  if (header.keyKind != TALOS_RT_ASSOC_KEY_UNSIGNED &&
      header.keyKind != TALOS_RT_ASSOC_KEY_SIGNED) {
    appendAssocKeyWord(bytes, slot.integral);
    return TALOS_RT_OK;
  }
  if (header.keyWidth <= 64) {
    appendAssocKeyWord(bytes, slot.integral);
    return TALOS_RT_OK;
  }
  StringView stored;
  talos_rt_status status = readIntegralSlot(header, slot, stored);
  if (status != TALOS_RT_OK)
    return status;
  bytes.insert(bytes.end(), stored.bytes, stored.bytes + stored.size);
  return TALOS_RT_OK;
}

// Only the zero sign is ignored by numeric equality. A NaN never compares
// equal, even to the same bit pattern. Classify the IEEE encoding without
// performing floating-point arithmetic on a possibly signaling NaN.
static bool appendRealLocatorKey(std::vector<uint8_t> &bytes,
                                 const uint8_t *plane, uint64_t offset,
                                 unsigned width) {
  uint8_t encoding[sizeof(uint64_t)]{};
  extractAssocKeyBits(plane, offset, width, encoding);
  unsigned byteCount = width / 8;
  unsigned exponentWidth = width == 32 ? 8 : 11;
  uint64_t bits = 0;
  for (unsigned byte = 0; byte != byteCount; ++byte)
    bits |= uint64_t{encoding[byte]} << (byte * 8);
  unsigned fractionWidth = width - exponentWidth - 1;
  uint64_t magnitude = bits & ((uint64_t{1} << (width - 1)) - 1);
  uint64_t infinity = ((uint64_t{1} << exponentWidth) - 1) << fractionWidth;
  if (magnitude > infinity)
    return false;
  if (magnitude == 0)
    encoding[byteCount - 1] = 0;
  bytes.insert(bytes.end(), encoding, encoding + byteCount);
  return true;
}

talos_rt_status AssocKeySerializer::serialize(uint64_t begin, uint64_t end,
                                              const uint8_t *value,
                                              const uint8_t *unknown,
                                              uint64_t base, unsigned depth) {
  if (depth > TALOS_RT_ASSOC_KEY_PLAN_MAX_DEPTH)
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY {
    for (uint64_t index = begin; index != end && !invalid;) {
      AssocKeyPlanRecord record = assocKeyPlanRecord(plan, index);
      uint64_t bodyBegin = index + 1;
      uint64_t bodyEnd = bodyBegin + record.body;
      index = bodyEnd;
      uint64_t position = base + record.offset;
      auto readWord = [&]() {
        talos_rt_managed_word_v1 word = 0;
        std::memcpy(&word, value + position / 8, sizeof(word));
        return word;
      };
      switch (record.opcode) {
      case TALOS_RT_ASSOC_KEY_PLAN_BITS: {
        size_t at = bytes.size();
        bytes.resize(at + static_cast<size_t>((record.operand0 + 7) / 8));
        if (record.operand1 != 0 && unknown) {
          extractAssocKeyBits(unknown, position, record.operand0,
                              bytes.data() + at);
          if (std::any_of(bytes.begin() + at, bytes.end(),
                          [](uint8_t byte) { return byte != 0; })) {
            invalid = true;
            return TALOS_RT_OK;
          }
        }
        extractAssocKeyBits(value, position, record.operand0,
                            bytes.data() + at);
        break;
      }
      case TALOS_RT_ASSOC_KEY_PLAN_CASE_BITS: {
        size_t at = bytes.size();
        size_t width = static_cast<size_t>((record.operand0 + 7) / 8);
        bytes.resize(at + width * 2);
        extractAssocKeyBits(value, position, record.operand0, bytes.data() + at);
        if (unknown)
          extractAssocKeyBits(unknown, position, record.operand0,
                              bytes.data() + at + width);
        break;
      }
      case TALOS_RT_ASSOC_KEY_PLAN_REAL:
        invalid = !appendRealLocatorKey(bytes, value, position, record.operand0);
        break;
      case TALOS_RT_ASSOC_KEY_PLAN_STRING: {
        if (position % 8 != 0)
          return TALOS_RT_INVALID_DESIGN;
        talos_rt_string_v1 string = readWord();
        if (!stringBelongsTo(context, string))
          return TALOS_RT_INVALID_HANDLE;
        StringView view;
        talos_rt_status status = readString(string, view);
        if (status != TALOS_RT_OK)
          return status;
        appendAssocKeyWord(bytes, view.size);
        bytes.insert(bytes.end(), view.bytes, view.bytes + view.size);
        break;
      }
      case TALOS_RT_ASSOC_KEY_PLAN_OBJECT: {
        if (position % 8 != 0)
          return TALOS_RT_INVALID_DESIGN;
        talos_rt_managed_word_v1 word = readWord();
        talos_rt_object_v1 *object = talos_rt_object_from_managed_word(word);
        if (word != 0 && (!object || (word & stringTagMask) != 0 ||
                          !talos_rt_managed_object_belongs_to(context, object)))
          return TALOS_RT_INVALID_HANDLE;
        appendAssocKeyWord(bytes, object ? talos_rt_v1_object_id(object) : 0);
        break;
      }
      case TALOS_RT_ASSOC_KEY_PLAN_SEQUENCE:
      case TALOS_RT_ASSOC_KEY_PLAN_ASSOCIATIVE: {
        if (position % 8 != 0)
          return TALOS_RT_INVALID_DESIGN;
        talos_rt_status status =
            container(record, bodyBegin, bodyEnd, readWord(), depth);
        if (status != TALOS_RT_OK)
          return status;
        break;
      }
      case TALOS_RT_ASSOC_KEY_PLAN_REPEAT:
        for (uint64_t item = 0; item != record.operand0 && !invalid; ++item) {
          talos_rt_status status =
              serialize(bodyBegin, bodyEnd, value, unknown,
                        position + item * record.operand1, depth + 1);
          if (status != TALOS_RT_OK)
            return status;
        }
        break;
      case TALOS_RT_ASSOC_KEY_PLAN_TAGGED: {
        // Tagged unions compare their active members only (IEEE 1800-2023
        // 7.3.2); the stale payload of an inactive member is not part of the
        // value.
        uint8_t tagBytes[8] = {};
        extractAssocKeyBits(value, position + record.operand0, record.operand1,
                            tagBytes);
        uint64_t tag = 0;
        for (unsigned byte = 0; byte != 8; ++byte)
          tag |= uint64_t{tagBytes[byte]} << (byte * 8);
        size_t tagStart = bytes.size();
        appendAssocKeyWord(bytes, arrayLocator ? 0 : tag);
        for (uint64_t member = bodyBegin; member != bodyEnd;) {
          AssocKeyPlanRecord alternative = assocKeyPlanRecord(plan, member);
          uint64_t memberEnd = member + 1 + alternative.body;
          if (alternative.operand0 == tag) {
            if (arrayLocator)
              for (unsigned byte = 0; byte != sizeof(tag); ++byte)
                bytes[tagStart + byte] = static_cast<uint8_t>(tag >> (byte * 8));
            talos_rt_status status =
                serialize(member + 1, memberEnd, value, unknown,
                          position + alternative.offset, depth + 1);
            if (status != TALOS_RT_OK)
              return status;
            break;
          }
          member = memberEnd;
        }
        break;
      }
      default:
        return TALOS_RT_INVALID_DESIGN;
      }
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  return TALOS_RT_OK;
}

talos_rt_status AssocKeySerializer::container(const AssocKeyPlanRecord &record,
                                              uint64_t bodyBegin,
                                              uint64_t bodyEnd,
                                              talos_rt_managed_word_v1 word,
                                              unsigned depth) {
  // An unallocated array equals an empty one.
  if (word == 0) {
    appendAssocKeyWord(bytes, 0);
    return TALOS_RT_OK;
  }
  talos_rt_object_v1 *array = talos_rt_object_from_managed_word(word);
  if (!array || (word & stringTagMask) != 0 ||
      !talos_rt_managed_object_belongs_to(context, array))
    return TALOS_RT_INVALID_HANDLE;
  ContainerHeader header;
  talos_rt_status status = snapshotHeader(array, header);
  if (status != TALOS_RT_OK)
    return status;
  bool associative = record.opcode == TALOS_RT_ASSOC_KEY_PLAN_ASSOCIATIVE;
  if ((header.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY) != associative ||
      header.isMailbox || header.element->value_size != record.operand0)
    return TALOS_RT_INVALID_DESIGN;
  size_t valueSize = static_cast<size_t>(header.element->value_size);
  bool fourState = header.element->flags & TALOS_RT_ELEMENT_FOUR_STATE;
  if (!associative) {
    std::vector<uint8_t> value(valueSize);
    std::vector<uint8_t> unknown(fourState ? valueSize : 0);
    appendAssocKeyWord(bytes, header.size);
    for (uint64_t index = 0; index != header.size && !invalid; ++index) {
      status = talos_rt_v1_container_read(array, static_cast<int64_t>(index),
                                          value.data(),
                                          fourState ? unknown.data() : nullptr);
      if (status == TALOS_RT_OK)
        status = serialize(bodyBegin, bodyEnd, value.data(),
                           fourState ? unknown.data() : nullptr, 0, depth + 1);
      if (status != TALOS_RT_OK)
        return status;
    }
    return TALOS_RT_OK;
  }
  // Entries serialize as their length-prefixed index followed by their
  // value, sorted so that the bytes do not depend on insertion history.
  uint64_t stride = assocSlotStride(header.element);
  std::vector<uint8_t> slots(static_cast<size_t>(header.size * stride));
  if (header.size != 0) {
    status = accessBuffer(header.buffer, [&](uint8_t *data, uint64_t size) {
      if (size < header.capacity * stride)
        return TALOS_RT_INVALID_HANDLE;
      uint64_t count = 0;
      for (uint64_t index = 0; index != header.capacity; ++index) {
        auto *slot = reinterpret_cast<AssocSlot *>(data + index * stride);
        if (slot->hash == emptyAssocHash)
          continue;
        if (count == header.size)
          return TALOS_RT_INVALID_HANDLE;
        std::memcpy(slots.data() + count++ * stride, slot,
                    static_cast<size_t>(stride));
      }
      return count == header.size ? TALOS_RT_OK : TALOS_RT_INVALID_HANDLE;
    });
    if (status != TALOS_RT_OK)
      return status;
  }
  std::vector<std::vector<uint8_t>> entries(static_cast<size_t>(header.size));
  for (uint64_t index = 0; index != header.size; ++index) {
    auto *slot =
        reinterpret_cast<const AssocSlot *>(slots.data() + index * stride);
    std::vector<uint8_t> key;
    status = serializeStoredAssocKey(header, *slot, key, depth + 1);
    if (status != TALOS_RT_OK)
      return status;
    std::vector<uint8_t> &entry = entries[static_cast<size_t>(index)];
    appendAssocKeyWord(entry, key.size());
    entry.insert(entry.end(), key.begin(), key.end());
    const uint8_t *stored = reinterpret_cast<const uint8_t *>(slot) +
                            assocValueOffset(header.element);
    AssocKeySerializer values(context, plan, entry, arrayLocator);
    status = values.serialize(bodyBegin, bodyEnd, stored,
                              fourState ? stored + valueSize : nullptr, 0,
                              depth + 1);
    if (status != TALOS_RT_OK)
      return status;
    if (values.invalid) {
      invalid = true;
      return TALOS_RT_OK;
    }
  }
  std::sort(entries.begin(), entries.end());
  appendAssocKeyWord(bytes, header.size);
  for (const std::vector<uint8_t> &entry : entries) {
    appendAssocKeyWord(bytes, entry.size());
    bytes.insert(bytes.end(), entry.begin(), entry.end());
  }
  return TALOS_RT_OK;
}

// Element keys order by their canonical bytes. The order is arbitrary but
// fixed for the run, as IEEE 1800-2023 7.8.5 allows for an index type without
// a relational operator.
int compareAssocKeyBytes(const std::vector<uint8_t> &left,
                         const std::vector<uint8_t> &right) {
  return left < right ? -1 : right < left ? 1 : 0;
}

talos_rt_status normalizeAssocKey(talos_rt_context *context,
                                  const ContainerHeader &header,
                                  const talos_rt_assoc_key_v1 *key,
                                  NormalizedAssocKey &normalized) {
  if (!key || key->reserved != 0 || key->kind != header.keyKind ||
      key->width != header.keyWidth)
    return TALOS_RT_INVALID_ARGUMENT;
  if (key->kind == TALOS_RT_ASSOC_KEY_STRING) {
    if (key->value != 0 || key->unknown != 0 ||
        !stringBelongsTo(context, key->string))
      return TALOS_RT_INVALID_HANDLE;
    HashedStringView view;
    talos_rt_status status = readString(key->string, view);
    if (status != TALOS_RT_OK)
      return status;
    normalized.hash = mixAssocHash(view.hash);
    normalized.string = key->string;
    return TALOS_RT_OK;
  }
  if (key->kind == TALOS_RT_ASSOC_KEY_CLASS) {
    if (key->width != 0 || key->unknown != 0 || key->string != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    if (key->object &&
        (!talos_rt_managed_object_belongs_to(context, key->object) ||
         talos_rt_managed_object_kind(key->object) != TALOS_RT_MANAGED_CLASS))
      return TALOS_RT_INVALID_HANDLE;
    normalized.object = key->object;
    normalized.integral = talos_rt_v1_object_id(key->object);
    normalized.hash =
        mixAssocHash(normalized.integral ^ (uint64_t(header.keyKind) << 56));
    return TALOS_RT_OK;
  }
  if (key->kind == TALOS_RT_ASSOC_KEY_WILDCARD) {
    if (key->width != 0 || key->unknown != 0 || key->string != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    return normalizeWildcardAssocObject(context, key->object, normalized);
  }
  if (key->kind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    if (key->string != 0 || !key->value_data)
      return TALOS_RT_INVALID_ARGUMENT;
    AssocKeySerializer serializer(context, header.associativeKey.plan,
                                  normalized.wideIntegral);
    talos_rt_status status = serializer.serialize(
        static_cast<const uint8_t *>(key->value_data),
        static_cast<const uint8_t *>(key->unknown_data), 0);
    if (status != TALOS_RT_OK)
      return status;
    if (serializer.invalid) {
      normalized.ignored = true;
      return TALOS_RT_OK;
    }
    normalized.hash =
        mixAssocHash(hashBytes(reinterpret_cast<const char *>(
                                   normalized.wideIntegral.data()),
                               normalized.wideIntegral.size()) ^
                     (uint64_t{TALOS_RT_ASSOC_KEY_ELEMENT} << 56));
    return TALOS_RT_OK;
  }
  if (key->kind == TALOS_RT_ASSOC_KEY_PROCESS) {
    if (key->width != 0 || key->unknown != 0 || key->string != 0)
      return TALOS_RT_INVALID_ARGUMENT;
    if (key->value != 0) {
      talos_rt_process_state state = TALOS_RT_PROCESS_FINISHED;
      talos_rt_status status =
          talos_rt_v1_process_status(context, key->value, &state);
      if (status != TALOS_RT_OK)
        return status;
    }
    normalized.integral = key->value;
    normalized.hash =
        mixAssocHash(normalized.integral ^ (uint64_t(header.keyKind) << 56));
    return TALOS_RT_OK;
  }
  if (key->string != 0)
    return TALOS_RT_INVALID_ARGUMENT;
  if (header.keyWidth <= 64) {
    uint64_t mask = header.keyWidth == 64
                        ? UINT64_MAX
                        : ((UINT64_C(1) << header.keyWidth) - 1);
    if ((key->unknown & mask) != 0) {
      normalized.ignored = true;
      return TALOS_RT_OK;
    }
    normalized.integral = key->value & mask;
    normalized.hash =
        mixAssocHash(normalized.integral ^ (uint64_t(header.keyKind) << 56) ^
                     header.keyWidth);
    return TALOS_RT_OK;
  }
  auto *value = static_cast<const uint8_t *>(key->value_data);
  if (!value)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t byteCount = (header.keyWidth + 7) / 8;
  if (byteCount > std::numeric_limits<size_t>::max())
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY { normalized.wideIntegral.assign(value, value + byteCount); }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  uint8_t lastMask =
      header.keyWidth % 8 == 0
          ? UINT8_MAX
          : static_cast<uint8_t>((1u << (header.keyWidth % 8)) - 1);
  normalized.wideIntegral.back() &= lastMask;
  auto *unknown = static_cast<const uint8_t *>(key->unknown_data);
  if (unknown) {
    for (uint64_t index = 0; index != byteCount; ++index) {
      uint8_t bits = unknown[index];
      if (index + 1 == byteCount)
        bits &= lastMask;
      if (bits != 0) {
        normalized.ignored = true;
        return TALOS_RT_OK;
      }
    }
  }
  normalized.hash = mixAssocHash(
      hashBytes(reinterpret_cast<const char *>(normalized.wideIntegral.data()),
                byteCount) ^
      (uint64_t(header.keyKind) << 56) ^ header.keyWidth);
  return TALOS_RT_OK;
}

int compareIntegralBytes(const uint8_t *left, const uint8_t *right, size_t size,
                         uint64_t width, bool isSigned) {
  if (isSigned) {
    uint8_t signMask = uint8_t{1} << ((width - 1) % 8);
    bool leftNegative = (left[size - 1] & signMask) != 0;
    bool rightNegative = (right[size - 1] & signMask) != 0;
    if (leftNegative != rightNegative)
      return leftNegative ? -1 : 1;
  }
  for (size_t index = size; index != 0; --index) {
    if (left[index - 1] != right[index - 1])
      return left[index - 1] < right[index - 1] ? -1 : 1;
  }
  return 0;
}

// A wildcard associative index is stored as a canonical descriptor followed
// by a little-endian packed value. std::vector's lexicographic order is wrong
// for both descriptor words and values wider than one byte (for example, 256
// would sort before 1). Compare the descriptor tuple first and then apply the
// ordinary integral ordering used by typed associative arrays.
int compareWildcardAssocKeys(const std::vector<uint8_t> &left,
                             const std::vector<uint8_t> &right) {
  constexpr size_t descriptorSize = 3 * sizeof(uint64_t);
  if (left.size() < descriptorSize || right.size() < descriptorSize)
    return left < right ? -1 : left > right ? 1 : 0;
  uint64_t leftDescriptor[3];
  uint64_t rightDescriptor[3];
  std::memcpy(leftDescriptor, left.data(), descriptorSize);
  std::memcpy(rightDescriptor, right.data(), descriptorSize);
  for (unsigned field : {0u, 1u, 2u}) {
    if (leftDescriptor[field] != rightDescriptor[field])
      return leftDescriptor[field] < rightDescriptor[field] ? -1 : 1;
  }
  size_t leftSize = left.size() - descriptorSize;
  size_t rightSize = right.size() - descriptorSize;
  if (leftSize != rightSize)
    return leftSize < rightSize ? -1 : 1;
  uint64_t width = leftDescriptor[1];
  if (width == 0 || leftSize == 0 || width > leftSize * 8)
    return left < right ? -1 : left > right ? 1 : 0;
  bool isSigned = (leftDescriptor[2] & TALOS_RT_ELEMENT_SIGNED) != 0;
  return compareIntegralBytes(left.data() + descriptorSize,
                              right.data() + descriptorSize, leftSize, width,
                              isSigned);
}

std::string integralBytesToDecimal(const uint8_t *bytes, size_t size,
                                   uint64_t width, bool isSigned) {
  std::vector<uint8_t> magnitude(bytes, bytes + size);
  bool negative =
      isSigned && (magnitude.back() & (uint8_t{1} << ((width - 1) % 8))) != 0;
  if (negative) {
    for (uint8_t &byte : magnitude)
      byte = static_cast<uint8_t>(~byte);
    if (width % 8 != 0)
      magnitude.back() &= static_cast<uint8_t>((1u << (width % 8)) - 1);
    unsigned carry = 1;
    for (uint8_t &byte : magnitude) {
      unsigned sum = unsigned(byte) + carry;
      byte = static_cast<uint8_t>(sum);
      carry = sum >> 8;
    }
  }
  std::string digits;
  do {
    unsigned remainder = 0;
    bool nonzero = false;
    for (size_t index = magnitude.size(); index != 0; --index) {
      unsigned dividend = (remainder << 8) | magnitude[index - 1];
      magnitude[index - 1] = static_cast<uint8_t>(dividend / 10);
      remainder = dividend % 10;
      nonzero |= magnitude[index - 1] != 0;
    }
    digits.push_back(static_cast<char>('0' + remainder));
    if (!nonzero)
      break;
  } while (true);
  if (negative)
    digits.push_back('-');
  std::reverse(digits.begin(), digits.end());
  return digits;
}

talos_rt_status readIntegralSlot(const ContainerHeader &header,
                                 const AssocSlot &slot, StringView &view) {
  talos_rt_status status = readString(slot.string, view);
  if (status != TALOS_RT_OK)
    return status;
  return view.size == (header.keyWidth + 7) / 8 ? TALOS_RT_OK
                                                : TALOS_RT_INVALID_HANDLE;
}

bool assocKeysEqual(const ContainerHeader &header, const AssocSlot &slot,
                    const NormalizedAssocKey &key) {
  if (header.keyKind == TALOS_RT_ASSOC_KEY_CLASS)
    return slot.object == key.object;
  if (header.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    std::vector<uint8_t> stored;
    return serializeAssocKeyBox(header, slot.object, stored, 0) ==
               TALOS_RT_OK &&
           stored == key.wideIntegral;
  }
  if (header.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD) {
    NormalizedAssocKey stored;
    talos_rt_context *context = talos_rt_managed_object_context(slot.object);
    return normalizeWildcardAssocObject(context, slot.object, stored) ==
               TALOS_RT_OK &&
           !stored.ignored && stored.wideIntegral == key.wideIntegral;
  }
  if (header.keyKind != TALOS_RT_ASSOC_KEY_STRING && header.keyWidth <= 64)
    return slot.integral == key.integral;
  if (header.keyKind != TALOS_RT_ASSOC_KEY_STRING) {
    StringView stored;
    return readIntegralSlot(header, slot, stored) == TALOS_RT_OK &&
           stored.size == key.wideIntegral.size() &&
           std::memcmp(stored.bytes, key.wideIntegral.data(),
                       static_cast<size_t>(stored.size)) == 0;
  }
  HashedStringView left;
  HashedStringView right;
  return readString(slot.string, left) == TALOS_RT_OK &&
         readString(key.string, right) == TALOS_RT_OK &&
         left.size == right.size && left.hash == right.hash &&
         std::memcmp(left.bytes, right.bytes, static_cast<size_t>(left.size)) ==
             0;
}

std::optional<uint64_t> findAssocSlot(const ContainerHeader &header,
                                      uint8_t *data, uint64_t dataSize,
                                      const NormalizedAssocKey &key) {
  uint64_t stride = assocSlotStride(header.element);
  if (header.capacity == 0 || dataSize < header.capacity * stride)
    return std::nullopt;
  uint64_t index = key.hash & (header.capacity - 1);
  uint64_t distance = 0;
  while (distance < header.capacity) {
    auto *slot = reinterpret_cast<AssocSlot *>(data + index * stride);
    if (slot->hash == emptyAssocHash || slot->distance < distance)
      return std::nullopt;
    if (slot->hash == key.hash && assocKeysEqual(header, *slot, key))
      return index;
    index = (index + 1) & (header.capacity - 1);
    ++distance;
  }
  return std::nullopt;
}

// Extrema are cached in the backing buffer so other kinds of containers keep
// their existing storage layout. Slot positions move with Robin Hood probing.
constexpr uint64_t noAssocEndpoint = UINT64_MAX;
struct AssocEndpoints {
  // An unknown endpoint stays unset until queried or after it is deleted.
  uint64_t first = noAssocEndpoint;
  uint64_t last = noAssocEndpoint;
};

static AssocEndpoints *assocEndpoints(const ContainerHeader &header,
                                      uint8_t *data, uint64_t size) {
  uint64_t slotBytes;
  if (!multiplyFits(header.capacity, assocSlotStride(header.element),
                    slotBytes) ||
      slotBytes > size || size - slotBytes < sizeof(AssocEndpoints))
    return nullptr;
  return reinterpret_cast<AssocEndpoints *>(data + slotBytes);
}

struct AssocEndpointTracking {
  AssocEndpoints indices;
  bool incomingFirst = false;
  bool incomingLast = false;

  void place(uint64_t index) {
    auto update = [&](uint64_t &endpoint, bool &incoming) {
      bool displaced = endpoint == index;
      if (incoming)
        endpoint = index;
      else if (displaced)
        endpoint = noAssocEndpoint;
      incoming = displaced;
    };
    update(indices.first, incomingFirst);
    update(indices.last, incomingLast);
  }
};

talos_rt_status
insertAssocCandidate(const ContainerHeader &header, uint8_t *data,
                     uint64_t dataSize, std::vector<uint8_t> &candidate,
                     AssocEndpointTracking *tracking = nullptr) {
  uint64_t stride = assocSlotStride(header.element);
  if (candidate.size() != stride || dataSize < header.capacity * stride)
    return TALOS_RT_INVALID_HANDLE;
  auto *incoming = reinterpret_cast<AssocSlot *>(candidate.data());
  uint64_t index = incoming->hash & (header.capacity - 1);
  incoming->distance = 0;
  for (uint64_t probe = 0; probe != header.capacity; ++probe) {
    uint8_t *address = data + index * stride;
    auto *slot = reinterpret_cast<AssocSlot *>(address);
    if (slot->hash == emptyAssocHash) {
      if (tracking)
        tracking->place(index);
      std::memcpy(address, candidate.data(), static_cast<size_t>(stride));
      return TALOS_RT_OK;
    }
    if (slot->distance < incoming->distance) {
      if (tracking)
        tracking->place(index);
      for (uint64_t byte = 0; byte != stride; ++byte)
        std::swap(address[byte], candidate[byte]);
      incoming = reinterpret_cast<AssocSlot *>(candidate.data());
    }
    ++incoming->distance;
    index = (index + 1) & (header.capacity - 1);
  }
  return TALOS_RT_OUT_OF_RESOURCES;
}

talos_rt_status ensureAssocCapacity(talos_rt_gc_lane_v1 *lane,
                                    talos_rt_object_v1 *array,
                                    uint64_t required) {
  ScopedManagedRoot ownerRoot(lane, &array);
  if (ownerRoot.getStatus() != TALOS_RT_OK)
    return ownerRoot.getStatus();
  while (true) {
    ContainerHeader snapshot;
    talos_rt_status status = snapshotHeader(array, snapshot);
    if (status != TALOS_RT_OK ||
        snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
      return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
    if (snapshot.capacity != 0 && required <= snapshot.capacity * 3 / 4)
      return TALOS_RT_OK;
    uint64_t capacity =
        snapshot.capacity == 0 ? 8 : nextPowerOfTwo(snapshot.capacity + 1);
    while (capacity != 0 && required > capacity * 3 / 4)
      capacity = nextPowerOfTwo(capacity + 1);
    if (capacity == 0)
      return TALOS_RT_OUT_OF_RESOURCES;
    uint64_t stride = assocSlotStride(snapshot.element);
    talos_rt_object_v1 *replacement = nullptr;
    uint64_t slotBytes;
    if (!multiplyFits(capacity, stride, slotBytes) ||
        slotBytes > UINT64_MAX - sizeof(AssocEndpoints))
      return TALOS_RT_OUT_OF_RESOURCES;
    status = allocateBuffer(lane, 1, slotBytes + sizeof(AssocEndpoints),
                            &replacement);
    if (status != TALOS_RT_OK)
      return status;
    ScopedManagedRoot replacementRoot(lane, &replacement);
    if (replacementRoot.getStatus() != TALOS_RT_OK)
      return replacementRoot.getStatus();
    std::vector<uint8_t> candidate;
    TALOS_RT_TRY { candidate.resize(static_cast<size_t>(stride)); }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    struct Publish {
      ContainerHeader snapshot;
      talos_rt_object_v1 *replacement;
      uint64_t capacity;
      std::vector<uint8_t> *candidate;
      bool retry = false;
    } publish{snapshot, replacement, capacity, &candidate};
    status = talos_rt_managed_object_access(
        array, TALOS_RT_MANAGED_CONTAINER,
        [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
          auto *publish = static_cast<Publish *>(opaque);
          if (extent != sizeof(ContainerHeader))
            return TALOS_RT_INVALID_HANDLE;
          auto *header = reinterpret_cast<ContainerHeader *>(object);
          if (header->epoch != publish->snapshot.epoch ||
              header->buffer != publish->snapshot.buffer ||
              header->capacity != publish->snapshot.capacity) {
            publish->retry = true;
            return TALOS_RT_OK;
          }
          uint64_t stride = assocSlotStride(header->element);
          ContainerHeader replacementHeader = *header;
          replacementHeader.capacity = publish->capacity;
          talos_rt_status rehash =
              accessBuffer(publish->replacement, [&](uint8_t *destination,
                                                     uint64_t destinationSize) {
                AssocEndpoints *newEndpoints = assocEndpoints(
                    replacementHeader, destination, destinationSize);
                if (!newEndpoints)
                  return TALOS_RT_INVALID_HANDLE;
                *newEndpoints = {};
                if (!header->buffer)
                  return TALOS_RT_OK;
                return accessBuffer(header->buffer, [&](uint8_t *source,
                                                        uint64_t sourceSize) {
                  const AssocEndpoints *oldEndpoints =
                      assocEndpoints(*header, source, sourceSize);
                  if (!oldEndpoints)
                    return TALOS_RT_INVALID_HANDLE;
                  AssocEndpointTracking tracking;
                  bool trackEndpoints =
                      oldEndpoints->first != noAssocEndpoint ||
                      oldEndpoints->last != noAssocEndpoint;
                  for (uint64_t index = 0; index != header->capacity; ++index) {
                    uint8_t *address = source + index * stride;
                    auto *slot = reinterpret_cast<AssocSlot *>(address);
                    if (slot->hash == emptyAssocHash)
                      continue;
                    std::memcpy(publish->candidate->data(), address,
                                static_cast<size_t>(stride));
                    tracking.incomingFirst = oldEndpoints->first == index;
                    tracking.incomingLast = oldEndpoints->last == index;
                    talos_rt_status inserted = insertAssocCandidate(
                        replacementHeader, destination, destinationSize,
                        *publish->candidate,
                        trackEndpoints ? &tracking : nullptr);
                    if (inserted != TALOS_RT_OK)
                      return inserted;
                  }
                  *newEndpoints = tracking.indices;
                  return TALOS_RT_OK;
                });
              });
          if (rehash != TALOS_RT_OK)
            return rehash;
          header->buffer = publish->replacement;
          header->capacity = publish->capacity;
          header->ordered = nullptr;
          ++header->epoch;
          return TALOS_RT_OK;
        },
        &publish);
    if (status != TALOS_RT_OK)
      return status;
    if (!publish.retry)
      return TALOS_RT_OK;
  }
}

#if defined(__clang__) || defined(__GNUC__)
__attribute__((noinline, cold))
#endif
talos_rt_status prepareAssocWriteCapacity(talos_rt_gc_lane_v1 *lane,
                                          talos_rt_object_v1 *array,
                                          talos_rt_string_v1 &keyRootValue,
                                          NormalizedAssocKey &normalized,
                                          ContainerHeader &snapshot) {
  while (true) {
    normalized.string = keyRootValue;
    talos_rt_status status = snapshotHeader(array, snapshot);
    if (status != TALOS_RT_OK ||
        snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
      return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
    bool needsCapacity = false;
    if (!snapshot.buffer) {
      if (snapshot.capacity != 0 || snapshot.size != 0)
        return TALOS_RT_INVALID_LIFECYCLE;
      needsCapacity = true;
    } else {
      if (snapshot.capacity == 0 ||
          (snapshot.capacity & (snapshot.capacity - 1)) != 0 ||
          snapshot.size > snapshot.capacity)
        return TALOS_RT_INVALID_HANDLE;
      if (snapshot.size < snapshot.capacity * 3 / 4)
        return TALOS_RT_OK;
      bool found = false;
      uint64_t stride = assocSlotStride(snapshot.element);
      status = accessBuffer(snapshot.buffer, [&](uint8_t *data, uint64_t size) {
        if (stride == 0 || snapshot.capacity > size / stride)
          return TALOS_RT_INVALID_HANDLE;
        found = findAssocSlot(snapshot, data, size, normalized).has_value();
        return TALOS_RT_OK;
      });
      if (status != TALOS_RT_OK)
        return status;
      if (found)
        return TALOS_RT_OK;
      needsCapacity = true;
    }
    if (!needsCapacity)
      return TALOS_RT_OK;
    status = ensureAssocCapacity(lane, array, snapshot.size + 1);
    if (status != TALOS_RT_OK)
      return status;
  }
}

struct SmallBytes {
  std::array<uint8_t, 512> inlineStorage;
  std::vector<uint8_t> heapStorage;
  size_t count = 0;

  uint8_t *data() {
    return count <= inlineStorage.size() ? inlineStorage.data()
                                         : heapStorage.data();
  }
  const uint8_t *data() const {
    return count <= inlineStorage.size() ? inlineStorage.data()
                                         : heapStorage.data();
  }
  size_t size() const { return count; }
  void resize(size_t bytes) {
    if (bytes > inlineStorage.size())
      heapStorage.resize(bytes);
    count = bytes;
  }
};

/// Copy the elements of a queue or dynamic array, in order, while its header is
/// held.
template <typename Buffer>
static talos_rt_status copyValues(ContainerHeader &header, Buffer &values) {
  uint64_t stride = elementStride(header.element);
  uint64_t bytes = 0;
  if (!multiplyFits(header.size, stride, bytes) ||
      bytes > std::numeric_limits<size_t>::max())
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY { values.resize(static_cast<size_t>(bytes)); }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  if (header.size == 0)
    return TALOS_RT_OK;
  return accessSequentialStorage(header, [&](uint8_t *source, uint64_t size) {
    if (size < header.capacity * stride)
      return TALOS_RT_INVALID_HANDLE;
    // The elements of a queue lie in at most two runs.
    uint64_t start = physicalIndex(header, 0);
    uint64_t first = std::min(header.size, header.capacity - start) * stride;
    std::memcpy(values.data(), source + start * stride,
                static_cast<size_t>(first));
    std::memcpy(values.data() + first, source,
                static_cast<size_t>(bytes - first));
    return TALOS_RT_OK;
  });
}

talos_rt_status snapshotValues(talos_rt_object_v1 *container,
                               ContainerHeader &snapshot,
                               std::vector<uint8_t> &values) {
  return withContainerHeader(container, [&](ContainerHeader &header) {
    snapshot = header;
    return copyValues(header, values);
  });
}

struct AssocCloneRoots {
  talos_rt_context *context;
  uint8_t *entries;
  uint64_t count;
  uint64_t stride;
  uint64_t valueOffset;
  talos_rt_assoc_key_kind_v1 keyKind;
  const talos_rt_element_type_v1 *element;
};

void enumerateAssocCloneRoots(void *opaque, ManagedRootVisit visit,
                              void *environment) {
  auto *roots = static_cast<AssocCloneRoots *>(opaque);
  for (uint64_t index = 0; index != roots->count; ++index) {
    auto *slot =
        reinterpret_cast<AssocSlot *>(roots->entries + index * roots->stride);
    if (roots->keyKind == TALOS_RT_ASSOC_KEY_CLASS ||
        roots->keyKind == TALOS_RT_ASSOC_KEY_WILDCARD ||
        roots->keyKind == TALOS_RT_ASSOC_KEY_ELEMENT)
      visit(environment, &slot->object);
    else if (slot->string != 0 && (slot->string & stringTagMask) == 0) {
      if (talos_rt_object_v1 *object = heapStringObject(slot->string))
        visit(environment, &object);
    }
    enumerateTraceSlots(roots->context,
                        reinterpret_cast<uint8_t *>(slot) + roots->valueOffset,
                        roots->element->trace, visit, environment);
  }
}

// The occupied slots of an associative array, `stride` bytes each, in
// storage order.
talos_rt_status snapshotAssocEntries(talos_rt_object_v1 *container,
                                     uint64_t stride, ContainerHeader &snapshot,
                                     std::vector<uint8_t> &entries) {
  return withContainerHeader(container, [&](ContainerHeader &header) {
    snapshot = header;
    uint64_t bytes = 0;
    if (!multiplyFits(header.size, stride, bytes) ||
        bytes > std::numeric_limits<size_t>::max())
      return TALOS_RT_OUT_OF_RESOURCES;
    TALOS_RT_TRY { entries.resize(static_cast<size_t>(bytes)); }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    if (!header.buffer || header.size == 0)
      return TALOS_RT_OK;
    return accessBuffer(header.buffer, [&](uint8_t *data, uint64_t size) {
      if (size < header.capacity * stride)
        return TALOS_RT_INVALID_HANDLE;
      uint64_t output = 0;
      for (uint64_t index = 0; index != header.capacity; ++index) {
        auto *slot = reinterpret_cast<AssocSlot *>(data + index * stride);
        if (slot->hash == emptyAssocHash)
          continue;
        std::memcpy(entries.data() + output * stride, slot,
                    static_cast<size_t>(stride));
        ++output;
      }
      return output == header.size ? TALOS_RT_OK : TALOS_RT_INVALID_HANDLE;
    });
  });
}

// Whether a real in the element holds a NaN, whose assignment is a change of
// any value (IEEE 1800-2023 6.12, 9.4.2, 11.4.5).
static bool valueHasNaN(const talos_rt_element_type_v1 *element,
                        const uint8_t *value) {
  return element && element->real_span_count != 0 &&
         realSpansHaveNaN(element->real_spans, element->real_span_count,
                          [&](uint64_t bit, uint32_t width) {
                            return loadPackedBytes(value, bit, width);
                          });
}

// Cold path for writes of an element that holds reals (IEEE 1800-2023 6.12,
// 9.4.2, 20.5).
#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static RealSliceChange
classifyElementRealChange(const talos_rt_element_type_v1 *element,
                          const uint8_t *oldSlot, const uint8_t *newSlot,
                          bool bytesChanged, uint32_t flags) {
  bool renewed = (flags & TALOS_RT_CONTAINER_WRITE_RENEWED) != 0;
  // A write of a part of the element assigns only the reals in that part.
  if (!bytesChanged)
    return {(flags & TALOS_RT_CONTAINER_WRITE_PART)
                ? renewed
                : valueHasNaN(element, newSlot),
            false};
  uint64_t valueSize = element->value_size;
  bool fourState = (element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
  if (renewed ||
      (fourState && std::memcmp(oldSlot + valueSize, newSlot + valueSize,
                                static_cast<size_t>(valueSize)) != 0))
    return {true, false};
  return classifyRealSliceChange(oldSlot, 0, newSlot, valueSize * 8,
                                 /*bytesChanged=*/true, element->real_spans,
                                 element->real_span_count);
}

static inline RealSliceChange
classifyElementChange(const talos_rt_element_type_v1 *element,
                      const uint8_t *oldSlot, const uint8_t *newSlot,
                      uint32_t flags) {
  bool bytesChanged =
      std::memcmp(oldSlot, newSlot,
                  static_cast<size_t>(elementStride(element))) != 0;
  if (element->real_span_count != 0) [[unlikely]]
    return classifyElementRealChange(element, oldSlot, newSlot, bytesChanged,
                                     flags);
  return {bytesChanged, false};
}

/// Whether a value with this layout has arrays of its own.
static bool holdsContainersImpl(const talos_rt_trace_layout_v1 *layout) {
  for (uint64_t index = 0; index != layout->entry_count; ++index) {
    const talos_rt_trace_entry_v1 &entry = layout->entries[index];
    if (entry.kind == TALOS_RT_TRACE_EMBEDDED
            ? (entry.child_layout && holdsContainersImpl(entry.child_layout))
        : entry.slot_kind & TALOS_RT_MANAGED_SLOT_CANDIDATE
            ? (entry.slot_kind & TALOS_RT_MANAGED_ROOT_KIND_CONTAINER) != 0
            : entry.slot_kind == TALOS_RT_MANAGED_SLOT_CONTAINER)
      return true;
  }
  return false;
}

static inline bool holdsContainers(const talos_rt_trace_layout_v1 *layout) {
  return layout && holdsContainersImpl(layout);
}

/// How to compare two stored values, and what the comparison found.
struct ValueComparison {
  /// A value with a NaN equals none, as when it is assigned (IEEE 1800-2023
  /// 6.12, 9.4.2, 11.4.5).
  bool renews = false;
  /// Set if only a part of the value is written. A NaN that the value holds
  /// itself, not in an array of its own, is then no reason to renew it.
  bool part = false;
  /// In an owned partial element store, identical container handles name
  /// untouched siblings or already-validated fields and do not renew on NaN.
  bool skipSameContainer = false;
  /// Set if an array on the right had references to its elements.
  bool referenced = false;
  /// Set if a value may hold an array that its layout does not tell apart from
  /// bits, as in a union.
  bool opaque = false;
  /// Collects the arrays compared, if the one on the right has references.
  std::vector<std::pair<talos_rt_object_v1 *, talos_rt_object_v1 *>> *matches =
      nullptr;
};

bool storedValuesEqual(const talos_rt_element_type_v1 *element,
                       const uint8_t *left, const uint8_t *right,
                       unsigned depth, ValueComparison &comparison);

} // namespace

static talos_rt_status loadAssocEndpointKey(const ContainerHeader &header,
                                            const AssocSlot &slot,
                                            NormalizedAssocKey &key);

namespace {

/// The storage of a queue or dynamic array, which starts at the slot `start`.
struct StoredSequence {
  const uint8_t *data;
  uint64_t start;
  uint64_t capacity;

  uint64_t slot(uint64_t index) const {
    index += start;
    return index < capacity ? index : index - capacity;
  }
};

/// Whether the first `size` elements of two arrays are equal.
static bool storedElementsEqual(const talos_rt_element_type_v1 *element,
                                uint64_t size, const StoredSequence &left,
                                const StoredSequence &right, unsigned depth,
                                ValueComparison &comparison) {
  uint64_t stride = elementStride(element);
  // Whether elements of the same bytes are equal, and whether others differ.
  bool bytewise = !(comparison.renews && element->real_span_count != 0) &&
                  !holdsContainers(element->trace);
  bool plain = bytewise && !element->trace;
  for (uint64_t index = 0; index != size;) {
    uint64_t leftSlot = left.slot(index), rightSlot = right.slot(index);
    const uint8_t *leftValue = left.data + leftSlot * stride;
    const uint8_t *rightValue = right.data + rightSlot * stride;
    if (plain) {
      uint64_t count = std::min(
          {size - index, left.capacity - leftSlot, right.capacity - rightSlot});
      if (std::memcmp(leftValue, rightValue,
                      static_cast<size_t>(count * stride)) != 0)
        return false;
      index += count;
      continue;
    }
    ++index;
    if (bytewise && stride == sizeof(talos_rt_managed_word_v1) &&
        std::memcmp(leftValue, rightValue, sizeof(talos_rt_managed_word_v1)) ==
            0)
      continue;
    if (!storedValuesEqual(element, leftValue, rightValue, depth + 1,
                           comparison))
      return false;
  }
  return true;
}

/// Calls `access` with the storage of a queue or dynamic array that has
/// elements.
template <typename Access>
static talos_rt_status withStoredSequence(ContainerHeader &header,
                                          Access access) {
  return accessSequentialStorage(header, [&](uint8_t *data, uint64_t size) {
    return size < header.capacity * elementStride(header.element)
               ? TALOS_RT_INVALID_HANDLE
               : access(StoredSequence{data, physicalIndex(header, 0),
                                       header.capacity});
  });
}

/// Whether the elements of two queues or dynamic arrays of the same size and
/// type are equal. They may be the same array.
static bool storedSequencesEqual(ContainerHeader &left, ContainerHeader &right,
                                 unsigned depth, ValueComparison &comparison) {
  auto compare = [&](const StoredSequence &leftValues,
                     const StoredSequence &rightValues) {
    return storedElementsEqual(left.element, left.size, leftValues, rightValues,
                               depth, comparison)
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_ARGUMENT;
  };
  return left.size == 0 ||
         withStoredSequence(left, [&](const StoredSequence &leftValues) {
           if (&left == &right)
             return compare(leftValues, leftValues);
           return withStoredSequence(right,
                                     [&](const StoredSequence &rightValues) {
                                       return compare(leftValues, rightValues);
                                     });
         }) == TALOS_RT_OK;
}

/// Whether two associative arrays of the same size and type have equal entries
/// and defaults. They may be the same array.
static bool storedAssocArraysEqual(ContainerHeader &left,
                                   ContainerHeader &right, unsigned depth,
                                   ValueComparison &comparison) {
  const talos_rt_element_type_v1 *element = left.element;
  bool same = &left == &right;
  // Calls `compare` with the data of both buffers.
  auto access = [&](talos_rt_object_v1 *leftBuffer,
                    talos_rt_object_v1 *rightBuffer, auto compare) {
    return accessBuffer(leftBuffer, [&](uint8_t *leftData, uint64_t leftBytes) {
             if (same)
               return compare(leftData, leftBytes, leftData, leftBytes);
             return accessBuffer(
                 rightBuffer, [&](uint8_t *rightData, uint64_t rightBytes) {
                   return compare(leftData, leftBytes, rightData, rightBytes);
                 });
           }) == TALOS_RT_OK;
  };
  if (left.hasDefault &&
      !access(left.defaultValue, right.defaultValue,
              [&](uint8_t *leftData, uint64_t leftBytes, uint8_t *rightData,
                  uint64_t rightBytes) {
                uint64_t stride = elementStride(element);
                return leftBytes >= stride && rightBytes >= stride &&
                               storedValuesEqual(element, leftData, rightData,
                                                 depth + 1, comparison)
                           ? TALOS_RT_OK
                           : TALOS_RT_INVALID_ARGUMENT;
              }))
    return false;
  if (left.size == 0)
    return true;
  uint64_t stride = assocSlotStride(element);
  uint64_t valueOffset = assocValueOffset(element);
  return access(
      left.buffer, right.buffer,
      [&](uint8_t *leftData, uint64_t leftBytes, uint8_t *rightData,
          uint64_t rightBytes) {
        if (leftBytes < left.capacity * stride)
          return TALOS_RT_INVALID_HANDLE;
        for (uint64_t index = 0; index != left.capacity; ++index) {
          const uint8_t *slot = leftData + index * stride;
          const auto &entry = *reinterpret_cast<const AssocSlot *>(slot);
          if (entry.hash == emptyAssocHash)
            continue;
          const uint8_t *other = slot;
          if (!same) {
            NormalizedAssocKey key;
            key.hash = entry.hash;
            if (left.keyKind == TALOS_RT_ASSOC_KEY_CLASS)
              key.object = entry.object;
            if (loadAssocEndpointKey(left, entry, key) != TALOS_RT_OK)
              return TALOS_RT_INVALID_HANDLE;
            std::optional<uint64_t> found =
                findAssocSlot(right, rightData, rightBytes, key);
            if (!found)
              return TALOS_RT_INVALID_ARGUMENT;
            other = rightData + *found * stride;
          }
          if (!storedValuesEqual(element, slot + valueOffset,
                                 other + valueOffset, depth + 1, comparison))
            return TALOS_RT_INVALID_ARGUMENT;
        }
        return TALOS_RT_OK;
      });
}

/// Whether two arrays may be equal: both have the same type and size.
static bool sameContainerShape(const ContainerHeader &left,
                               const ContainerHeader &right) {
  return left.element == right.element && left.size == right.size &&
         left.kind == right.kind && !left.isMailbox && !right.isMailbox &&
         left.bound == right.bound && left.keyKind == right.keyKind &&
         left.hasDefault == right.hasDefault &&
         left.boxTypeID == right.boxTypeID;
}

/// Whether two container words hold equal values: the same elements in the
/// same order, or for an associative array the same entries and default. An
/// unallocated array equals an empty one. A mailbox is an identity.
bool storedContainersEqual(talos_rt_managed_word_v1 leftWord,
                           talos_rt_managed_word_v1 rightWord, unsigned depth,
                           ValueComparison &comparison) {
  if (leftWord == 0 && rightWord == 0)
    return true;
  if (depth > maxStoredValueDepth || ((leftWord | rightWord) & stringTagMask))
    return false;
  talos_rt_object_v1 *left = talos_rt_object_from_managed_word(leftWord);
  talos_rt_object_v1 *right = talos_rt_object_from_managed_word(rightWord);
  auto compare = [&](ContainerHeader &leftHeader,
                     ContainerHeader &rightHeader) {
    if (rightHeader.referenceCount != 0) {
      comparison.referenced = true;
      if (comparison.matches)
        comparison.matches->emplace_back(left, right);
    }
    if (!sameContainerShape(leftHeader, rightHeader))
      return TALOS_RT_INVALID_ARGUMENT;
    return (leftHeader.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY
                ? storedAssocArraysEqual
                : storedSequencesEqual)(leftHeader, rightHeader, depth,
                                        comparison)
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_ARGUMENT;
  };
  if (!left || !right)
    return withContainerHeader(
               left ? left : right, [&](ContainerHeader &header) {
                 comparison.referenced |= right && header.referenceCount != 0;
                 return header.size == 0 && !header.hasDefault &&
                                !header.isMailbox && header.boxTypeID == 0
                            ? TALOS_RT_OK
                            : TALOS_RT_INVALID_ARGUMENT;
               }) == TALOS_RT_OK;
  if (left == right) {
    if (comparison.skipSameContainer)
      return true;
    return withContainerHeader(left, [&](ContainerHeader &header) {
             if (header.referenceCount != 0) {
               comparison.referenced = true;
               if (comparison.matches)
                 comparison.matches->emplace_back(left, right);
             }
             if (header.isMailbox)
               return TALOS_RT_INVALID_ARGUMENT;
             // Identical storage is equal at once unless elements can hold a
             // NaN or child arrays (IEEE 1800-2023 7.9.9, 9.4.2).
             if (!(comparison.renews && header.element->real_span_count != 0) &&
                 !holdsContainers(header.element->trace))
               return TALOS_RT_OK;
             return (header.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY
                         ? storedAssocArraysEqual
                         : storedSequencesEqual)(header, header, depth,
                                                 comparison)
                        ? TALOS_RT_OK
                        : TALOS_RT_INVALID_ARGUMENT;
           }) == TALOS_RT_OK;
  }
  // Two lanes that compare the same arrays lock them in the same order.
  bool leftFirst = std::less<>()(left, right);
  return withContainerHeader(
             leftFirst ? left : right, [&](ContainerHeader &first) {
               return withContainerHeader(
                   leftFirst ? right : left, [&](ContainerHeader &second) {
                     return leftFirst ? compare(first, second)
                                      : compare(second, first);
                   });
             }) == TALOS_RT_OK;
}

/// Whether two words of a slot that holds a string or an array are equal
/// values. Any other handle is an identity.
static bool storedWordsEqual(talos_rt_managed_slot_kind_v1 kind,
                             talos_rt_managed_word_v1 left,
                             talos_rt_managed_word_v1 right, unsigned depth,
                             ValueComparison &comparison) {
  if (kind == TALOS_RT_MANAGED_SLOT_CONTAINER)
    return storedContainersEqual(left, right, depth, comparison);
  comparison.opaque |= (kind & TALOS_RT_MANAGED_SLOT_CANDIDATE) &&
                       (kind & TALOS_RT_MANAGED_ROOT_KIND_CONTAINER);
  if (left == right)
    return true;
  if (kind != TALOS_RT_MANAGED_SLOT_STRING)
    return false;
  // An inline string has one encoding.
  if ((left & right & stringTagMask) == stringInlineTag)
    return false;
  StringView leftView, rightView;
  return readString(left, leftView) == TALOS_RT_OK &&
         readString(right, rightView) == TALOS_RT_OK &&
         leftView.size == rightView.size &&
         (leftView.size == 0 ||
          std::memcmp(leftView.bytes, rightView.bytes,
                      static_cast<size_t>(leftView.size)) == 0);
}

/// Whether the managed words that two images of one layout hold are equal
/// values. Clears each equal pair, so that the rest compares bytewise.
static bool tracedSlotsEqual(const talos_rt_trace_layout_v1 *layout,
                             uint8_t *left, uint8_t *right, unsigned depth,
                             ValueComparison &comparison) {
  for (uint64_t index = 0; index != layout->entry_count; ++index) {
    const talos_rt_trace_entry_v1 &entry = layout->entries[index];
    for (uint64_t item = 0; item != entry.count; ++item) {
      uint64_t offset = entry.offset + item * entry.stride;
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
        if (entry.child_layout &&
            !tracedSlotsEqual(entry.child_layout, left + offset, right + offset,
                              depth, comparison))
          return false;
        continue;
      }
      talos_rt_managed_word_v1 leftWord, rightWord;
      std::memcpy(&leftWord, left + offset, sizeof(leftWord));
      std::memcpy(&rightWord, right + offset, sizeof(rightWord));
      if (entry.kind != TALOS_RT_TRACE_STRONG) {
        if (leftWord != rightWord)
          return false;
        continue;
      }
      if (!storedWordsEqual(entry.slot_kind, leftWord, rightWord, depth,
                            comparison))
        return false;
      std::memset(left + offset, 0, sizeof(leftWord));
      std::memset(right + offset, 0, sizeof(rightWord));
    }
  }
  return true;
}

/// Whether two stored values of `element` are equal. A container or string
/// the value holds is compared by what it holds, not by handle: storing a copy
/// of the value already there changes nothing (IEEE 1800-2023 9.4.2). Distinct
/// zero sign bits stay distinct for bit readers.
bool storedValuesEqual(const talos_rt_element_type_v1 *element,
                       const uint8_t *left, const uint8_t *right,
                       unsigned depth, ValueComparison &comparison) {
  if (comparison.renews && !(comparison.part && depth == 0) &&
      valueHasNaN(element, left))
    return false;
  size_t stride = static_cast<size_t>(elementStride(element));
  const talos_rt_trace_layout_v1 *trace = element->trace;
  if (trace && stride == sizeof(talos_rt_managed_word_v1) &&
      trace->entry_count == 1 &&
      trace->entries[0].kind == TALOS_RT_TRACE_STRONG) {
    talos_rt_managed_word_v1 leftWord, rightWord;
    std::memcpy(&leftWord, left, sizeof(leftWord));
    std::memcpy(&rightWord, right, sizeof(rightWord));
    return storedWordsEqual(trace->entries[0].slot_kind, leftWord, rightWord,
                            depth, comparison);
  }
  // Even the same arrays have to be looked at for a NaN or references.
  if (std::memcmp(left, right, stride) == 0 && !holdsContainers(trace))
    return true;
  if (!trace)
    return false;
  std::array<uint8_t, 256> local;
  std::vector<uint8_t> large;
  uint8_t *images = local.data();
  if (stride > local.size() / 2) {
    TALOS_RT_TRY { large.resize(2 * stride); }
    TALOS_RT_CATCH(const std::bad_alloc &) { return false; }
    images = large.data();
  }
  std::memcpy(images, left, stride);
  std::memcpy(images + stride, right, stride);
  return tracedSlotsEqual(trace, images, images + stride, depth, comparison) &&
         std::memcmp(images, images + stride, stride) == 0;
}

// Whether storing `value` where an equal one may be is no change. `renewed`
// tells whether a store to a part of the element is one of a NaN; without it
// the whole element is stored.
bool storesEqualValue(const talos_rt_element_type_v1 *element,
                      const uint8_t *previous, const uint8_t *value,
                      std::optional<bool> renewed, bool owned = false) {
  ValueComparison comparison;
  comparison.renews = true;
  comparison.part = renewed.has_value();
  comparison.skipSameContainer = owned;
  return !renewed.value_or(false) &&
         storedValuesEqual(element, value, previous, 0, comparison);
}

// Copies into `stored` each container slot that `value`, an equal value,
// allocates where `stored` has none. An empty array equals an unallocated one,
// so publishing only the newly allocated slots gives a reference inside it an
// owner without detaching references to sibling slots (IEEE 1800-2023 7.8.7,
// 7.10.3, 13.5.2).
bool publishAllocatedContainers(const talos_rt_trace_layout_v1 *layout,
                                uint8_t *stored, const uint8_t *value) {
  if (!layout)
    return false;
  bool published = false;
  for (uint64_t index = 0; index != layout->entry_count; ++index) {
    const talos_rt_trace_entry_v1 &entry = layout->entries[index];
    bool embedded = entry.kind == TALOS_RT_TRACE_EMBEDDED;
    if (embedded ? !entry.child_layout
                 : entry.kind != TALOS_RT_TRACE_STRONG ||
                       entry.slot_kind != TALOS_RT_MANAGED_SLOT_CONTAINER)
      continue;
    for (uint64_t item = 0; item != entry.count; ++item) {
      uint64_t offset = entry.offset + item * entry.stride;
      if (embedded) {
        published |= publishAllocatedContainers(entry.child_layout,
                                                stored + offset,
                                                value + offset);
        continue;
      }
      talos_rt_managed_word_v1 storedWord, valueWord;
      std::memcpy(&storedWord, stored + offset, sizeof(storedWord));
      std::memcpy(&valueWord, value + offset, sizeof(valueWord));
      if (!storedWord && valueWord) {
        std::memcpy(stored + offset, &valueWord, sizeof(valueWord));
        published = true;
      }
    }
  }
  return published;
}

static void setTracedContainerParents(talos_rt_context *context,
                                      const uint8_t *image,
                                      const talos_rt_trace_layout_v1 *layout,
                                      talos_rt_object_v1 *parent);

talos_rt_status cloneAssocContainer(talos_rt_gc_lane_v1 *lane,
                                    talos_rt_object_v1 *container,
                                    const ContainerHeader &initial,
                                    talos_rt_object_v1 **outContainer) {
  uint64_t stride = assocSlotStride(initial.element);
  uint64_t valueOffset = assocValueOffset(initial.element);
  std::vector<uint8_t> entries;
  ContainerHeader snapshot;
  if (talos_rt_status status =
          snapshotAssocEntries(container, stride, snapshot, entries);
      status != TALOS_RT_OK)
    return status;

  AssocCloneRoots roots{talos_rt_managed_lane_context(lane),
                        entries.data(),
                        snapshot.size,
                        stride,
                        valueOffset,
                        snapshot.keyKind,
                        snapshot.element};
  ManagedRootProvider provider{};
  talos_rt_status status = talos_rt_managed_roots_push(
      lane, &provider, enumerateAssocCloneRoots, &roots);
  if (status != TALOS_RT_OK)
    return status;
  talos_rt_object_v1 *result = nullptr;
  // The source is in the lane's context (cloneContainerImpl), whose
  // registered descriptor its header holds.
  status = initializeAssoc<true>(
      lane, snapshot.element, snapshot.keyKind, snapshot.keyWidth, &result,
      snapshot.associativeKey.element, snapshot.associativeKey.plan);
  ScopedManagedRoot resultRoot(lane, &result);
  if (status == TALOS_RT_OK && resultRoot.getStatus() != TALOS_RT_OK)
    status = resultRoot.getStatus();
  std::vector<uint8_t> defaultBytes;
  if (status == TALOS_RT_OK && snapshot.hasDefault) {
    TALOS_RT_TRY {
      defaultBytes.resize(static_cast<size_t>(elementStride(snapshot.element)));
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { status = TALOS_RT_OUT_OF_MEMORY; }
    if (status == TALOS_RT_OK)
      status = accessBuffer(
          snapshot.defaultValue, [&](uint8_t *data, uint64_t size) {
            if (size < defaultBytes.size())
              return TALOS_RT_INVALID_HANDLE;
            std::memcpy(defaultBytes.data(), data, defaultBytes.size());
            return TALOS_RT_OK;
          });
    if (status == TALOS_RT_OK) {
      const void *unknown =
          snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE
              ? defaultBytes.data() + snapshot.element->value_size
              : nullptr;
      status = talos_rt_v1_assoc_set_default(lane, result, defaultBytes.data(),
                                             unknown);
    }
  }
  if (status == TALOS_RT_OK && snapshot.size != 0) {
    status = ensureAssocCapacity(lane, result, snapshot.size);
    if (status == TALOS_RT_OK &&
        snapshot.keyKind != TALOS_RT_ASSOC_KEY_ELEMENT) {
      if (snapshot.element->trace)
        for (uint64_t index = 0; status == TALOS_RT_OK && index != snapshot.size;
             ++index)
          status = talos_rt_clone_traced_containers(
              lane, entries.data() + index * stride + valueOffset,
              snapshot.element->trace);
      if (status == TALOS_RT_OK) {
        std::vector<uint8_t> candidate;
        TALOS_RT_TRY { candidate.resize(static_cast<size_t>(stride)); }
        TALOS_RT_CATCH(const std::bad_alloc &) {
          status = TALOS_RT_OUT_OF_MEMORY;
        }
        if (status == TALOS_RT_OK)
          status = withContainerHeader(result, [&](ContainerHeader &header) {
            return accessBuffer(header.buffer, [&](uint8_t *data,
                                                   uint64_t size) {
              AssocEndpoints *endpoints = assocEndpoints(header, data, size);
              if (!endpoints)
                return TALOS_RT_INVALID_HANDLE;
              *endpoints = {};
              for (uint64_t index = 0; index != snapshot.size; ++index) {
                std::memcpy(candidate.data(), entries.data() + index * stride,
                            static_cast<size_t>(stride));
                talos_rt_status inserted =
                    insertAssocCandidate(header, data, size, candidate);
                if (inserted != TALOS_RT_OK)
                  return inserted;
              }
              header.size = snapshot.size;
              header.ordered = nullptr;
              ++header.epoch;
              return TALOS_RT_OK;
            });
          });
        if (status == TALOS_RT_OK && holdsContainers(snapshot.element->trace)) {
          talos_rt_context *context = talos_rt_managed_lane_context(lane);
          for (uint64_t index = 0; index != snapshot.size; ++index)
            setTracedContainerParents(
                context, entries.data() + index * stride + valueOffset,
                snapshot.element->trace, result);
        }
      }
    } else {
      for (uint64_t index = 0; status == TALOS_RT_OK && index != snapshot.size;
           ++index) {
        auto *slot =
            reinterpret_cast<AssocSlot *>(entries.data() + index * stride);
        talos_rt_assoc_key_v1 key{};
        key.kind = snapshot.keyKind;
        key.width = snapshot.keyWidth;
        std::vector<uint8_t> elementKey;
        // The clone's write makes its own deep copy of the stored key.
        status = readAssocKeyBox(slot->object, elementKey, key);
        if (status != TALOS_RT_OK)
          break;
        const uint8_t *value = reinterpret_cast<uint8_t *>(slot) + valueOffset;
        const void *unknown =
            snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE
                ? value + snapshot.element->value_size
                : nullptr;
        status = talos_rt_v1_container_write_element(lane, result, 0, &key,
                                                     value, unknown, 0, 0);
      }
    }
  }
  talos_rt_status providerPop = talos_rt_managed_roots_pop(lane, &provider);
  if (status == TALOS_RT_OK)
    status = providerPop;
  if (status == TALOS_RT_OK)
    *outContainer = result;
  return status;
}

static bool hasActiveReferences(const ContainerHeader &header) {
  if (header.referenceCount == 0)
    return false;
  bool active = false;
  talos_rt_status status =
      accessBuffer(header.referenceBuffer, [&](uint8_t *data, uint64_t size) {
        if (header.referenceCount > size / sizeof(void *))
          return TALOS_RT_INVALID_HANDLE;
        auto *references = reinterpret_cast<talos_rt_object_v1 **>(data);
        for (uint64_t ordinal = 0; ordinal != header.referenceCount;
             ++ordinal) {
          talos_rt_object_v1 *pathObject = nullptr;
          if (talos_rt_v1_weak_get(references[ordinal], &pathObject) !=
              TALOS_RT_OK)
            return TALOS_RT_INVALID_HANDLE;
          if (!pathObject)
            continue;
          bool live = false;
          talos_rt_status accessStatus = talos_rt_managed_object_access(
              pathObject, TALOS_RT_MANAGED_REFERENCE_PATH,
              [](void *opaque, uint8_t *object,
                 uint64_t extent) -> talos_rt_status {
                if (extent != sizeof(ReferencePathHeader))
                  return TALOS_RT_INVALID_HANDLE;
                auto *path =
                    reinterpret_cast<const ReferencePathHeader *>(object);
                *static_cast<bool *>(opaque) = !path->detached;
                return TALOS_RT_OK;
              },
              &live);
          if (accessStatus != TALOS_RT_OK)
            return accessStatus;
          if (live) {
            active = true;
            break;
          }
        }
        return TALOS_RT_OK;
      });
  return status != TALOS_RT_OK || active;
}

static talos_rt_object_v1 *
containerFromTracedWord(talos_rt_context *context,
                        talos_rt_managed_slot_kind_v1 kind,
                        talos_rt_managed_word_v1 word) {
  if (word == 0 || (word & stringTagMask) != 0)
    return nullptr;
  bool candidate = (kind & TALOS_RT_MANAGED_SLOT_CANDIDATE) != 0 &&
                   (kind & TALOS_RT_MANAGED_ROOT_KIND_CONTAINER) != 0;
  if (kind != TALOS_RT_MANAGED_SLOT_CONTAINER && !candidate)
    return nullptr;
  if (candidate &&
      (!context ||
       talos_rt_v1_gc_candidate_root(
           context, word, TALOS_RT_MANAGED_ROOT_KIND_CONTAINER) == 0))
    return nullptr;
  talos_rt_object_v1 *object = talos_rt_object_from_managed_word(word);
  if (!object ||
      talos_rt_managed_object_kind(object) != TALOS_RT_MANAGED_CONTAINER)
    return nullptr;
  return object;
}

static bool containerTreeHasLiveReferences(talos_rt_context *context,
                                           talos_rt_managed_word_v1 word,
                                           unsigned depth);

// Rule for container replacement on store (IEEE 1800-2023 7.6, 7.10.3, 13.5.2):
// a non-null container slot in `oldBytes` is replaced iff `newBytes` is null
// (whole replacement) or its word differs from `newBytes` (whole-element stores
// deep-clone non-mailbox containers; partial Owned stores keep untouched
// siblings equal). Returns whether any replaced container tree has active
// element references.
static bool
replacedContainersHaveLiveReferences(talos_rt_context *context,
                                     const talos_rt_trace_layout_v1 *layout,
                                     const uint8_t *oldBytes,
                                     const uint8_t *newBytes,
                                     unsigned depth = 0) {
  for (uint64_t index = 0; layout && index != layout->entry_count; ++index) {
    const talos_rt_trace_entry_v1 &entry = layout->entries[index];
    for (uint64_t item = 0; item != entry.count; ++item) {
      uint64_t offset = entry.offset + item * entry.stride;
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
        if (replacedContainersHaveLiveReferences(
                context, entry.child_layout, oldBytes + offset,
                newBytes ? newBytes + offset : nullptr, depth))
          return true;
        continue;
      }
      if (entry.kind != TALOS_RT_TRACE_STRONG)
        continue;
      talos_rt_managed_word_v1 oldWord = 0;
      std::memcpy(&oldWord, oldBytes + offset, sizeof(oldWord));
      if (oldWord == 0)
        continue;
      if (newBytes) {
        talos_rt_managed_word_v1 newWord = 0;
        std::memcpy(&newWord, newBytes + offset, sizeof(newWord));
        if (oldWord == newWord)
          continue;
      }
      if (!containerFromTracedWord(context, entry.slot_kind, oldWord))
        continue;
      if (containerTreeHasLiveReferences(context, oldWord, depth + 1))
        return true;
    }
  }
  return false;
}

static bool containerTreeHasLiveReferences(talos_rt_context *context,
                                           talos_rt_managed_word_v1 word,
                                           unsigned depth) {
  if (word == 0)
    return false;
  if (depth > maxStoredValueDepth)
    return true;
  talos_rt_object_v1 *object = talos_rt_object_from_managed_word(word);
  if (!object || (word & stringTagMask) != 0 ||
      talos_rt_managed_object_kind(object) != TALOS_RT_MANAGED_CONTAINER)
    return true;
  ContainerHeader header{};
  if (snapshotHeader(object, header) != TALOS_RT_OK)
    return true;
  if (header.isMailbox)
    return false;
  if (hasActiveReferences(header))
    return true;
  if (!holdsContainers(header.element->trace))
    return false;
  const talos_rt_element_type_v1 *element = header.element;
  uint64_t stride = elementStride(element);
  if (header.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY) {
    std::vector<uint8_t> elemValues;
    if (snapshotValues(object, header, elemValues) != TALOS_RT_OK)
      return true;
    for (uint64_t index = 0; index * stride != elemValues.size(); ++index)
      if (replacedContainersHaveLiveReferences(
              context, element->trace, elemValues.data() + index * stride,
              nullptr, depth))
        return true;
    return false;
  }
  if (header.hasDefault) {
    std::vector<uint8_t> defaultBytes;
    TALOS_RT_TRY { defaultBytes.resize(static_cast<size_t>(stride)); }
    TALOS_RT_CATCH(const std::bad_alloc &) { return true; }
    if (accessBuffer(header.defaultValue, [&](uint8_t *data, uint64_t size) {
          if (size < stride)
            return TALOS_RT_INVALID_HANDLE;
          std::memcpy(defaultBytes.data(), data, static_cast<size_t>(stride));
          return TALOS_RT_OK;
        }) != TALOS_RT_OK)
      return true;
    if (replacedContainersHaveLiveReferences(context, element->trace,
                                             defaultBytes.data(), nullptr,
                                             depth))
      return true;
  }
  uint64_t slotStride = assocSlotStride(element);
  uint64_t valueOffset = assocValueOffset(element);
  std::vector<uint8_t> slots;
  ContainerHeader snapshot = header;
  if (snapshotAssocEntries(object, slotStride, snapshot, slots) != TALOS_RT_OK)
    return true;
  for (uint64_t index = 0; index != snapshot.size; ++index)
    if (replacedContainersHaveLiveReferences(
            context, element->trace,
            slots.data() + index * slotStride + valueOffset, nullptr, depth))
      return true;
  return false;
}

enum class ElementSlotStoreAction : uint8_t {
  OverwriteChanged,
  OverwriteEqualOutdate,
  KeepEqual,
};

// Decide how an element store updates an existing slot (IEEE 1800-2023 6.12,
// 7.6, 7.10.3, 9.4.2, 11.4.5, 13.5.2): value change controls epoch and watcher
// wakeup; live references in any container replaced by this store force
// replacing the slot handles even when the stored value is unchanged.
static ElementSlotStoreAction
classifyElementSlotStore(talos_rt_context *context,
                         const talos_rt_element_type_v1 *element,
                         const uint8_t *previous, const uint8_t *prepared,
                         std::optional<bool> renewed, bool owned) {
  if (owned && element->trace &&
      !(renewed ? *renewed : valueHasNaN(element, prepared)) &&
      std::memcmp(previous, prepared,
                  static_cast<size_t>(elementStride(element))) == 0)
    return ElementSlotStoreAction::KeepEqual;
  if (!storesEqualValue(element, previous, prepared, renewed, owned))
    return ElementSlotStoreAction::OverwriteChanged;
  if (replacedContainersHaveLiveReferences(context, element->trace, previous,
                                           prepared))
    return ElementSlotStoreAction::OverwriteEqualOutdate;
  return ElementSlotStoreAction::KeepEqual;
}

static void setContainerParent(talos_rt_object_v1 *child,
                               talos_rt_object_v1 *parent) {
  if (!child)
    return;
  bool updated = false;
  (void)withContainerHeader(child, [&](ContainerHeader &header) {
    // Mailboxes share identity like class handles (IEEE 1800-2023 15.4).
    if (!header.isMailbox) {
      header.parentContainer = parent;
      updated = true;
    }
    return TALOS_RT_OK;
  });
  if (updated)
    talos_rt_set_container_nested(child, parent != nullptr);
}

static void setTracedContainerParents(talos_rt_context *context,
                                      const uint8_t *image,
                                      const talos_rt_trace_layout_v1 *layout,
                                      talos_rt_object_v1 *parent) {
  for (uint64_t index = 0; layout && index != layout->entry_count; ++index) {
    const talos_rt_trace_entry_v1 &entry = layout->entries[index];
    for (uint64_t item = 0; item != entry.count; ++item) {
      uint64_t offset = entry.offset + item * entry.stride;
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
        setTracedContainerParents(context, image + offset, entry.child_layout,
                                  parent);
        continue;
      }
      if (entry.kind != TALOS_RT_TRACE_STRONG)
        continue;
      talos_rt_managed_word_v1 word = 0;
      std::memcpy(&word, image + offset, sizeof(word));
      if (talos_rt_object_v1 *object =
              containerFromTracedWord(context, entry.slot_kind, word))
        setContainerParent(object, parent);
    }
  }
}

static void
updateReplacedContainerParents(talos_rt_context *context,
                               const uint8_t *oldImage, const uint8_t *newImage,
                               const talos_rt_trace_layout_v1 *layout,
                               talos_rt_object_v1 *parent) {
  for (uint64_t index = 0; layout && index != layout->entry_count; ++index) {
    const talos_rt_trace_entry_v1 &entry = layout->entries[index];
    for (uint64_t item = 0; item != entry.count; ++item) {
      uint64_t offset = entry.offset + item * entry.stride;
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
        updateReplacedContainerParents(context, oldImage + offset,
                                       newImage + offset, entry.child_layout,
                                       parent);
        continue;
      }
      if (entry.kind != TALOS_RT_TRACE_STRONG)
        continue;
      talos_rt_managed_word_v1 oldWord = 0;
      talos_rt_managed_word_v1 newWord = 0;
      std::memcpy(&oldWord, oldImage + offset, sizeof(oldWord));
      std::memcpy(&newWord, newImage + offset, sizeof(newWord));
      if (oldWord == newWord)
        continue;
      if (talos_rt_object_v1 *oldObject =
              containerFromTracedWord(context, entry.slot_kind, oldWord))
        setContainerParent(oldObject, nullptr);
      if (talos_rt_object_v1 *newObject =
              containerFromTracedWord(context, entry.slot_kind, newWord))
        setContainerParent(newObject, parent);
    }
  }
}

static void
setPublishedContainerParents(talos_rt_context *context, const uint8_t *oldImage,
                             const uint8_t *newImage,
                             const talos_rt_trace_layout_v1 *layout,
                             talos_rt_object_v1 *parent) {
  for (uint64_t index = 0; layout && index != layout->entry_count; ++index) {
    const talos_rt_trace_entry_v1 &entry = layout->entries[index];
    for (uint64_t item = 0; item != entry.count; ++item) {
      uint64_t offset = entry.offset + item * entry.stride;
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
        setPublishedContainerParents(context, oldImage + offset,
                                     newImage + offset, entry.child_layout,
                                     parent);
        continue;
      }
      if (entry.kind != TALOS_RT_TRACE_STRONG)
        continue;
      talos_rt_managed_word_v1 oldWord = 0;
      talos_rt_managed_word_v1 newWord = 0;
      std::memcpy(&oldWord, oldImage + offset, sizeof(oldWord));
      std::memcpy(&newWord, newImage + offset, sizeof(newWord));
      if (oldWord != 0 || newWord == 0)
        continue;
      if (talos_rt_object_v1 *newObject =
              containerFromTracedWord(context, entry.slot_kind, newWord))
        setContainerParent(newObject, parent);
    }
  }
}

static talos_rt_status
prepareOwnedElementValue(talos_rt_context *context,
                         const talos_rt_element_type_v1 *element,
                         const void *value, const void *unknown,
                         std::vector<uint8_t> &storage) {
  if (!element || !value ||
      ((element->flags & TALOS_RT_ELEMENT_FOUR_STATE) && !unknown))
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t stride = elementStride(element);
  if (stride > std::numeric_limits<size_t>::max())
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY { storage.assign(static_cast<size_t>(stride), 0); }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  std::memcpy(storage.data(), value, static_cast<size_t>(element->value_size));
  if (element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
    std::memcpy(storage.data() + element->value_size, unknown,
                static_cast<size_t>(element->value_size));
  return validateManagedSlots(context, element, storage.data());
}

/// Whether the assignment of `container` to a variable that holds `current` is
/// no change of its value (IEEE 1800-2023 9.4.2). The header of `container` is
/// `assigned` and its elements, unless it is associative, are `values`.
static bool assignsEqualContainer(talos_rt_object_v1 *container,
                                  const ContainerHeader &assigned,
                                  const uint8_t *values,
                                  talos_rt_object_v1 *current,
                                  ValueComparison &comparison) {
  comparison.renews = true;
  if (container == current ||
      assigned.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return storedContainersEqual(talos_rt_managed_word_from_object(container),
                                 talos_rt_managed_word_from_object(current), 0,
                                 comparison);
  return withContainerHeader(current, [&](ContainerHeader &header) {
           comparison.referenced |= header.referenceCount != 0;
           if (!sameContainerShape(assigned, header))
             return TALOS_RT_INVALID_ARGUMENT;
           if (header.size == 0)
             return TALOS_RT_OK;
           return withStoredSequence(
               header, [&](const StoredSequence &sequence) {
                 return storedElementsEqual(
                            header.element, header.size,
                            StoredSequence{values, 0, header.size}, sequence, 0,
                            comparison)
                            ? TALOS_RT_OK
                            : TALOS_RT_INVALID_ARGUMENT;
               });
         }) == TALOS_RT_OK;
}

/// Give `container` the references to elements of `current`, whose value it
/// has.
static talos_rt_status moveReferences(talos_rt_object_v1 *container,
                                      talos_rt_object_v1 *current) {
  talos_rt_status status = withContainerHeader(
      current, [&](ContainerHeader &from) -> talos_rt_status {
        uint64_t live = 0;
        talos_rt_status status = accessBuffer(
            from.referenceBuffer,
            [&](uint8_t *data, uint64_t size) -> talos_rt_status {
              if (from.referenceCount > size / sizeof(void *))
                return TALOS_RT_INVALID_HANDLE;
              auto *references = reinterpret_cast<talos_rt_object_v1 **>(data);
              for (uint64_t index = 0; index != from.referenceCount; ++index) {
                talos_rt_object_v1 *path = nullptr;
                talos_rt_status status =
                    talos_rt_v1_weak_get(references[index], &path);
                if (status != TALOS_RT_OK)
                  return status;
                if (!path)
                  continue;
                struct Move {
                  talos_rt_object_v1 *from;
                  talos_rt_object_v1 *to;
                  bool done = false;
                } request{current, container};
                status = talos_rt_managed_object_access(
                    path, TALOS_RT_MANAGED_REFERENCE_PATH,
                    [](void *opaque, uint8_t *object, uint64_t extent) {
                      if (extent != sizeof(ReferencePathHeader))
                        return TALOS_RT_INVALID_HANDLE;
                      auto *move = static_cast<Move *>(opaque);
                      auto *path =
                          reinterpret_cast<ReferencePathHeader *>(object);
                      if (path->owner == move->from && !path->detached) {
                        path->owner = move->to;
                        move->done = true;
                      }
                      return TALOS_RT_OK;
                    },
                    &request);
                if (status != TALOS_RT_OK)
                  return status;
                if (request.done)
                  references[live++] = references[index];
              }
              return TALOS_RT_OK;
            });
        if (status != TALOS_RT_OK)
          return status;
        return withContainerHeader(container, [&](ContainerHeader &to) {
          to.referenceBuffer = from.referenceBuffer;
          to.referenceCapacity = from.referenceCapacity;
          to.referenceCount = live;
          from.referenceBuffer = nullptr;
          from.referenceCapacity = from.referenceCount = 0;
          from.referenceIndex = nullptr;
          from.referenceIndexCapacity = 0;
          return TALOS_RT_OK;
        });
      });
  if (status == TALOS_RT_OK)
    talos_rt_transfer_managed_ref_watch(current, container, /*move=*/true);
  return status;
}

/// Outdate the references to elements of `current` and of the arrays in it,
/// which an assignment does (IEEE 1800-2023 7.10.3, 13.5.2), although the
/// variable keeps `current`: a copy that no variable holds takes them over.
/// `outContainer` is what the variable has then.
static talos_rt_status outdateReferences(talos_rt_gc_lane_v1 *lane,
                                         talos_rt_object_v1 *current,
                                         talos_rt_object_v1 **outContainer) {
  ScopedManagedRoot currentRoot(lane, &current);
  if (currentRoot.getStatus() != TALOS_RT_OK)
    return currentRoot.getStatus();
  talos_rt_object_v1 *copy = nullptr;
  ScopedManagedRoot copyRoot(lane, &copy);
  if (copyRoot.getStatus() != TALOS_RT_OK)
    return copyRoot.getStatus();
  talos_rt_status status = cloneContainerImpl(lane, current, &copy);
  if (status != TALOS_RT_OK)
    return status;
  std::vector<std::pair<talos_rt_object_v1 *, talos_rt_object_v1 *>> matches;
  ValueComparison pairing;
  pairing.matches = &matches;
  TALOS_RT_TRY {
    if (!storedContainersEqual(talos_rt_managed_word_from_object(copy),
                               talos_rt_managed_word_from_object(current), 0,
                               pairing))
      return TALOS_RT_INVALID_HANDLE;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  for (auto [to, from] : matches)
    if (status = moveReferences(to, from); status != TALOS_RT_OK)
      return status;
  *outContainer = current;
  return TALOS_RT_OK;
}

talos_rt_status cloneContainerImpl(talos_rt_gc_lane_v1 *lane,
                                   talos_rt_object_v1 *container,
                                   talos_rt_object_v1 **outContainer,
                                   talos_rt_object_v1 *current) {
  if (!lane || !outContainer)
    return TALOS_RT_INVALID_ARGUMENT;
  *outContainer = nullptr;
  if (!container)
    return TALOS_RT_OK;
  if (talos_rt_managed_object_context(container) !=
      talos_rt_managed_lane_context(lane))
    return TALOS_RT_INVALID_HANDLE;
  talos_rt_gc_root_v1 sourceRoot{};
  talos_rt_status status =
      talos_rt_v1_gc_root_push(lane, &sourceRoot, &container);
  if (status != TALOS_RT_OK)
    return status;
  ContainerHeader snapshot{};
  SmallBytes values;
  bool identicalSelf = false;
  status = withContainerHeader(container, [&](ContainerHeader &header) {
    snapshot = header;
    if (header.isMailbox)
      return TALOS_RT_OK;
    if (container == current && header.element->real_span_count == 0 &&
        !holdsContainers(header.element->trace)) {
      identicalSelf = true;
      return TALOS_RT_OK;
    }
    return header.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY
               ? TALOS_RT_OK
               : copyValues(header, values);
  });
  // Mailboxes and semaphores are class identities (IEEE 1800-2023 15.3, 15.4);
  // a mailbox is backed by queue storage. Copying a message or aggregate that
  // holds one shares that identity, not its messages or keys.
  if ((status == TALOS_RT_OK && snapshot.isMailbox) ||
      (status == TALOS_RT_INVALID_HANDLE && isSemaphore(container))) {
    status = talos_rt_v1_gc_root_pop(lane, &sourceRoot);
    if (status == TALOS_RT_OK)
      *outContainer = container;
    return status;
  }
  if (status == TALOS_RT_OK && identicalSelf) {
    if (snapshot.referenceCount != 0)
      status = outdateReferences(lane, current, outContainer);
    else
      *outContainer = current;
    talos_rt_status sourcePop = talos_rt_v1_gc_root_pop(lane, &sourceRoot);
    return status == TALOS_RT_OK ? sourcePop : status;
  }
  ValueComparison comparison;
  if (status == TALOS_RT_OK && current &&
      assignsEqualContainer(container, snapshot, values.data(), current,
                            comparison) &&
      !comparison.opaque) {
    if (comparison.referenced)
      status = outdateReferences(lane, current, outContainer);
    else
      *outContainer = current;
    talos_rt_status sourcePop = talos_rt_v1_gc_root_pop(lane, &sourceRoot);
    return status == TALOS_RT_OK ? sourcePop : status;
  }
  if (status == TALOS_RT_OK &&
      snapshot.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY) {
    status = cloneAssocContainer(lane, container, snapshot, outContainer);
    talos_rt_status sourcePop = talos_rt_v1_gc_root_pop(lane, &sourceRoot);
    return status == TALOS_RT_OK ? sourcePop : status;
  }
  uint64_t stride = status == TALOS_RT_OK ? elementStride(snapshot.element) : 0;
  ValueRootEnvironment roots{talos_rt_managed_lane_context(lane), values.data(),
                             snapshot.size, stride, snapshot.element};
  ManagedRootProvider provider{};
  bool providerPushed = false;
  if (status == TALOS_RT_OK && snapshot.element->trace) {
    status = talos_rt_managed_roots_push(lane, &provider, enumerateValueRoots,
                                         &roots);
    providerPushed = status == TALOS_RT_OK;
  }
  if (status == TALOS_RT_OK && snapshot.element->trace) {
    for (uint64_t index = 0; index != snapshot.size && status == TALOS_RT_OK;
         ++index)
      status = talos_rt_clone_traced_containers(
          lane, values.data() + index * stride, snapshot.element->trace);
  }
  talos_rt_object_v1 *result = nullptr;
  if (status == TALOS_RT_OK)
    status = initializeContainer<true>(lane, snapshot.kind, snapshot.element,
                                       snapshot.size, snapshot.bound, &result,
                                       false,
                                       snapshot.size ? values.data() : nullptr);
  if (status == TALOS_RT_OK && snapshot.size != 0 &&
      holdsContainers(snapshot.element->trace)) {
    talos_rt_context *context = talos_rt_managed_lane_context(lane);
    for (uint64_t index = 0; index != snapshot.size; ++index)
      setTracedContainerParents(context, values.data() + index * stride,
                                snapshot.element->trace, result);
  }
  if (status == TALOS_RT_OK && snapshot.boxTypeID)
    status = talos_rt_v1_box_bind_type(talos_rt_managed_lane_context(lane),
                                       result, snapshot.boxTypeID);
  if (providerPushed) {
    talos_rt_status popStatus = talos_rt_managed_roots_pop(lane, &provider);
    if (status == TALOS_RT_OK)
      status = popStatus;
  }
  talos_rt_status sourcePop = talos_rt_v1_gc_root_pop(lane, &sourceRoot);
  if (status == TALOS_RT_OK) {
    *outContainer = result;
    return sourcePop;
  }
  return status;
}

} // namespace

talos_rt_status
talos_rt_clone_traced_containers(talos_rt_gc_lane_v1 *lane, uint8_t *image,
                                 const talos_rt_trace_layout_v1 *layout) {
  if (!layout)
    return TALOS_RT_OK;
  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  for (uint64_t index = 0; index != layout->entry_count; ++index) {
    const talos_rt_trace_entry_v1 &entry = layout->entries[index];
    for (uint64_t item = 0; item != entry.count; ++item) {
      uint8_t *address = image + entry.offset + item * entry.stride;
      if (entry.kind == TALOS_RT_TRACE_EMBEDDED) {
        if (talos_rt_status status = talos_rt_clone_traced_containers(
                lane, address, entry.child_layout);
            status != TALOS_RT_OK)
          return status;
        continue;
      }
      auto *word = reinterpret_cast<talos_rt_managed_word_v1 *>(address);
      talos_rt_managed_slot_kind_v1 kind = entry.slot_kind;
      bool candidate = (kind & TALOS_RT_MANAGED_SLOT_CANDIDATE) != 0 &&
                       (kind & TALOS_RT_MANAGED_ROOT_KIND_CONTAINER) != 0;
      if (entry.kind != TALOS_RT_TRACE_STRONG || *word == 0 ||
          (kind != TALOS_RT_MANAGED_SLOT_CONTAINER && !candidate) ||
          (candidate &&
           talos_rt_v1_gc_candidate_root(
               context, *word, TALOS_RT_MANAGED_ROOT_KIND_CONTAINER) == 0))
        continue;
      talos_rt_object_v1 *source = talos_rt_object_from_managed_word(*word);
      if (talos_rt_managed_object_kind(source) != TALOS_RT_MANAGED_CONTAINER)
        continue;
      talos_rt_object_v1 *clone = nullptr;
      if (talos_rt_status status = cloneContainerImpl(lane, source, &clone);
          status != TALOS_RT_OK)
        return status;
      *word = talos_rt_managed_word_from_object(clone);
    }
  }
  return TALOS_RT_OK;
}

// Characters run from the left bound to the right bound, which an associative
// array does not have.
static bool isByteSequence(const ContainerHeader &header) {
  const talos_rt_element_type_v1 *element = header.element;
  return header.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY && element &&
         (element->kind == TALOS_RT_ELEMENT_BITS ||
          element->kind == TALOS_RT_ELEMENT_LOGIC) &&
         element->bit_width == 8;
}

bool talos_rt_container_holds_bytes(talos_rt_object_v1 *container) {
  ContainerHeader snapshot;
  return !container || (snapshotHeader(container, snapshot) == TALOS_RT_OK &&
                        isByteSequence(snapshot));
}

template <bool PreserveNulls>
static talos_rt_status byteContainerText(talos_rt_object_v1 *container,
                                         std::string &output) {
  if (!container)
    return TALOS_RT_OK;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(container, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  if (!isByteSequence(snapshot))
    return TALOS_RT_ARGUMENT_MISMATCH;
  const talos_rt_element_type_v1 *element = snapshot.element;
  if (element->value_size != 1)
    return TALOS_RT_INVALID_DESIGN;
  bool fourState = element->flags & TALOS_RT_ELEMENT_FOUR_STATE;
  TALOS_RT_TRY {
    output.reserve(output.size() + static_cast<size_t>(snapshot.size));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  for (uint64_t index = 0; index != snapshot.size; ++index) {
    uint8_t value = 0;
    uint8_t unknown = 0;
    status = talos_rt_v1_container_read(container, static_cast<int64_t>(index),
                                        &value, fourState ? &unknown : nullptr);
    if (status != TALOS_RT_OK)
      return status;
    uint8_t character = value & static_cast<uint8_t>(~unknown);
    if (PreserveNulls || character != 0)
      output.push_back(static_cast<char>(character));
  }
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_container_byte_text(talos_rt_object_v1 *container,
                                             std::string &output) {
  return byteContainerText<false>(container, output);
}

extern "C" talos_rt_status talos_rt_v1_string_scan_source_container(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *container,
    talos_rt_string_v1 *outString) {
  std::string input;
  talos_rt_status status = byteContainerText<true>(container, input);
  if (status != TALOS_RT_OK)
    return status;
  return createString(lane, input.data(), input.size(), outString);
}

void talos_rt_append_string_literal(std::string &output,
                                    std::string_view text) {
  output.push_back('"');
  for (unsigned char character : text) {
    switch (character) {
    case '\\':
      output += "\\\\";
      break;
    case '"':
      output += "\\\"";
      break;
    case '\n':
      output += "\\n";
      break;
    case '\t':
      output += "\\t";
      break;
    default:
      if (character >= 0x20 && character < 0x7f)
        output.push_back(static_cast<char>(character));
      else {
        static constexpr char digits[] = "0123456789abcdef";
        output += "\\x";
        output.push_back(digits[character >> 4]);
        output.push_back(digits[character & 15]);
      }
    }
  }
  output.push_back('"');
}

talos_rt_status talos_rt_container_pattern(talos_rt_object_v1 *container,
                                           bool signedElements,
                                           std::string &output) {
  if (!container) {
    output += "'{}";
    return TALOS_RT_OK;
  }
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(container, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  if (!snapshot.element ||
      snapshot.element->value_size > std::numeric_limits<size_t>::max())
    return TALOS_RT_INVALID_DESIGN;

  std::shared_ptr<const std::vector<uint64_t>> aggregatePattern;
  if (snapshot.element->kind == TALOS_RT_ELEMENT_AGGREGATE) {
    talos_rt_context *context = talos_rt_managed_object_context(container);
    if (!context)
      return TALOS_RT_INVALID_HANDLE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto found =
        context->managedOwnedElementTypes.find(snapshot.element->type_id);
    if (found != context->managedOwnedElementTypes.end())
      aggregatePattern = found->second->pattern;
  }

  size_t valueSize = static_cast<size_t>(snapshot.element->value_size);
  std::vector<uint8_t> value;
  std::vector<uint8_t> unknown;
  // Integral elements are rendered from word-aligned planes, reused across
  // the walk rather than reallocated for every element.
  std::vector<uint64_t> valueWords;
  std::vector<uint64_t> unknownWords;
  TALOS_RT_TRY {
    value.resize(valueSize);
    if (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
      unknown.resize(valueSize);
    valueWords.resize((valueSize + 7) / 8);
    unknownWords.resize(unknown.empty() ? 0 : valueWords.size());
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  auto appendString = [&](talos_rt_string_v1 string) {
    char inlineBytes[8];
    const char *bytes = nullptr;
    uint64_t size = 0;
    talos_rt_status stringStatus =
        talos_rt_v1_string_view(string, inlineBytes, &bytes, &size);
    if (stringStatus != TALOS_RT_OK ||
        size > std::numeric_limits<size_t>::max())
      return stringStatus == TALOS_RT_OK ? TALOS_RT_OUT_OF_RESOURCES
                                         : stringStatus;
    talos_rt_append_string_literal(
        output, std::string_view(bytes, static_cast<size_t>(size)));
    return TALOS_RT_OK;
  };

  // Appends one value: an element, or a leaf of an element that is a fixed
  // array.
  auto appendValue = [&](uint32_t kind, uint32_t flags, uint64_t bitWidth,
                         size_t size, const uint8_t *data,
                         const uint8_t *unknownData) -> talos_rt_status {
    switch (kind) {
    case TALOS_RT_ELEMENT_BITS:
    case TALOS_RT_ELEMENT_LOGIC:
      // An element reads the same as any other singular value in a pattern.
      std::fill(valueWords.begin(), valueWords.end(), 0);
      std::fill(unknownWords.begin(), unknownWords.end(), 0);
      std::memcpy(valueWords.data(), data, size);
      if (unknownData)
        std::memcpy(unknownWords.data(), unknownData, size);
      output += talos_rt_pattern_integer_text(
          bitWidth, signedElements || (flags & TALOS_RT_ELEMENT_SIGNED) != 0,
          valueWords.data(),
          unknownWords.empty() ? nullptr : unknownWords.data());
      return TALOS_RT_OK;
    case TALOS_RT_ELEMENT_REAL: {
      double real = 0.0;
      if (size == sizeof(double))
        std::memcpy(&real, data, sizeof(real));
      else if (size == sizeof(float)) {
        float shortReal = 0.0f;
        std::memcpy(&shortReal, data, sizeof(shortReal));
        real = shortReal;
      } else {
        return TALOS_RT_INVALID_DESIGN;
      }
      output += talos_rt_pattern_real_text(real);
      return TALOS_RT_OK;
    }
    case TALOS_RT_ELEMENT_STRING: {
      talos_rt_string_v1 string = 0;
      if (size != sizeof(string))
        return TALOS_RT_INVALID_DESIGN;
      std::memcpy(&string, data, sizeof(string));
      return appendString(string);
    }
    case TALOS_RT_ELEMENT_CLASS_HANDLE: {
      talos_rt_managed_word_v1 word = 0;
      if (size != sizeof(word))
        return TALOS_RT_INVALID_DESIGN;
      std::memcpy(&word, data, sizeof(word));
      talos_rt_object_v1 *object = talos_rt_object_from_managed_word(word);
      if (word != talos_rt_managed_word_from_object(object))
        return TALOS_RT_INVALID_HANDLE;
      output += object ? "<object>" : "null";
      return TALOS_RT_OK;
    }
    case TALOS_RT_ELEMENT_CONTAINER_HANDLE: {
      talos_rt_managed_word_v1 word = 0;
      if (size != sizeof(word))
        return TALOS_RT_INVALID_DESIGN;
      std::memcpy(&word, data, sizeof(word));
      talos_rt_object_v1 *nested = talos_rt_object_from_managed_word(word);
      if (word != talos_rt_managed_word_from_object(nested))
        return TALOS_RT_INVALID_HANDLE;
      return talos_rt_container_pattern(nested, signedElements, output);
    }
    case TALOS_RT_ELEMENT_EVENT: {
      uint64_t event = UINT64_MAX;
      if (size != sizeof(event))
        return TALOS_RT_INVALID_DESIGN;
      std::memcpy(&event, data, sizeof(event));
      if (event == UINT64_MAX)
        output += "null";
      else {
        output += "<event:";
        output += std::to_string(event);
        output.push_back('>');
      }
      return TALOS_RT_OK;
    }
    default:
      return TALOS_RT_INVALID_DESIGN;
    }
  };

  auto appendFixedArrayPattern = [&]() -> talos_rt_status {
    if (!aggregatePattern)
      return TALOS_RT_INVALID_DESIGN;
    const std::vector<uint64_t> &plan = *aggregatePattern;
    uint64_t dimensionCount = plan[1];
    uint64_t leafFlags = plan[3];
    size_t leafSize = static_cast<size_t>(plan[4]);
    uint64_t leafWidth = plan[5];
    struct Frame {
      uint64_t dimension;
      uint64_t index;
      uint64_t base;
      bool opened;
    };
    std::vector<Frame> stack;
    TALOS_RT_TRY {
      stack.reserve(static_cast<size_t>(dimensionCount));
      stack.push_back({0, 0, 0, false});
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    while (!stack.empty()) {
      Frame &frame = stack.back();
      uint64_t record =
          TALOS_RT_CONTAINER_PATTERN_PLAN_HEADER_WORDS + frame.dimension * 2;
      uint64_t extent = plan[record];
      uint64_t stride = plan[record + 1];
      if (!frame.opened) {
        output += "'{";
        frame.opened = true;
      }
      if (frame.index == extent) {
        output.push_back('}');
        stack.pop_back();
        continue;
      }
      if (frame.index != 0)
        output += ", ";
      uint64_t offset = frame.base + frame.index * stride;
      ++frame.index;
      if (frame.dimension + 1 != dimensionCount) {
        uint64_t childDimension = frame.dimension + 1;
        TALOS_RT_TRY { stack.push_back({childDimension, 0, offset, false}); }
        TALOS_RT_CATCH(const std::bad_alloc &) {
          return TALOS_RT_OUT_OF_MEMORY;
        }
        continue;
      }
      talos_rt_status leafStatus = appendValue(
          static_cast<uint32_t>(plan[2]), static_cast<uint32_t>(leafFlags),
          leafWidth, leafSize, value.data() + offset,
          (leafFlags & TALOS_RT_ELEMENT_FOUR_STATE) != 0
              ? unknown.data() + offset
              : nullptr);
      if (leafStatus != TALOS_RT_OK)
        return leafStatus;
    }
    return TALOS_RT_OK;
  };

  bool associative = snapshot.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY;
  std::vector<uint64_t> associativeOrder;
  if (associative && snapshot.size != 0) {
    TALOS_RT_TRY {
      associativeOrder.reserve(static_cast<size_t>(snapshot.size));
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    uint64_t stride = assocSlotStride(snapshot.element);
    std::vector<std::vector<uint8_t>> elementKeys;
    if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
      TALOS_RT_TRY {
        elementKeys.resize(static_cast<size_t>(snapshot.capacity));
      }
      TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    }
    status = accessBuffer(snapshot.buffer, [&](uint8_t *data, uint64_t size) {
      if (size < snapshot.capacity * stride)
        return TALOS_RT_INVALID_HANDLE;
      for (uint64_t index = 0; index != snapshot.capacity; ++index) {
        auto *slot = reinterpret_cast<AssocSlot *>(data + index * stride);
        if (slot->hash == emptyAssocHash)
          continue;
        associativeOrder.push_back(index);
        if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
          talos_rt_status keyStatus =
              serializeAssocKeyBox(snapshot, slot->object,
                                   elementKeys[static_cast<size_t>(index)], 0);
          if (keyStatus != TALOS_RT_OK)
            return keyStatus;
        }
      }
      if (associativeOrder.size() != snapshot.size)
        return TALOS_RT_INVALID_HANDLE;
      std::sort(
          associativeOrder.begin(), associativeOrder.end(),
          [&](uint64_t leftIndex, uint64_t rightIndex) {
            auto *left =
                reinterpret_cast<AssocSlot *>(data + leftIndex * stride);
            auto *right =
                reinterpret_cast<AssocSlot *>(data + rightIndex * stride);
            if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_STRING) {
              StringView leftView;
              StringView rightView;
              if (readString(left->string, leftView) != TALOS_RT_OK ||
                  readString(right->string, rightView) != TALOS_RT_OK)
                return leftIndex < rightIndex;
              return compareViews(leftView, rightView, false) < 0;
            }
            if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_CLASS)
              return left->integral < right->integral;
            if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT)
              return compareAssocKeyBytes(
                         elementKeys[static_cast<size_t>(leftIndex)],
                         elementKeys[static_cast<size_t>(rightIndex)]) < 0;
            if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD) {
              NormalizedAssocKey leftKey;
              NormalizedAssocKey rightKey;
              talos_rt_context *context =
                  talos_rt_managed_object_context(left->object);
              if (normalizeWildcardAssocObject(context, left->object,
                                               leftKey) != TALOS_RT_OK ||
                  normalizeWildcardAssocObject(context, right->object,
                                               rightKey) != TALOS_RT_OK)
                return leftIndex < rightIndex;
              return compareWildcardAssocKeys(leftKey.wideIntegral,
                                              rightKey.wideIntegral) < 0;
            }
            if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_SIGNED &&
                snapshot.keyWidth <= 64)
              return signedAssocValue(left->integral, snapshot.keyWidth) <
                     signedAssocValue(right->integral, snapshot.keyWidth);
            if (snapshot.keyWidth <= 64)
              return left->integral < right->integral;
            StringView leftView;
            StringView rightView;
            if (readIntegralSlot(snapshot, *left, leftView) != TALOS_RT_OK ||
                readIntegralSlot(snapshot, *right, rightView) != TALOS_RT_OK)
              return leftIndex < rightIndex;
            return compareIntegralBytes(
                       reinterpret_cast<const uint8_t *>(leftView.bytes),
                       reinterpret_cast<const uint8_t *>(rightView.bytes),
                       static_cast<size_t>(leftView.size), snapshot.keyWidth,
                       snapshot.keyKind == TALOS_RT_ASSOC_KEY_SIGNED) < 0;
          });
      return TALOS_RT_OK;
    });
    if (status != TALOS_RT_OK)
      return status;
  }

  output += "'{";
  for (uint64_t index = 0; index != snapshot.size; ++index) {
    if (index)
      output += ", ";
    if (associative) {
      uint64_t stride = assocSlotStride(snapshot.element);
      status = accessBuffer(snapshot.buffer, [&](uint8_t *data, uint64_t size) {
        uint64_t slotIndex = associativeOrder[static_cast<size_t>(index)];
        if (slotIndex >= snapshot.capacity || size < snapshot.capacity * stride)
          return TALOS_RT_INVALID_HANDLE;
        auto *slot = reinterpret_cast<AssocSlot *>(data + slotIndex * stride);
        if (slot->hash == emptyAssocHash)
          return TALOS_RT_INVALID_HANDLE;
        if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_STRING) {
          talos_rt_status keyStatus = appendString(slot->string);
          if (keyStatus != TALOS_RT_OK)
            return keyStatus;
        } else if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_CLASS) {
          // IEEE 1800-2023 7.8.3, 21.2.1.6: an index can be null.
          output +=
              slot->integral == 0 ? "null" : std::to_string(slot->integral);
        } else if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
          // A stored element key is a one-element array; print its element.
          std::string key;
          talos_rt_status keyStatus =
              talos_rt_container_pattern(slot->object, false, key);
          if (keyStatus != TALOS_RT_OK)
            return keyStatus;
          if (key.size() < 3 || key.compare(0, 2, "'{") != 0 ||
              key.back() != '}')
            return TALOS_RT_INVALID_HANDLE;
          output.append(key, 2, key.size() - 3);
        } else if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD) {
          NormalizedAssocKey key;
          talos_rt_status keyStatus = normalizeWildcardAssocObject(
              talos_rt_managed_object_context(slot->object), slot->object, key);
          if (keyStatus != TALOS_RT_OK || key.wideIntegral.size() < 24)
            return keyStatus == TALOS_RT_OK ? TALOS_RT_INVALID_HANDLE
                                            : keyStatus;
          uint64_t bitWidth = 0;
          std::memcpy(&bitWidth, key.wideIntegral.data() + 8, sizeof(bitWidth));
          output += integralBytesToDecimal(key.wideIntegral.data() + 24,
                                           key.wideIntegral.size() - 24,
                                           bitWidth, false);
        } else if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_SIGNED &&
                   snapshot.keyWidth <= 64) {
          output += std::to_string(
              signedAssocValue(slot->integral, snapshot.keyWidth));
        } else if (snapshot.keyWidth <= 64) {
          output += std::to_string(slot->integral);
        } else {
          StringView keyView;
          talos_rt_status keyStatus =
              readIntegralSlot(snapshot, *slot, keyView);
          if (keyStatus != TALOS_RT_OK)
            return keyStatus;
          output += integralBytesToDecimal(
              reinterpret_cast<const uint8_t *>(keyView.bytes),
              static_cast<size_t>(keyView.size), snapshot.keyWidth,
              snapshot.keyKind == TALOS_RT_ASSOC_KEY_SIGNED);
        }
        output.push_back(':');
        uint8_t *stored =
            data + slotIndex * stride + assocValueOffset(snapshot.element);
        std::memcpy(value.data(), stored, valueSize);
        if (!unknown.empty())
          std::memcpy(unknown.data(), stored + valueSize, valueSize);
        return TALOS_RT_OK;
      });
    } else {
      status = talos_rt_v1_container_read(
          container, static_cast<int64_t>(index), value.data(),
          unknown.empty() ? nullptr : unknown.data());
    }
    if (status != TALOS_RT_OK)
      return status;
    if (snapshot.element->kind != TALOS_RT_ELEMENT_AGGREGATE) {
      // A mailbox or semaphore is a class (IEEE 1800-2023 15.3, 15.4), whose
      // null handle is no empty container.
      const talos_rt_trace_layout_v1 *trace = snapshot.element->trace;
      bool builtinClass =
          snapshot.element->kind == TALOS_RT_ELEMENT_CONTAINER_HANDLE &&
          trace && trace->entry_count == 1 &&
          (trace->entries[0].slot_kind == TALOS_RT_MANAGED_SLOT_MAILBOX ||
           trace->entries[0].slot_kind == TALOS_RT_MANAGED_SLOT_SEMAPHORE);
      status = appendValue(
          builtinClass ? TALOS_RT_ELEMENT_CLASS_HANDLE : snapshot.element->kind,
          snapshot.element->flags, snapshot.element->bit_width, valueSize,
          value.data(), unknown.empty() ? nullptr : unknown.data());
      if (status != TALOS_RT_OK)
        return status;
    } else if (aggregatePattern) {
      status = appendFixedArrayPattern();
      if (status != TALOS_RT_OK)
        return status;
    } else {
      output += "'h";
      for (size_t position = value.size(); position != 0; --position) {
        static constexpr char digits[] = "0123456789abcdef";
        uint8_t byte = value[position - 1];
        output.push_back(digits[byte >> 4]);
        output.push_back(digits[byte & 15]);
      }
    }
  }
  output.push_back('}');
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_dynamic_array_create(talos_rt_gc_lane_v1 *lane,
                                 const talos_rt_element_type_v1 *elementType,
                                 uint64_t size, talos_rt_object_v1 **outArray) {
  return initializeContainer(lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY,
                             elementType, size, 0, outArray);
}

extern "C" talos_rt_status
talos_rt_v1_queue_create(talos_rt_gc_lane_v1 *lane,
                         const talos_rt_element_type_v1 *elementType,
                         uint64_t bound, talos_rt_object_v1 **outQueue) {
  return initializeContainer(lane, TALOS_RT_CONTAINER_QUEUE, elementType, 0,
                             bound, outQueue);
}

extern "C" talos_rt_status
talos_rt_v1_container_create_like(talos_rt_gc_lane_v1 *lane,
                                  talos_rt_object_v1 *preferred,
                                  talos_rt_object_v1 *fallback, uint64_t size,
                                  talos_rt_object_v1 **outContainer) {
  if (!lane || !outContainer)
    return TALOS_RT_INVALID_ARGUMENT;
  *outContainer = nullptr;
  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  if ((preferred && talos_rt_managed_object_context(preferred) != context) ||
      (fallback && talos_rt_managed_object_context(fallback) != context))
    return TALOS_RT_INVALID_HANDLE;

  ContainerHeader selected{};
  bool haveSelected = false;
  for (talos_rt_object_v1 *source : {preferred, fallback}) {
    if (!source)
      continue;
    ContainerHeader current{};
    talos_rt_status status = snapshotHeader(source, current);
    if (status != TALOS_RT_OK)
      return status;
    if (!haveSelected) {
      selected = current;
      haveSelected = true;
      continue;
    }
    if (current.kind != selected.kind ||
        current.element->type_id != selected.element->type_id ||
        current.bound != selected.bound)
      return TALOS_RT_INVALID_ARGUMENT;
  }
  if (!haveSelected)
    return TALOS_RT_OK;
  return initializeContainer(lane, selected.kind, selected.element, size,
                             selected.bound, outContainer);
}

static uint64_t readContainerPatternWord(const uint8_t *bytes,
                                         uint64_t wordIndex) {
  uint64_t value = 0;
  for (uint64_t byte = 0; byte != sizeof(uint64_t); ++byte)
    value |= uint64_t{bytes[wordIndex * sizeof(uint64_t) + byte]} << (byte * 8);
  return value;
}

static bool validateContainerPatternPlan(uint32_t elementKind,
                                         uint32_t elementFlags,
                                         uint64_t valueSize,
                                         const uint8_t *bytes,
                                         uint64_t byteCount) {
  if (byteCount == 0)
    return bytes == nullptr;
  if (!bytes || byteCount % sizeof(uint64_t) != 0)
    return false;
  uint64_t wordCount = byteCount / sizeof(uint64_t);
  uint64_t dimensionCount = wordCount > 1
                                ? readContainerPatternWord(bytes, 1)
                                : std::numeric_limits<uint64_t>::max();
  if (elementKind != TALOS_RT_ELEMENT_AGGREGATE ||
      wordCount < TALOS_RT_CONTAINER_PATTERN_PLAN_HEADER_WORDS ||
      readContainerPatternWord(bytes, 0) !=
          TALOS_RT_CONTAINER_PATTERN_PLAN_VERSION ||
      dimensionCount == 0 ||
      dimensionCount >
          (UINT64_MAX - TALOS_RT_CONTAINER_PATTERN_PLAN_HEADER_WORDS) / 2 ||
      wordCount !=
          TALOS_RT_CONTAINER_PATTERN_PLAN_HEADER_WORDS + dimensionCount * 2)
    return false;
  uint64_t leafKind = readContainerPatternWord(bytes, 2);
  uint64_t leafFlags = readContainerPatternWord(bytes, 3);
  uint64_t leafSize = readContainerPatternWord(bytes, 4);
  uint64_t leafWidth = readContainerPatternWord(bytes, 5);
  switch (leafKind) {
  case TALOS_RT_ELEMENT_BITS:
  case TALOS_RT_ELEMENT_LOGIC:
    if ((leafFlags &
         ~(TALOS_RT_ELEMENT_FOUR_STATE | TALOS_RT_ELEMENT_SIGNED)) != 0 ||
        leafSize == 0 || leafWidth == 0 || leafSize > UINT64_MAX / 8 ||
        leafWidth > leafSize * 8 ||
        ((leafKind == TALOS_RT_ELEMENT_LOGIC) !=
         ((leafFlags & TALOS_RT_ELEMENT_FOUR_STATE) != 0)) ||
        (((leafFlags & TALOS_RT_ELEMENT_FOUR_STATE) != 0) !=
         ((elementFlags & TALOS_RT_ELEMENT_FOUR_STATE) != 0)))
      return false;
    break;
  case TALOS_RT_ELEMENT_REAL:
    if (leafFlags != 0 ||
        (leafSize != sizeof(float) && leafSize != sizeof(double)))
      return false;
    break;
  case TALOS_RT_ELEMENT_STRING:
  case TALOS_RT_ELEMENT_CLASS_HANDLE:
  case TALOS_RT_ELEMENT_CONTAINER_HANDLE:
  case TALOS_RT_ELEMENT_EVENT:
    if (leafFlags != 0 || leafSize != sizeof(uint64_t))
      return false;
    break;
  default:
    return false;
  }
  uint64_t span = leafSize;
  for (uint64_t dimension = dimensionCount; dimension != 0; --dimension) {
    uint64_t index =
        TALOS_RT_CONTAINER_PATTERN_PLAN_HEADER_WORDS + (dimension - 1) * 2;
    uint64_t extent = readContainerPatternWord(bytes, index);
    uint64_t stride = readContainerPatternWord(bytes, index + 1);
    if (extent == 0 || stride == 0 || span > stride ||
        extent - 1 > (UINT64_MAX - span) / stride)
      return false;
    span += (extent - 1) * stride;
  }
  return span <= valueSize;
}

// The managed slot kind of an element that is itself a handle, or 0. A
// container handle traced as one mailbox or semaphore slot is that builtin's
// handle and keeps its trace slot instead.
static uint32_t
elementHandleSlotKind(uint32_t elementKind,
                      const talos_rt_element_trace_slot_v1 *traceSlots,
                      uint64_t traceSlotCount) {
  bool builtinHandle = elementKind == TALOS_RT_ELEMENT_CONTAINER_HANDLE &&
                       traceSlotCount == 1 && traceSlots[0].offset == 0 &&
                       traceSlots[0].reserved == 0 &&
                       (traceSlots[0].kind == TALOS_RT_MANAGED_SLOT_MAILBOX ||
                        traceSlots[0].kind == TALOS_RT_MANAGED_SLOT_SEMAPHORE);
  if (builtinHandle)
    return 0;
  if (elementKind == TALOS_RT_ELEMENT_CLASS_HANDLE)
    return TALOS_RT_MANAGED_SLOT_CLASS;
  if (elementKind == TALOS_RT_ELEMENT_STRING)
    return TALOS_RT_MANAGED_SLOT_STRING;
  if (elementKind == TALOS_RT_ELEMENT_CONTAINER_HANDLE)
    return TALOS_RT_MANAGED_SLOT_CONTAINER;
  return 0;
}

static std::shared_ptr<const std::vector<uint64_t>>
decodePattern(const uint8_t *bytes, uint64_t byteCount) {
  auto decoded =
      std::make_shared<std::vector<uint64_t>>(byteCount / sizeof(uint64_t));
  for (uint64_t word = 0; word != decoded->size(); ++word)
    (*decoded)[word] = readContainerPatternWord(bytes, word);
  return decoded;
}

/// Whether `owned` has the pattern plan `bytes`.
static bool samePattern(const OwnedElementTypeDescriptor &owned,
                        const uint8_t *bytes, uint64_t byteCount) {
  uint64_t wordCount = byteCount / sizeof(uint64_t);
  if (!owned.pattern || owned.pattern->size() != wordCount)
    return false;
  for (uint64_t word = 0; word != wordCount; ++word)
    if ((*owned.pattern)[word] != readContainerPatternWord(bytes, word))
      return false;
  return true;
}

// Whether an interned descriptor is exactly the one this request would build:
// the same scalar fields, the same flattened trace entries and, when the
// request carries a pattern plan, the same one. Such a request is valid
// because that descriptor was validated when it was interned.
static bool internedElementMatches(
    const OwnedElementTypeDescriptor &owned, uint32_t elementKind,
    uint32_t elementFlags, uint64_t valueSize, uint64_t alignment,
    uint64_t bitWidth, const talos_rt_element_trace_slot_v1 *traceSlots,
    uint64_t traceSlotCount, const uint8_t *patternBytes,
    uint64_t patternByteCount) {
  const talos_rt_element_type_v1 &element = owned.descriptor;
  if (element.kind != elementKind || element.flags != elementFlags ||
      element.value_size != valueSize || element.alignment != alignment ||
      element.bit_width != bitWidth)
    return false;
  uint32_t slotKind =
      elementHandleSlotKind(elementKind, traceSlots, traceSlotCount);
  uint64_t entryCount = traceSlotCount + (slotKind != 0);
  if (entryCount == 0) {
    if (element.trace)
      return false;
  } else {
    if (element.trace != &owned.trace || owned.entries.size() != entryCount)
      return false;
    auto matches = [](const talos_rt_trace_entry_v1 &entry, uint64_t offset,
                      uint32_t kind) {
      return entry.offset == offset && entry.stride == 0 && entry.count == 1 &&
             entry.kind == TALOS_RT_TRACE_STRONG && entry.slot_kind == kind &&
             !entry.child_layout;
    };
    size_t next = 0;
    if (slotKind && !matches(owned.entries[next++], 0, slotKind))
      return false;
    for (uint64_t index = 0; index != traceSlotCount; ++index) {
      talos_rt_element_trace_slot_v1 slot{};
      std::memcpy(&slot, traceSlots + index, sizeof(slot));
      if (slot.reserved != 0 ||
          !matches(owned.entries[next++], slot.offset, slot.kind))
        return false;
    }
  }
  return patternByteCount == 0 ||
         samePattern(owned, patternBytes, patternByteCount);
}

extern "C" talos_rt_status talos_rt_v1_element_type_attach_pattern(
    talos_rt_gc_lane_v1 *lane, uint64_t typeID, const uint8_t *patternBytes,
    uint64_t patternByteCount) {
  if (!lane || !patternBytes || patternByteCount == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto found = context->managedOwnedElementTypes.find(typeID);
    if (found == context->managedOwnedElementTypes.end())
      return TALOS_RT_INVALID_DESIGN;
    OwnedElementTypeDescriptor &owned = *found->second;
    if (owned.pattern)
      return samePattern(owned, patternBytes, patternByteCount)
                 ? TALOS_RT_OK
                 : TALOS_RT_INVALID_DESIGN;
    if (!validateContainerPatternPlan(
            owned.descriptor.kind, owned.descriptor.flags,
            owned.descriptor.value_size, patternBytes, patternByteCount))
      return TALOS_RT_INVALID_ARGUMENT;
    owned.pattern = decodePattern(patternBytes, patternByteCount);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

static talos_rt_status internElementType(
    talos_rt_gc_lane_v1 *lane, uint64_t typeID, uint32_t elementKind,
    uint32_t elementFlags, uint64_t valueSize, uint64_t alignment,
    uint64_t bitWidth, const talos_rt_element_trace_slot_v1 *traceSlots,
    uint64_t traceSlotCount, const uint8_t *patternBytes,
    uint64_t patternByteCount, const talos_rt_element_type_v1 **outElement) {
  if (!lane || !outElement || typeID == 0 ||
      (traceSlotCount != 0 && !traceSlots) ||
      !validateContainerPatternPlan(elementKind, elementFlags, valueSize,
                                    patternBytes, patternByteCount) ||
      traceSlotCount >
          std::numeric_limits<size_t>::max() - (elementKind != 0 ? 1 : 0))
    return TALOS_RT_INVALID_ARGUMENT;
  *outElement = nullptr;

  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  {
    // A context-owned descriptor is immutable after registration, including
    // its default image. Reuse it for a request it matches exactly. A
    // conflicting or externally owned ID takes normal validation.
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto found = context->managedOwnedElementTypes.find(typeID);
    if (found != context->managedOwnedElementTypes.end() &&
        internedElementMatches(*found->second, elementKind, elementFlags,
                               valueSize, alignment, bitWidth, traceSlots,
                               traceSlotCount, patternBytes,
                               patternByteCount)) {
      *outElement = &found->second->descriptor;
      return TALOS_RT_OK;
    }
  }
  std::unique_ptr<OwnedElementTypeDescriptor> owned;
  TALOS_RT_TRY { owned = std::make_unique<OwnedElementTypeDescriptor>(); }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  owned->descriptor = {TALOS_RT_VERSION,
                       static_cast<talos_rt_element_kind_v1>(elementKind),
                       typeID,
                       elementFlags,
                       0,
                       valueSize,
                       alignment,
                       bitWidth,
                       nullptr,
                       nullptr,
                       nullptr};
  TALOS_RT_TRY {
    if (elementKind == TALOS_RT_ELEMENT_REAL) {
      owned->reals = std::make_shared<const std::vector<talos_rt_real_span_v1>>(
          1,
          talos_rt_real_span_v1{
              0, 0, 1,
              static_cast<uint16_t>(bitWidth ? bitWidth : valueSize * 8), 0});
    } else {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      if (auto declared = context->elementReals.find(typeID);
          declared != context->elementReals.end())
        owned->reals = declared->second;
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  if (owned->reals) {
    owned->descriptor.real_spans = owned->reals->data();
    owned->descriptor.real_span_count =
        static_cast<uint32_t>(owned->reals->size());
  }
  uint32_t slotKind =
      elementHandleSlotKind(elementKind, traceSlots, traceSlotCount);
  bool builtinHandle =
      elementKind == TALOS_RT_ELEMENT_CONTAINER_HANDLE && !slotKind;
  if (slotKind && traceSlotCount != 0)
    return TALOS_RT_INVALID_ARGUMENT;
  if (elementKind != TALOS_RT_ELEMENT_AGGREGATE && traceSlotCount != 0 &&
      !builtinHandle)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    owned->entries.reserve(
        static_cast<size_t>(traceSlotCount + (slotKind != 0)));
    if (slotKind)
      owned->entries.push_back(
          {0, 0, 1, TALOS_RT_TRACE_STRONG, slotKind, nullptr});
    for (uint64_t index = 0; index != traceSlotCount; ++index) {
      talos_rt_element_trace_slot_v1 slot{};
      std::memcpy(&slot, traceSlots + index, sizeof(slot));
      // The descriptor validator below is the authority for exact and
      // candidate slot kinds. Keep this local check limited to the flattened
      // trace representation and ordering so the two validators cannot drift.
      if (slot.reserved != 0 || slot.offset > valueSize ||
          sizeof(talos_rt_managed_word_v1) > valueSize - slot.offset ||
          slot.offset % alignof(talos_rt_managed_word_v1) != 0 ||
          (!owned->entries.empty() &&
           slot.offset <= owned->entries.back().offset))
        return TALOS_RT_INVALID_ARGUMENT;
      owned->entries.push_back(
          {slot.offset, 0, 1, TALOS_RT_TRACE_STRONG, slot.kind, nullptr});
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  if (!owned->entries.empty()) {
    owned->trace = {
        TALOS_RT_VERSION,     0, valueSize, alignment, owned->entries.data(),
        owned->entries.size()};
    owned->descriptor.trace = &owned->trace;
  }
  if (talos_rt_v1_element_type_validate(&owned->descriptor) != TALOS_RT_OK)
    return TALOS_RT_INVALID_ARGUMENT;

  const talos_rt_element_type_v1 *element = nullptr;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (auto declared = context->elementDefaults.find(typeID);
        declared != context->elementDefaults.end()) {
      const ElementDefault &elementDefault = *declared->second;
      if (elementDefault.image.size() !=
              valueSize *
                  ((elementFlags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1) ||
          (!elementDefault.events.empty() &&
           (valueSize < sizeof(uint64_t) ||
            elementDefault.events.back() > (valueSize - sizeof(uint64_t)) * 8)))
        return TALOS_RT_INVALID_DESIGN;
      owned->elementDefault = declared->second;
      owned->descriptor.default_image = elementDefault.image.data();
    }
    auto found = context->managedElementTypes.find(typeID);
    if (found != context->managedElementTypes.end()) {
      talos_rt_status status =
          talos_rt_v1_element_type_register(context, &owned->descriptor);
      if (status != TALOS_RT_OK)
        return status;
      auto existing = context->managedOwnedElementTypes.find(typeID);
      if (patternByteCount != 0) {
        if (existing == context->managedOwnedElementTypes.end())
          return TALOS_RT_INVALID_DESIGN;
        if (!existing->second->pattern)
          existing->second->pattern =
              decodePattern(patternBytes, patternByteCount);
        else if (!samePattern(*existing->second, patternBytes,
                              patternByteCount))
          return TALOS_RT_INVALID_DESIGN;
      }
      element = found->second;
    } else {
      if (patternByteCount != 0)
        owned->pattern = decodePattern(patternBytes, patternByteCount);
      auto [stored, inserted] = context->managedOwnedElementTypes.try_emplace(
          typeID, std::move(owned));
      if (!inserted)
        return TALOS_RT_INVALID_DESIGN;
      const talos_rt_element_type_v1 *descriptor = &stored->second->descriptor;
      talos_rt_status status =
          talos_rt_v1_element_type_register(context, descriptor);
      if (status != TALOS_RT_OK) {
        context->managedOwnedElementTypes.erase(stored);
        return status;
      }
      element = descriptor;
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  *outElement = element;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_element_type_define_default(
    talos_rt_context *context, uint64_t typeID, const uint8_t *image,
    uint64_t imageSize, const uint64_t *events, uint64_t eventCount) {
  if (!context || typeID == 0 || !image || imageSize == 0 ||
      (eventCount != 0 && !events))
    return TALOS_RT_INVALID_ARGUMENT;
  for (uint64_t index = 1; index < eventCount; ++index)
    if (events[index] <= events[index - 1])
      return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    auto declared = std::make_shared<const ElementDefault>(ElementDefault{
        {image, image + imageSize}, {events, events + eventCount}});
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    // A container interned before its default was declared would already
    // have created elements without it.
    if (context->managedElementTypes.count(typeID))
      return TALOS_RT_INVALID_DESIGN;
    auto [found, inserted] =
        context->elementDefaults.try_emplace(typeID, declared);
    return inserted || *found->second == *declared ? TALOS_RT_OK
                                                   : TALOS_RT_INVALID_DESIGN;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

extern "C" talos_rt_status talos_rt_v1_element_type_define_reals(
    talos_rt_context *context, uint64_t typeID,
    const talos_rt_real_span_v1 *spans, uint32_t spanCount) {
  if (!context || typeID == 0 || !spans || spanCount == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    auto declared = std::make_shared<const std::vector<talos_rt_real_span_v1>>(
        spans, spans + spanCount);
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    // A container interned before would compare its elements by their bytes.
    if (context->managedElementTypes.count(typeID))
      return TALOS_RT_INVALID_DESIGN;
    auto [found, inserted] =
        context->elementReals.try_emplace(typeID, declared);
    return inserted || std::equal(found->second->begin(), found->second->end(),
                                  declared->begin(), declared->end(),
                                  talos_rt_same_real_span)
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_DESIGN;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

extern "C" talos_rt_status talos_rt_v1_element_type_define_string_defaults(
    talos_rt_context *context, uint64_t typeID, const uint64_t *table,
    uint64_t words) {
  if (!context || typeID == 0 || !table || words == 0)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::shared_ptr<const ElementDefault> declared;
    {
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      auto found = context->elementDefaults.find(typeID);
      if (found == context->elementDefaults.end() ||
          context->managedElementTypes.count(typeID))
        return TALOS_RT_INVALID_DESIGN;
      declared = found->second;
    }
    ElementDefault patched = *declared;
    // No process runs yet, so a lane of its own creates the strings. Each is
    // pinned, as the default image that holds it is no root.
    talos_rt_gc_lane_v1 *lane = nullptr;
    talos_rt_status status = talos_rt_v1_gc_lane_create(context, &lane);
    if (status != TALOS_RT_OK)
      return status;
    status = talos_rt_v1_gc_lane_enter(lane);
    if (status == TALOS_RT_OK) {
      std::vector<talos_rt_object_v1 *> created;
      status = createStringsAt(lane, patched.image.data(), patched.image.size(),
                               table, words, &created);
      for (talos_rt_object_v1 *object : created)
        if (status == TALOS_RT_OK)
          status = talos_rt_v1_gc_pin(context, object);
      talos_rt_status left = talos_rt_v1_gc_lane_leave(lane);
      if (status == TALOS_RT_OK)
        status = left;
    }
    talos_rt_status destroyed = talos_rt_v1_gc_lane_destroy(lane);
    if (status == TALOS_RT_OK)
      status = destroyed;
    if (status != TALOS_RT_OK)
      return status;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (context->managedElementTypes.count(typeID))
      return TALOS_RT_INVALID_DESIGN;
    context->elementDefaults[typeID] =
        std::make_shared<const ElementDefault>(std::move(patched));
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

extern "C" talos_rt_status talos_rt_v1_container_create_typed(
    talos_rt_gc_lane_v1 *lane, uint32_t containerKind, uint64_t typeID,
    uint32_t elementKind, uint32_t elementFlags, uint64_t valueSize,
    uint64_t alignment, uint64_t bitWidth,
    const talos_rt_element_trace_slot_v1 *traceSlots, uint64_t traceSlotCount,
    uint64_t size, uint64_t bound, talos_rt_object_v1 **outContainer) {
  if (!lane || !outContainer)
    return TALOS_RT_INVALID_ARGUMENT;
  *outContainer = nullptr;
  if (containerKind != TALOS_RT_CONTAINER_DYNAMIC_ARRAY &&
      containerKind != TALOS_RT_CONTAINER_QUEUE)
    return TALOS_RT_INVALID_ARGUMENT;
  if (containerKind == TALOS_RT_CONTAINER_DYNAMIC_ARRAY &&
      size > uint64_t{INT64_MAX})
    return TALOS_RT_INVALID_ARGUMENT;
  const talos_rt_element_type_v1 *element = nullptr;
  talos_rt_status status = internElementType(
      lane, typeID, elementKind, elementFlags, valueSize, alignment, bitWidth,
      traceSlots, traceSlotCount, nullptr, 0, &element);
  if (status != TALOS_RT_OK)
    return status;
  return initializeContainer<true>(
      lane, static_cast<talos_rt_container_kind_v1>(containerKind), element,
      containerKind == TALOS_RT_CONTAINER_QUEUE ? 0 : size, bound,
      outContainer);
}

extern "C" talos_rt_status talos_rt_v1_container_create_typed_pattern(
    talos_rt_gc_lane_v1 *lane, uint32_t containerKind, uint64_t typeID,
    uint32_t elementKind, uint32_t elementFlags, uint64_t valueSize,
    uint64_t alignment, uint64_t bitWidth,
    const talos_rt_element_trace_slot_v1 *traceSlots, uint64_t traceSlotCount,
    const uint8_t *patternBytes, uint64_t patternByteCount, uint64_t size,
    uint64_t bound, talos_rt_object_v1 **outContainer) {
  if (!lane || !outContainer)
    return TALOS_RT_INVALID_ARGUMENT;
  *outContainer = nullptr;
  if (containerKind != TALOS_RT_CONTAINER_DYNAMIC_ARRAY &&
      containerKind != TALOS_RT_CONTAINER_QUEUE)
    return TALOS_RT_INVALID_ARGUMENT;
  if (containerKind == TALOS_RT_CONTAINER_DYNAMIC_ARRAY &&
      size > uint64_t{INT64_MAX})
    return TALOS_RT_INVALID_ARGUMENT;
  const talos_rt_element_type_v1 *element = nullptr;
  talos_rt_status status = internElementType(
      lane, typeID, elementKind, elementFlags, valueSize, alignment, bitWidth,
      traceSlots, traceSlotCount, patternBytes, patternByteCount, &element);
  if (status != TALOS_RT_OK)
    return status;
  return initializeContainer<true>(
      lane, static_cast<talos_rt_container_kind_v1>(containerKind), element,
      containerKind == TALOS_RT_CONTAINER_QUEUE ? 0 : size, bound,
      outContainer);
}

BuiltinClassKind talos_rt_builtin_container_kind(const uint8_t *object,
                                                 uint64_t extent) noexcept {
  if (!object)
    return BuiltinClassKind::None;
  if (extent == sizeof(SemaphoreHeader) &&
      reinterpret_cast<const SemaphoreHeader *>(object)->descriptor ==
          &semaphoreDescriptorToken)
    return BuiltinClassKind::Semaphore;
  if (extent == sizeof(ContainerHeader)) {
    const auto *header = reinterpret_cast<const ContainerHeader *>(object);
    if (header->descriptor == &containerDescriptorToken &&
        header->kind == TALOS_RT_CONTAINER_QUEUE && header->isMailbox == 1)
      return BuiltinClassKind::Mailbox;
  }
  return BuiltinClassKind::None;
}

BuiltinClassKind
talos_rt_builtin_class_kind(const ManagedObjectLease &lease) noexcept {
  return lease.metadata && lease.object
             ? talos_rt_builtin_class_kind_unlocked(
                   reinterpret_cast<talos_rt_object_v1 *>(lease.object))
             : BuiltinClassKind::None;
}

talos_rt_status
talos_rt_builtin_class_payload(talos_rt_object_v1 *object,
                               BuiltinClassKind expected,
                               talos_rt_object_v1 **outPayload) {
  if (!outPayload)
    return TALOS_RT_INVALID_ARGUMENT;
  *outPayload = nullptr;
  if (expected == BuiltinClassKind::None)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!object)
    return TALOS_RT_NULL_HANDLE;
  if (talos_rt_builtin_class_kind_unlocked(object) != expected)
    return TALOS_RT_INVALID_HANDLE;
  if (talos_rt_managed_object_kind(object) == TALOS_RT_MANAGED_CONTAINER) {
    *outPayload = object;
    return TALOS_RT_OK;
  }
  const auto *descriptor = talos_rt_managed_object_class_descriptor(object);
  while (descriptor &&
         descriptor->builtin_base_kind == TALOS_RT_BUILTIN_CLASS_NONE)
    descriptor = descriptor->base;
  if (!descriptor)
    return TALOS_RT_INVALID_HANDLE;
  struct ReadPayload {
    uint64_t offset;
    talos_rt_managed_word_v1 word;
  } read{descriptor->builtin_base_offset, 0};
  talos_rt_status status = talos_rt_managed_object_access(
      object, TALOS_RT_MANAGED_CLASS,
      [](void *opaque, uint8_t *bytes, uint64_t extent) {
        auto &read = *static_cast<ReadPayload *>(opaque);
        if (read.offset > extent || sizeof(read.word) > extent - read.offset)
          return TALOS_RT_INVALID_HANDLE;
        std::memcpy(&read.word, bytes + read.offset, sizeof(read.word));
        return TALOS_RT_OK;
      },
      &read);
  if (status != TALOS_RT_OK)
    return status;
  auto *payload = talos_rt_object_from_managed_word(read.word);
  if (read.word != talos_rt_managed_word_from_object(payload) || !payload ||
      talos_rt_managed_object_kind(payload) != TALOS_RT_MANAGED_CONTAINER ||
      !talos_rt_managed_object_belongs_to(
          talos_rt_managed_object_context(object), payload) ||
      talos_rt_builtin_class_kind_unlocked(payload) != expected)
    return TALOS_RT_INVALID_HANDLE;
  *outPayload = payload;
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_mailbox_snapshot(talos_rt_object_v1 *mailbox,
                          const talos_rt_element_type_v1 **outElement,
                          std::vector<uint8_t> &outValues) {

  outValues.clear();
  if (!outElement)
    return TALOS_RT_INVALID_ARGUMENT;
  *outElement = nullptr;
  talos_rt_object_v1 *payload = nullptr;
  talos_rt_status payloadStatus = talos_rt_builtin_class_payload(
      mailbox, BuiltinClassKind::Mailbox, &payload);
  if (payloadStatus != TALOS_RT_OK)
    return talos_rt_managed_object_kind(mailbox) == TALOS_RT_MANAGED_CONTAINER
               ? TALOS_RT_INVALID_ARGUMENT
               : payloadStatus;

  mailbox = payload;
  ContainerHeader snapshot{};
  talos_rt_status status = snapshotHeader(mailbox, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  if (snapshot.kind != TALOS_RT_CONTAINER_QUEUE || !snapshot.isMailbox)
    return TALOS_RT_INVALID_ARGUMENT;
  std::vector<uint8_t> values;
  status = snapshotValues(mailbox, snapshot, values);
  if (status == TALOS_RT_OK) {
    *outElement = snapshot.element;
    outValues = std::move(values);
  }
  return status;
}

talos_rt_status
talos_rt_container_snapshot(talos_rt_object_v1 *container, uint32_t *outKind,
                            const talos_rt_element_type_v1 **outElement,
                            std::vector<uint8_t> &outValues) {
  outValues.clear();
  if (outKind)
    *outKind = 0;
  if (outElement)
    *outElement = nullptr;
  if (!outKind || !outElement)
    return TALOS_RT_INVALID_ARGUMENT;
  ContainerHeader snapshot{};
  auto status = snapshotHeader(container, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  if (snapshot.isMailbox ||
      (snapshot.kind != TALOS_RT_CONTAINER_DYNAMIC_ARRAY &&
       snapshot.kind != TALOS_RT_CONTAINER_QUEUE))
    return TALOS_RT_INVALID_ARGUMENT;
  std::vector<uint8_t> values;
  status = snapshotValues(container, snapshot, values);
  if (status == TALOS_RT_OK) {
    *outKind = snapshot.kind;
    *outElement = snapshot.element;
    outValues = std::move(values);
  }
  return status;
}

// The snapshot captures the bound source identity and complete value planes
// at one epoch. Binding increments that epoch, just like a value mutation.
talos_rt_status
talos_rt_box_snapshot(talos_rt_object_v1 *box, uint64_t *outTypeID,
                      const talos_rt_element_type_v1 **outElement,
                      std::vector<uint8_t> &outPlanes) {
  outPlanes.clear();
  if (outTypeID)
    *outTypeID = 0;
  if (outElement)
    *outElement = nullptr;
  if (!outTypeID || !outElement)
    return TALOS_RT_INVALID_ARGUMENT;
  ContainerHeader snapshot{};
  auto status = snapshotHeader(box, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  auto isBox = [&] {
    return snapshot.kind == TALOS_RT_CONTAINER_DYNAMIC_ARRAY &&
           !snapshot.isMailbox && snapshot.size == 1;
  };
  if (!isBox())
    return TALOS_RT_INVALID_ARGUMENT;
  std::vector<uint8_t> values;
  status = snapshotValues(box, snapshot, values);
  if (status != TALOS_RT_OK)
    return status;
  // snapshotValues can retry after a concurrent resize; validate the final
  // header that was copied under the same access as the returned planes.
  if (!isBox())
    return TALOS_RT_INVALID_ARGUMENT;
  *outTypeID = snapshot.boxTypeID;
  *outElement = snapshot.element;
  outPlanes = std::move(values);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_box_bind_type(talos_rt_context *context,
                                                     talos_rt_object_v1 *box,
                                                     uint64_t id) {
  if (!context || !box || !id)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!talos_rt_managed_object_belongs_to(context, box))
    return TALOS_RT_INVALID_HANDLE;
  ManagedExecutionScope managed(context);
  if (managed.getStatus() != TALOS_RT_OK)
    return managed.getStatus();
  VPIBoxTypeBinding type;
  auto status = talos_rt_cached_vpi_box_type(context, id, &type);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  ContainerHeader snapshot{};
  status = snapshotHeader(box, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  if (snapshot.kind != TALOS_RT_CONTAINER_DYNAMIC_ARRAY || snapshot.isMailbox ||
      snapshot.size != 1)
    return TALOS_RT_INVALID_ARGUMENT;
  status = talos_rt_vpi_element_matches(context, type.layout, type.semantic,
                                        snapshot.element);
  if (status != TALOS_RT_OK)
    return status;
  struct Bind {
    uint64_t id;
    const talos_rt_element_type_v1 *element;
  } bind{id, snapshot.element};
  return talos_rt_managed_object_access(
      box, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *bytes, uint64_t extent) -> talos_rt_status {
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto &header = *reinterpret_cast<ContainerHeader *>(bytes);
        const auto &bind = *static_cast<Bind *>(opaque);
        if (header.descriptor != &containerDescriptorToken ||
            header.kind != TALOS_RT_CONTAINER_DYNAMIC_ARRAY ||
            header.isMailbox || header.size != 1 ||
            header.element != bind.element)
          return TALOS_RT_INVALID_ARGUMENT;
        if (header.boxTypeID)
          return header.boxTypeID == bind.id ? TALOS_RT_OK
                                             : TALOS_RT_INVALID_ARGUMENT;
        header.boxTypeID = bind.id;
        ++header.epoch;
        return TALOS_RT_OK;
      },
      &bind);
}

talos_rt_status
talos_rt_container_element_snapshot(talos_rt_object_v1 *container,
                                    std::optional<uint64_t> index,
                                    VPIContainerElementSnapshot *outSnapshot) {
  if (!outSnapshot)
    return TALOS_RT_INVALID_ARGUMENT;
  *outSnapshot = {};
  TALOS_RT_TRY {
    for (;;) {
      ContainerHeader snapshot{};
      auto status = snapshotHeader(container, snapshot);
      if (status != TALOS_RT_OK)
        return status;
      if (snapshot.isMailbox ||
          (snapshot.kind != TALOS_RT_CONTAINER_DYNAMIC_ARRAY &&
           snapshot.kind != TALOS_RT_CONTAINER_QUEUE))
        return TALOS_RT_INVALID_ARGUMENT;
      uint64_t stride = elementStride(snapshot.element);
      if (stride == 0 || stride > SIZE_MAX)
        return TALOS_RT_OUT_OF_RESOURCES;
      VPIContainerElementSnapshot result;
      result.kind = snapshot.kind;
      result.size = snapshot.size;
      result.element = snapshot.element;
      if (index && *index < snapshot.size)
        result.value.resize(static_cast<size_t>(stride));
      struct Copy {
        ContainerHeader snapshot;
        std::optional<uint64_t> index;
        std::vector<uint8_t> *value;
        bool retry = false;
      } copy{snapshot, index, &result.value};
      status = talos_rt_managed_object_access(
          container, TALOS_RT_MANAGED_CONTAINER,
          [](void *opaque, uint8_t *object,
             uint64_t extent) -> talos_rt_status {
            auto &copy = *static_cast<Copy *>(opaque);
            if (extent != sizeof(ContainerHeader))
              return TALOS_RT_INVALID_HANDLE;
            auto &current = *reinterpret_cast<ContainerHeader *>(object);
            if (current.epoch != copy.snapshot.epoch ||
                current.size != copy.snapshot.size ||
                current.buffer != copy.snapshot.buffer) {
              copy.retry = true;
              return TALOS_RT_OK;
            }
            if (!copy.index)
              return TALOS_RT_OK;
            if (*copy.index >= current.size)
              return TALOS_RT_EOF;
            const uint64_t stride = elementStride(current.element);
            return accessSequentialStorage(current, [&](uint8_t *data,
                                                        uint64_t size) {
              if (stride == 0 || current.capacity > size / stride)
                return TALOS_RT_INVALID_HANDLE;
              std::memcpy(copy.value->data(),
                          data + physicalIndex(current, *copy.index) * stride,
                          static_cast<size_t>(stride));
              return TALOS_RT_OK;
            });
          },
          &copy);
      if (status != TALOS_RT_OK)
        return status;
      if (copy.retry)
        continue;
      *outSnapshot = std::move(result);
      return TALOS_RT_OK;
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

extern "C" talos_rt_status talos_rt_v1_mailbox_create_typed(
    talos_rt_gc_lane_v1 *lane, uint64_t typeID, uint32_t elementKind,
    uint32_t elementFlags, uint64_t valueSize, uint64_t alignment,
    uint64_t bitWidth, const talos_rt_element_trace_slot_v1 *traceSlots,
    uint64_t traceSlotCount, int64_t bound, talos_rt_object_v1 **outMailbox) {
  if (!lane || !outMailbox || bound < 0)
    return TALOS_RT_INVALID_ARGUMENT;
  *outMailbox = nullptr;
  uint64_t queueBound =
      bound == 0 ? UINT64_MAX : static_cast<uint64_t>(bound - 1);
  const talos_rt_element_type_v1 *element = nullptr;
  talos_rt_status status = internElementType(
      lane, typeID, elementKind, elementFlags, valueSize, alignment, bitWidth,
      traceSlots, traceSlotCount, nullptr, 0, &element);
  if (status != TALOS_RT_OK)
    return status;
  // The new object may take the address a grant left behind names.
  if (talos_rt_context *context = talos_rt_managed_lane_context(lane)) {
    std::unique_lock<TalosContextMutex> lock(context->mutex);
    context->mailboxGrant.mailbox = nullptr;
  }
  status = initializeContainer(lane, TALOS_RT_CONTAINER_QUEUE, element, 0,
                               queueBound, outMailbox, true);
  if (talos_rt_context *context = talos_rt_managed_lane_context(lane);
      status == TALOS_RT_OK && talos_rt_runs_postponed(context))
    talos_rt_note_postponed_object(context, *outMailbox);
  return status;
}

extern "C" talos_rt_status
talos_rt_v1_semaphore_create(talos_rt_gc_lane_v1 *lane, int32_t keys,
                             talos_rt_object_v1 **outSemaphore) {
  if (!lane || !outSemaphore)
    return TALOS_RT_INVALID_ARGUMENT;
  *outSemaphore = nullptr;
  talos_rt_object_v1 *semaphore = nullptr;
  talos_rt_status status = talos_rt_managed_allocate(
      lane, TALOS_RT_MANAGED_CONTAINER, sizeof(SemaphoreHeader),
      alignof(SemaphoreHeader), &semaphoreDescriptorToken, &semaphore);
  if (status != TALOS_RT_OK)
    return status;
  struct Initialize {
    int64_t keys;
  } initialize{keys};
  status = talos_rt_managed_object_access(
      semaphore, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) {
        if (extent != sizeof(SemaphoreHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<SemaphoreHeader *>(object);
        header->descriptor = &semaphoreDescriptorToken;
        header->keys = static_cast<Initialize *>(opaque)->keys;
        return TALOS_RT_OK;
      },
      &initialize);
  if (status == TALOS_RT_OK) {
    *outSemaphore = semaphore;
    if (talos_rt_context *context = talos_rt_managed_lane_context(lane);
        talos_rt_runs_postponed(context))
      talos_rt_note_postponed_object(context, semaphore);
  }
  return status;
}

extern "C" talos_rt_status
talos_rt_v1_semaphore_put(talos_rt_object_v1 *semaphore, int32_t keys) {
  talos_rt_status payloadStatus = talos_rt_builtin_class_payload(
      semaphore, BuiltinClassKind::Semaphore, &semaphore);
  if (payloadStatus != TALOS_RT_OK)
    return payloadStatus;

  if (!semaphore || keys < 0)
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_status refused =
          checkPostponedChange(semaphore, "changes a semaphore of the design");
      refused != TALOS_RT_OK)
    return refused;
  struct Put {
    int64_t keys;
  } put{keys};
  talos_rt_status status = talos_rt_managed_object_access(
      semaphore, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) {
        if (extent != sizeof(SemaphoreHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<SemaphoreHeader *>(object);
        auto *put = static_cast<Put *>(opaque);
        if (header->descriptor != &semaphoreDescriptorToken)
          return TALOS_RT_INVALID_HANDLE;
        if (header->keys > INT64_MAX - put->keys)
          return TALOS_RT_OUT_OF_RESOURCES;
        header->keys += put->keys;
        return TALOS_RT_OK;
      },
      &put);
  // A wait reading the keys is evaluated again (IEEE 1800-2023 9.4.3).
  if (status == TALOS_RT_OK && keys)
    talos_rt_notify_managed_watch(semaphore,
                                  TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE, 0);
  return status;
}

talos_rt_status talos_rt_semaphore_try_get_raw(talos_rt_object_v1 *semaphore,
                                               int32_t keys,
                                               uint32_t *outSuccess) {

  if (!semaphore || !outSuccess)
    return TALOS_RT_INVALID_ARGUMENT;
  *outSuccess = 0;
  talos_rt_status payloadStatus = talos_rt_builtin_class_payload(
      semaphore, BuiltinClassKind::Semaphore, &semaphore);
  if (payloadStatus != TALOS_RT_OK)
    return payloadStatus;

  if (keys < 0)
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_status refused =
          checkPostponedChange(semaphore, "changes a semaphore of the design");
      refused != TALOS_RT_OK)
    return refused;
  struct Get {
    int64_t keys;
    uint32_t *success;
  } get{keys, outSuccess};
  talos_rt_status status = talos_rt_managed_object_access(
      semaphore, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) {
        if (extent != sizeof(SemaphoreHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<SemaphoreHeader *>(object);
        auto *get = static_cast<Get *>(opaque);
        if (header->descriptor != &semaphoreDescriptorToken)
          return TALOS_RT_INVALID_HANDLE;
        if (get->keys <= header->keys) {
          header->keys -= get->keys;
          *get->success = 1;
        }
        return TALOS_RT_OK;
      },
      &get);
  if (status == TALOS_RT_OK && *outSuccess && keys)
    talos_rt_notify_managed_watch(semaphore,
                                  TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE, 0);
  return status;
}

talos_rt_status talos_rt_semaphore_keys_ready(talos_rt_object_v1 *semaphore,
                                              int32_t keys, bool &ready) {

  ready = false;
  talos_rt_status payloadStatus = talos_rt_builtin_class_payload(
      semaphore, BuiltinClassKind::Semaphore, &semaphore);
  if (payloadStatus != TALOS_RT_OK)
    return payloadStatus;

  if (!semaphore || keys < 0)
    return TALOS_RT_INVALID_ARGUMENT;
  struct Ready {
    int64_t keys;
    bool *ready;
  } query{keys, &ready};
  return talos_rt_managed_object_access(
      semaphore, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) {
        if (extent != sizeof(SemaphoreHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<SemaphoreHeader *>(object);
        auto *query = static_cast<Ready *>(opaque);
        if (header->descriptor != &semaphoreDescriptorToken)
          return TALOS_RT_INVALID_HANDLE;
        *query->ready = query->keys <= header->keys;
        return TALOS_RT_OK;
      },
      &query);
}

extern "C" talos_rt_status talos_rt_v1_assoc_create_typed(
    talos_rt_gc_lane_v1 *lane, uint64_t typeID, uint32_t elementKind,
    uint32_t elementFlags, uint64_t valueSize, uint64_t alignment,
    uint64_t bitWidth, const talos_rt_element_trace_slot_v1 *traceSlots,
    uint64_t traceSlotCount, talos_rt_assoc_key_kind_v1 keyKind,
    uint64_t keyWidth, talos_rt_object_v1 **outArray) {
  if (!outArray)
    return TALOS_RT_INVALID_ARGUMENT;
  *outArray = nullptr;
  const talos_rt_element_type_v1 *element = nullptr;
  talos_rt_status status = internElementType(
      lane, typeID, elementKind, elementFlags, valueSize, alignment, bitWidth,
      traceSlots, traceSlotCount, nullptr, 0, &element);
  if (status != TALOS_RT_OK)
    return status;
  return initializeAssoc<true>(lane, element, keyKind, keyWidth, outArray);
}

extern "C" talos_rt_status talos_rt_v1_array_unique_key(
    talos_rt_gc_lane_v1 *lane, const uint8_t *value, const uint8_t *unknown,
    uint64_t valueSize, const uint8_t *planBytes, uint64_t planSize,
    talos_rt_string_v1 *outKey, uint32_t *outMatchable) {
  constexpr uint64_t headerWords = TALOS_RT_ASSOC_KEY_PLAN_HEADER_WORDS;
  constexpr uint64_t recordWords = TALOS_RT_ASSOC_KEY_PLAN_RECORD_WORDS;
  uint64_t words = planSize / sizeof(uint64_t);
  if (!lane || !value || !valueSize || valueSize > UINT64_MAX / 8 ||
      !planBytes || planSize % sizeof(uint64_t) != 0 || words < headerWords ||
      words > headerWords + TALOS_RT_ASSOC_KEY_PLAN_MAX_RECORDS * recordWords ||
      !outKey || !outMatchable)
    return TALOS_RT_INVALID_ARGUMENT;
  *outKey = 0;
  *outMatchable = 0;
  TALOS_RT_TRY {
    std::vector<uint64_t> plan(static_cast<size_t>(words));
    for (uint64_t word = 0; word != words; ++word)
      for (unsigned byte = 0; byte != sizeof(uint64_t); ++byte)
        plan[word] |= uint64_t{planBytes[word * sizeof(uint64_t) + byte]}
                      << (byte * 8);
    uint64_t records = plan[1];
    if (static_cast<uint32_t>(plan[0]) != TALOS_RT_ASSOC_KEY_PLAN_MAGIC ||
        (plan[0] >> 32) != TALOS_RT_ASSOC_KEY_PLAN_VERSION || records == 0 ||
        records > TALOS_RT_ASSOC_KEY_PLAN_MAX_RECORDS ||
        words != headerWords + records * recordWords ||
        !validateAssocKeyPlan(plan.data(), 0, records, valueSize * 8,
                              false, 0, /*arrayLocator=*/true))
      return TALOS_RT_INVALID_ARGUMENT;
    std::vector<uint8_t> bytes;
    AssocKeySerializer serializer(talos_rt_managed_lane_context(lane),
                                  plan.data(), bytes, /*arrayLocator=*/true);
    talos_rt_status status = serializer.serialize(value, unknown, 0);
    if (status != TALOS_RT_OK || serializer.invalid)
      return status;
    status = createString(lane, reinterpret_cast<const char *>(bytes.data()),
                          bytes.size(), outKey);
    if (status == TALOS_RT_OK)
      *outMatchable = 1;
    return status;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH(const std::length_error &) { return TALOS_RT_OUT_OF_RESOURCES; }
}

// Intern the equality plan of element key type `element`; every array keyed
// by that type shares it.
static talos_rt_status internAssocKeyPlan(
    talos_rt_context *context, const talos_rt_element_type_v1 *element,
    const uint8_t *bytes, uint64_t size, const uint64_t **outPlan) {
  constexpr uint64_t headerWords = TALOS_RT_ASSOC_KEY_PLAN_HEADER_WORDS;
  constexpr uint64_t recordWords = TALOS_RT_ASSOC_KEY_PLAN_RECORD_WORDS;
  if (!bytes || size % sizeof(uint64_t) != 0 ||
      size / sizeof(uint64_t) < headerWords ||
      element->value_size > UINT64_MAX / 8)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t words = size / sizeof(uint64_t);
  auto *plan = new (std::nothrow) std::vector<uint64_t>();
  if (!plan)
    return TALOS_RT_OUT_OF_MEMORY;
  std::unique_ptr<const std::vector<uint64_t>> owned(plan);
  TALOS_RT_TRY { plan->resize(static_cast<size_t>(words)); }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  for (uint64_t word = 0; word != words; ++word)
    for (unsigned byte = 0; byte != sizeof(uint64_t); ++byte)
      (*plan)[word] |= uint64_t{bytes[word * sizeof(uint64_t) + byte]}
                       << (byte * 8);
  uint64_t records = (*plan)[1];
  if (static_cast<uint32_t>((*plan)[0]) != TALOS_RT_ASSOC_KEY_PLAN_MAGIC ||
      ((*plan)[0] >> 32) != TALOS_RT_ASSOC_KEY_PLAN_VERSION || records == 0 ||
      records > TALOS_RT_ASSOC_KEY_PLAN_MAX_RECORDS ||
      words != headerWords + records * recordWords ||
      !validateAssocKeyPlan(plan->data(), 0, records, element->value_size * 8,
                            false, 0))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto [found, inserted] =
        context->assocKeyPlans.try_emplace(element->type_id, nullptr);
    if (inserted)
      found->second = std::move(owned);
    else if (*found->second != *plan)
      return TALOS_RT_INVALID_DESIGN;
    *outPlan = found->second->data();
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_assoc_create_element_keyed(
    talos_rt_gc_lane_v1 *lane, uint64_t typeID, uint32_t elementKind,
    uint32_t elementFlags, uint64_t valueSize, uint64_t alignment,
    uint64_t bitWidth, const talos_rt_element_trace_slot_v1 *traceSlots,
    uint64_t traceSlotCount, uint64_t keyTypeID, uint32_t keyElementKind,
    uint32_t keyElementFlags, uint64_t keyValueSize, uint64_t keyAlignment,
    uint64_t keyBitWidth, const talos_rt_element_trace_slot_v1 *keyTraceSlots,
    uint64_t keyTraceSlotCount, const uint8_t *keyPlan, uint64_t keyPlanSize,
    talos_rt_object_v1 **outArray) {
  if (!lane || !outArray)
    return TALOS_RT_INVALID_ARGUMENT;
  *outArray = nullptr;
  // IEEE 1800-2023 7.8.5: an index type containing a real is illegal.
  if (keyElementKind == TALOS_RT_ELEMENT_REAL)
    return TALOS_RT_INVALID_ARGUMENT;
  const talos_rt_element_type_v1 *element = nullptr;
  talos_rt_status status = internElementType(
      lane, typeID, elementKind, elementFlags, valueSize, alignment, bitWidth,
      traceSlots, traceSlotCount, nullptr, 0, &element);
  if (status != TALOS_RT_OK)
    return status;
  const talos_rt_element_type_v1 *keyElement = nullptr;
  status =
      internElementType(lane, keyTypeID, keyElementKind, keyElementFlags,
                        keyValueSize, keyAlignment, keyBitWidth, keyTraceSlots,
                        keyTraceSlotCount, nullptr, 0, &keyElement);
  if (status != TALOS_RT_OK)
    return status;
  const uint64_t *plan = nullptr;
  status = internAssocKeyPlan(talos_rt_managed_lane_context(lane), keyElement,
                              keyPlan, keyPlanSize, &plan);
  if (status != TALOS_RT_OK)
    return status;
  return initializeAssoc<true>(lane, element, TALOS_RT_ASSOC_KEY_ELEMENT,
                               keyElement->value_size * 8, outArray, keyElement,
                               plan);
}

extern "C" uint64_t talos_rt_v1_container_size(talos_rt_object_v1 *container) {
  if (!container)
    return 0;
  uint64_t size = 0;
  (void)withContainerHeader(container, [&](const ContainerHeader &header) {
    size = header.size;
    return TALOS_RT_OK;
  });
  return size;
}

namespace {

/// Copies the elements [first, first + count) in order.
talos_rt_status copyElements(ContainerHeader &header, uint64_t first,
                             uint64_t count, uint8_t *out) {
  return accessSequentialStorage(
      header, [&](uint8_t *data, uint64_t bytes) -> talos_rt_status {
        uint64_t stride = elementStride(header.element);
        while (count) {
          uint64_t physical = physicalIndex(header, first);
          // The elements of a queue may wrap around in its buffer.
          uint64_t run = std::min(count, header.capacity - physical);
          if (!run || physical + run > bytes / stride)
            return TALOS_RT_INVALID_HANDLE;
          std::memcpy(out, data + physical * stride,
                      static_cast<size_t>(run * stride));
          out += run * stride;
          first += run;
          count -= run;
        }
        return TALOS_RT_OK;
      });
}

enum : uint32_t {
  ContainersDiffer = 0,
  ContainersEqual = 1,
  ContainersOpen = 2
};

/// Compares `count` packed values. The bits of the last byte above the width
/// of the type have no meaning.
uint32_t comparePacked(const talos_rt_element_type_v1 *element,
                       const uint8_t *left, const uint8_t *right,
                       uint64_t count, bool caseEquality) {
  uint64_t size = element->value_size, stride = elementStride(element);
  bool fourState = element->flags & TALOS_RT_ELEMENT_FOUR_STATE;
  if (!fourState && stride == size && element->bit_width == size * 8)
    return std::memcmp(left, right, static_cast<size_t>(count * stride)) == 0;
  uint32_t result = ContainersEqual;
  for (; count; --count, left += stride, right += stride)
    for (uint64_t at = 0; at < size; at += 8) {
      auto load = [&](const uint8_t *plane) {
        uint64_t word = 0;
        std::memcpy(&word, plane + at,
                    static_cast<size_t>(std::min<uint64_t>(8, size - at)));
        return word;
      };
      uint64_t bits = element->bit_width - at * 8;
      uint64_t mask = bits >= 64 ? UINT64_MAX : (uint64_t(1) << bits) - 1;
      uint64_t different = load(left) ^ load(right);
      if (fourState) {
        uint64_t leftUnknown = load(left + size);
        uint64_t rightUnknown = load(right + size);
        if (caseEquality) {
          different |= leftUnknown ^ rightUnknown;
        } else {
          // Known bits that differ decide the result; otherwise an x or z bit
          // leaves it open (IEEE 1800-2023 11.4.5).
          uint64_t unknown = leftUnknown | rightUnknown;
          different &= ~unknown;
          if (unknown & mask)
            result = ContainersOpen;
        }
      }
      if (different & mask)
        return ContainersDiffer;
    }
  return result;
}

uint32_t compareContainers(talos_rt_object_v1 *left, talos_rt_object_v1 *right,
                           bool caseEquality) {
  // A null container is empty (IEEE 1800-2023 7.5, 7.10).
  ContainerHeader leftHeader, rightHeader;
  uint64_t size = 0, rightSize = 0;
  if (left && snapshotHeader(left, leftHeader) == TALOS_RT_OK)
    size = leftHeader.size;
  if (right && snapshotHeader(right, rightHeader) == TALOS_RT_OK)
    rightSize = rightHeader.size;
  if (size != rightSize)
    return ContainersDiffer;
  if (size == 0)
    return ContainersEqual;
  const talos_rt_element_type_v1 *element = leftHeader.element;
  uint64_t stride = elementStride(element);
  // Only one object is locked at a time, so parts of both go through a local
  // buffer. No element is written during the comparison.
  constexpr uint64_t localBytes = 512;
  alignas(16) uint8_t local[2 * localBytes];
  std::vector<uint8_t> large;
  uint8_t *buffer = local;
  uint64_t part = localBytes / stride;
  if (part == 0) {
    part = 1;
    large.resize(static_cast<size_t>(2 * stride));
    buffer = large.data();
  }
  uint8_t *other = buffer + part * stride;
  uint32_t result = ContainersEqual;
  for (uint64_t first = 0; first < size; first += part) {
    uint64_t count = std::min(part, size - first);
    if (copyElements(leftHeader, first, count, buffer) != TALOS_RT_OK ||
        copyElements(rightHeader, first, count, other) != TALOS_RT_OK)
      return ContainersDiffer;
    if (element->kind != TALOS_RT_ELEMENT_CONTAINER_HANDLE) {
      uint32_t equal =
          comparePacked(element, buffer, other, count, caseEquality);
      if (equal == ContainersDiffer)
        return equal;
      result = std::max(result, equal);
      continue;
    }
    for (uint64_t index = 0; index != count; ++index) {
      auto nested = [&](const uint8_t *elements) {
        talos_rt_managed_word_v1 word = 0;
        std::memcpy(&word, elements + index * stride, sizeof(word));
        return talos_rt_object_from_managed_word(word);
      };
      uint32_t equal =
          compareContainers(nested(buffer), nested(other), caseEquality);
      if (equal == ContainersDiffer)
        return equal;
      result = std::max(result, equal);
    }
  }
  return result;
}

} // namespace

extern "C" uint32_t talos_rt_v1_container_equal(talos_rt_object_v1 *left,
                                                talos_rt_object_v1 *right,
                                                uint32_t caseEquality) {
  return compareContainers(left, right, caseEquality != 0);
}

extern "C" uint32_t talos_rt_v1_box_is_type(talos_rt_object_v1 *box,
                                            uint64_t typeID) {
  ContainerHeader snapshot;
  return snapshotHeader(box, snapshot) == TALOS_RT_OK &&
         snapshot.kind == TALOS_RT_CONTAINER_DYNAMIC_ARRAY &&
         snapshot.element && snapshot.element->type_id == typeID;
}

template <bool Checked>
static talos_rt_status
readSequentialElement(talos_rt_object_v1 *container, int64_t index, void *value,
                      uint64_t valueSize, void *unknown, uint64_t unknownSize) {
  return withContainerHeader(
      container, [&](ContainerHeader &header) -> talos_rt_status {
        const auto *element = header.element;
        bool fourState = element->flags & TALOS_RT_ELEMENT_FOUR_STATE;
        if constexpr (Checked)
          if (valueSize < element->value_size ||
              fourState != (unknown != nullptr) ||
              (fourState && unknownSize < element->value_size))
            return TALOS_RT_INVALID_ARGUMENT;
        if (header.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
          return TALOS_RT_INVALID_ARGUMENT;
        if ((fourState && !unknown) || index < 0 ||
            uint64_t(index) >= header.size) {
          initializeElementDefault(element, value, unknown);
          return fourState && !unknown ? TALOS_RT_INVALID_ARGUMENT
                                       : TALOS_RT_OK;
        }
        auto status =
            accessSequentialStorage(header, [&](uint8_t *data, uint64_t bytes) {
              uint64_t stride = elementStride(element);
              uint64_t offset = physicalIndex(header, uint64_t(index)) * stride;
              if (offset > bytes || stride > bytes - offset)
                return TALOS_RT_INVALID_HANDLE;
              std::memcpy(value, data + offset,
                          static_cast<size_t>(element->value_size));
              if (fourState)
                std::memcpy(unknown, data + offset + element->value_size,
                            static_cast<size_t>(element->value_size));
              return TALOS_RT_OK;
            });
        if (status != TALOS_RT_OK)
          initializeElementDefault(element, value, unknown);
        return status;
      });
}

extern "C" talos_rt_status
talos_rt_v1_container_read(talos_rt_object_v1 *container, int64_t index,
                           void *outValue, void *outUnknown) {
  if (!container || !outValue)
    return TALOS_RT_INVALID_ARGUMENT;
  return readSequentialElement<false>(container, index, outValue, 0, outUnknown,
                                      0);
}

extern "C" talos_rt_status
talos_rt_v1_container_read_checked(talos_rt_object_v1 *container, int64_t index,
                                   void *outValue, uint64_t valueSize,
                                   void *outUnknown, uint64_t unknownSize) {
  if (!outValue || ((outUnknown == nullptr) != (unknownSize == 0)))
    return TALOS_RT_INVALID_ARGUMENT;
  // Typed callers initialize the default for a null sequential container
  // (1800-2023 7.4.5, Table 7-1).
  if (!container)
    return TALOS_RT_OK;
  return readSequentialElement<true>(container, index, outValue, valueSize,
                                     outUnknown, unknownSize);
}

extern "C" talos_rt_status
talos_rt_v1_dynamic_array_resize(talos_rt_gc_lane_v1 *lane,
                                 talos_rt_object_v1 *array, uint64_t newSize) {
  if (!lane || !array)
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_managed_object_context(array) !=
      talos_rt_managed_lane_context(lane))
    return TALOS_RT_INVALID_HANDLE;
  if (talos_rt_managed_value_mutation_masked(array))
    return TALOS_RT_OK;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(array, snapshot);
  if (status != TALOS_RT_OK ||
      snapshot.kind != TALOS_RT_CONTAINER_DYNAMIC_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  if (newSize > snapshot.capacity) {
    status = ensureCapacity(lane, array, newSize);
    if (status != TALOS_RT_OK)
      return status;
  }
  DetachedWatches detachedWatches{array};
  struct Resize {
    uint64_t size;
    bool trackRemoved;
    std::vector<uint8_t> removed;
    std::vector<talos_rt_object_v1 *> *detached;
  } resize{newSize, holdsContainers(snapshot.element->trace), {},
           &detachedWatches.detached};
  status = talos_rt_managed_object_access(
      array, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        auto *resize = static_cast<Resize *>(opaque);
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->kind != TALOS_RT_CONTAINER_DYNAMIC_ARRAY ||
            resize->size > header->capacity)
          return TALOS_RT_INVALID_ARGUMENT;
        uint64_t oldSize = header->size;
        if (resize->size < oldSize) {
          if (resize->trackRemoved && header->buffer) {
            uint64_t stride = elementStride(header->element);
            talos_rt_status captured =
                accessBuffer(header->buffer, [&](uint8_t *data, uint64_t size) {
                  uint64_t offset = resize->size * stride;
                  uint64_t bytes = (oldSize - resize->size) * stride;
                  if (offset > size || bytes > size - offset)
                    return TALOS_RT_INVALID_HANDLE;
                  TALOS_RT_TRY {
                    resize->removed.assign(data + offset,
                                           data + offset + bytes);
                  }
                  TALOS_RT_CATCH(const std::bad_alloc &) {
                    return TALOS_RT_OUT_OF_MEMORY;
                  }
                  return TALOS_RT_OK;
                });
            if (captured != TALOS_RT_OK)
              return captured;
          }
          talos_rt_status references = mutateSequentialReferences(
              reinterpret_cast<talos_rt_object_v1 *>(object), *header,
              SequentialReferenceMutation::Shrink, resize->size,
              resize->detached);
          if (references != TALOS_RT_OK)
            return references;
        }
        if (resize->size > oldSize) {
          uint64_t stride = elementStride(header->element);
          talos_rt_status status =
              accessBuffer(header->buffer, [&](uint8_t *data, uint64_t size) {
                uint64_t offset = oldSize * stride;
                uint64_t bytes = (resize->size - oldSize) * stride;
                if (offset > size || bytes > size - offset)
                  return TALOS_RT_INVALID_HANDLE;
                initializeElementRange(header->element, data + offset,
                                       resize->size - oldSize);
                return TALOS_RT_OK;
              });
          if (status != TALOS_RT_OK)
            return status;
        }
        header->size = resize->size;
        ++header->epoch;
        return TALOS_RT_OK;
      },
      &resize);
  detachedWatches.flush();
  if (status == TALOS_RT_OK && !resize.removed.empty()) {
    talos_rt_context *context = talos_rt_managed_lane_context(lane);
    uint64_t stride = elementStride(snapshot.element);
    for (uint64_t offset = 0; offset != resize.removed.size(); offset += stride)
      setTracedContainerParents(context, resize.removed.data() + offset,
                                snapshot.element->trace, nullptr);
  }
  return finishContainerMutation(array, status);
}

constexpr uint32_t kValidContainerWriteFlags =
    TALOS_RT_CONTAINER_WRITE_OWNED | TALOS_RT_CONTAINER_WRITE_PART |
    TALOS_RT_CONTAINER_WRITE_RENEWED | TALOS_RT_CONTAINER_WRITE_CHECKED;

static inline std::optional<bool>
containerWriteRenewed(uint32_t flags) noexcept {
  if (flags & TALOS_RT_CONTAINER_WRITE_PART)
    return (flags & TALOS_RT_CONTAINER_WRITE_RENEWED) != 0;
  return std::nullopt;
}

static inline bool
validCheckedElementPlane(const talos_rt_element_type_v1 *element,
                         const void *unknown, uint64_t planeSize) noexcept {
  bool fourState = (element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
  return planeSize >= element->value_size && fourState == (unknown != nullptr);
}

struct SlotEqualState {
  const uint8_t *expected = nullptr;
  bool outdateEqual = false;
  bool published = false;
  bool replaced = false;
};

static void updateElementContainerParents(
    talos_rt_context *context, talos_rt_object_v1 *container,
    const talos_rt_element_type_v1 *element,
    const std::vector<uint8_t> &previous, const std::vector<uint8_t> &prepared,
    bool inserted, const SlotEqualState &equal) {
  if (!holdsContainers(element->trace))
    return;
  if (equal.replaced) {
    if (inserted || previous.empty())
      setTracedContainerParents(context, prepared.data(), element->trace,
                                container);
    else
      updateReplacedContainerParents(context, previous.data(), prepared.data(),
                                     element->trace, container);
  } else if (equal.published) {
    setPublishedContainerParents(context, previous.data(), prepared.data(),
                                 element->trace, container);
  }
}

// Call with the container locked and a complete, independently captured
// element. Commit the length only after writing its slot (1800-2023 7.10).
// `changed` tells whether the store changed the container: an append and a
// store of a NaN always do, a store of the value already in the slot does not.
// `flags` are as in talos_rt_v1_container_write_element. `equal`, when given,
// carries an equal value already read from the slot.
template <bool HasEqual = false>
#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline))
#endif
static inline talos_rt_status
writeSequentialSlot(ContainerHeader &header, uint64_t index, bool append,
                    const uint8_t *element, uint32_t flags, bool &changed,
                    bool &outRealSignOnly, SlotEqualState *equal = nullptr) {
  changed = false;
  outRealSignOnly = false;
  if constexpr (HasEqual) {
    if (equal) {
      equal->published = false;
      equal->replaced = false;
    }
  }
  if (append) [[unlikely]] {
    if (index != header.size || index >= header.capacity || queueIsFull(header))
      return TALOS_RT_INVALID_LIFECYCLE;
  } else if (index >= header.size) [[unlikely]] {
    return TALOS_RT_OK;
  }
  uint64_t stride = elementStride(header.element);
  auto status =
      accessSequentialStorage(header, [&](uint8_t *data, uint64_t size) {
        uint64_t offset = physicalIndex(header, index) * stride;
        if (offset > size || stride > size - offset) [[unlikely]]
          return TALOS_RT_INVALID_HANDLE;
        if constexpr (HasEqual) {
          if (!append && equal && equal->expected &&
              std::memcmp(data + offset, equal->expected,
                          static_cast<size_t>(stride)) == 0) {
            if (equal->outdateEqual) {
              std::memcpy(data + offset, element, static_cast<size_t>(stride));
              equal->replaced = true;
              return TALOS_RT_OK;
            }
            equal->published = publishAllocatedContainers(
                header.element->trace, data + offset, element);
            return TALOS_RT_OK;
          }
        }
        if (append) [[unlikely]] {
          changed = true;
        } else {
          RealSliceChange diff = classifyElementChange(
              header.element, data + offset, element, flags);
          changed = diff.changed;
          outRealSignOnly = diff.realSignOnly;
        }
        std::memcpy(data + offset, element, static_cast<size_t>(stride));
        if constexpr (HasEqual) {
          if (equal)
            equal->replaced = true;
        }
        return TALOS_RT_OK;
      });
  if (status == TALOS_RT_OK) [[likely]] {
    header.size += append;
    if (changed)
      header.epoch += outRealSignOnly ? kRealSignEpochStep : 1;
  }
  return status;
}

// Copy the element at `index` under the container lock; none past the end.
static talos_rt_status readSequentialSlot(ContainerHeader &header,
                                          uint64_t index,
                                          std::vector<uint8_t> &element) {
  element.clear();
  if (index >= header.size)
    return TALOS_RT_OK;
  uint64_t stride = elementStride(header.element);
  return accessSequentialStorage(header, [&](uint8_t *data, uint64_t size) {
    uint64_t offset = physicalIndex(header, index) * stride;
    if (offset > size || stride > size - offset)
      return TALOS_RT_INVALID_HANDLE;
    TALOS_RT_TRY { element.assign(data + offset, data + offset + stride); }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    return TALOS_RT_OK;
  });
}

// Consume an ordinary value under the container lock. A backing allocation
// or nested value copy may collect, so the caller prepares those outside it.
// Capture both planes before mutating a queue: the caller may supply an
// element of the same queue (IEEE 1800-2023 7.10.2, 13.5.1).
#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline))
#endif
static inline std::optional<talos_rt_status>
writePlainSequentialSlot(talos_rt_gc_lane_v1 *lane, ContainerHeader &header,
                         uint64_t index, bool append, const void *value,
                         const void *unknown, uint32_t flags, bool &changed,
                         bool &outRealSignOnly) {
  bool grow = append && header.size == header.capacity;
  bool beginInline = grow && !header.capacity && supportsInlineQueue(header);
  const auto *element = header.element;
  std::array<uint8_t, 128> capture;
  if ((grow && !beginInline) || element->trace ||
      elementStride(element) > capture.size()) [[unlikely]]
    return std::nullopt;
  bool fourState = element->flags & TALOS_RT_ELEMENT_FOUR_STATE;
  if (!value || (fourState && !unknown)) [[unlikely]]
    return TALOS_RT_INVALID_ARGUMENT;
  size_t bytes = static_cast<size_t>(element->value_size);
  std::memcpy(capture.data(), value, bytes);
  if (fourState)
    std::memcpy(capture.data() + bytes, unknown, bytes);
  if (beginInline) [[unlikely]] {
    auto status = startInlineQueue(talos_rt_managed_lane_context(lane), header);
    if (status != TALOS_RT_OK)
      return status;
  }
  return writeSequentialSlot(header, index, append, capture.data(), flags,
                             changed, outRealSignOnly);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static talos_rt_status
writeAssocElementImpl(talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *array,
                      const talos_rt_assoc_key_v1 *key, const void *value,
                      const void *unknown, uint64_t planeSize, uint32_t flags,
                      bool &outChanged, bool *outRealSignOnly = nullptr);

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static talos_rt_status writeSequentialElementSlow(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *container, int64_t index,
    const void *value, const void *unknown, uint32_t flags,
    const talos_rt_element_type_v1 *needsPreparation, bool grow, bool append,
    bool mailbox, bool &outChanged, bool *outRealSignOnly) {
  ScopedManagedRoot ownerRoot(lane, &container);
  if (ownerRoot.getStatus() != TALOS_RT_OK)
    return ownerRoot.getStatus();
  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  talos_rt_status status = TALOS_RT_OK;
  if (grow) {
    status = ensureCapacity(lane, container, uint64_t(index) + 1);
    if (status != TALOS_RT_OK)
      return status;
  }
  std::optional<bool> renewed = containerWriteRenewed(flags);
  std::vector<uint8_t> previous;
  if (!append && needsPreparation->trace) {
    status = withContainerHeader(container, [&](ContainerHeader &header) {
      return readSequentialSlot(header, uint64_t(index), previous);
    });
    if (status != TALOS_RT_OK)
      return status;
  }
  std::vector<uint8_t> prepared;
  bool owned = (flags & TALOS_RT_CONTAINER_WRITE_OWNED) != 0;
  bool preserveOwned = owned && !append && !previous.empty();
  status = preserveOwned
               ? prepareOwnedElementValue(context, needsPreparation, value,
                                          unknown, prepared)
               : prepareElementValue(lane, context, needsPreparation, value,
                                     unknown, prepared);
  if (status != TALOS_RT_OK)
    return status;
  ElementSlotStoreAction action = ElementSlotStoreAction::OverwriteChanged;
  if (!append && !previous.empty())
    action = classifyElementSlotStore(context, needsPreparation,
                                      previous.data(), prepared.data(),
                                      renewed, preserveOwned);
  bool changed = false;
  bool realSignOnly = false;
  SlotEqualState equal{
      action != ElementSlotStoreAction::OverwriteChanged ? previous.data()
                                                         : nullptr,
      action == ElementSlotStoreAction::OverwriteEqualOutdate};
  status = withContainerHeader(container, [&](ContainerHeader &header) {
    return writeSequentialSlot<true>(header, uint64_t(index), append,
                                     prepared.data(), flags, changed,
                                     realSignOnly, &equal);
  });
  if (status == TALOS_RT_OK)
    updateElementContainerParents(context, container, needsPreparation,
                                  previous, prepared, append, equal);
  outChanged = status == TALOS_RT_OK && changed;
  if (outRealSignOnly && outChanged)
    *outRealSignOnly = realSignOnly;
  return changed ? finishQueueMutation(container, mailbox, status, &index,
                                       realSignOnly)
                 : status;
}

// Single internal implementation for writing an element or part of an element
// of a queue, dynamic array (`key == nullptr`), or associative array
// (`key != nullptr`) (IEEE 1800-2023 6.12, 7.6, 7.8.6, 7.10.3, 9.4.2, 11.4.5,
// 13.5.2).
template <bool ReportsChange = false>
#if defined(__GNUC__) || defined(__clang__)
__attribute__((always_inline))
#endif
static inline talos_rt_status writeContainerElementImpl(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *container, int64_t index,
    const talos_rt_assoc_key_v1 *key, const void *value, const void *unknown,
    uint64_t planeSize, uint32_t flags, bool &outChanged,
    bool *outRealSignOnly = nullptr) {
  if constexpr (ReportsChange) {
    outChanged = false;
    if (outRealSignOnly)
      *outRealSignOnly = false;
  }
  if (!lane || !container) [[unlikely]]
    return TALOS_RT_INVALID_ARGUMENT;
  if (flags != 0) [[unlikely]] {
    if ((flags & ~kValidContainerWriteFlags) != 0 ||
        ((flags & TALOS_RT_CONTAINER_WRITE_RENEWED) &&
         !(flags & TALOS_RT_CONTAINER_WRITE_PART)) ||
        ((flags & TALOS_RT_CONTAINER_WRITE_CHECKED) && !value))
      return TALOS_RT_INVALID_ARGUMENT;
  }
  if (key) [[unlikely]]
    return writeAssocElementImpl(lane, container, key, value, unknown,
                                 planeSize, flags, outChanged, outRealSignOnly);
  struct FastWrite {
    talos_rt_gc_lane_v1 *lane;
    int64_t index;
    const void *value;
    const void *unknown;
    uint64_t planeSize;
    uint32_t flags;
    const talos_rt_element_type_v1 *needsPreparation = nullptr;
    bool grow = false;
    bool append = false;
    bool mailbox = false;
    bool notify = false;
    bool realSignOnly = false;
  } fast;
  fast.lane = lane;
  fast.index = index;
  fast.value = value;
  fast.unknown = unknown;
  fast.planeSize = planeSize;
  fast.flags = flags;
  bool watched = false;
  auto status = mutateContainerHeader(
      lane, container, watched,
      [&fast](ContainerHeader &header) -> talos_rt_status {
        if (header.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY) [[unlikely]]
          return TALOS_RT_INVALID_ARGUMENT;
        if ((fast.flags & TALOS_RT_CONTAINER_WRITE_CHECKED) &&
            !validCheckedElementPlane(header.element, fast.unknown,
                                      fast.planeSize)) [[unlikely]]
          return TALOS_RT_INVALID_ARGUMENT;
        bool queue = header.kind == TALOS_RT_CONTAINER_QUEUE;
        if (fast.index < 0 || uint64_t(fast.index) > header.size) [[unlikely]] {
          if (queue)
            warnIgnoredQueueWrite(false);
          return TALOS_RT_OK;
        }
        fast.append = uint64_t(fast.index) == header.size;
        if (fast.append) [[unlikely]] {
          if (!queue)
            return TALOS_RT_OK;
          if (queueIsFull(header)) {
            warnIgnoredQueueWrite(true);
            return TALOS_RT_OK;
          }
        }
        fast.mailbox = header.isMailbox;
        fast.grow = fast.append && header.size == header.capacity;
        // A store of the value already there changes nothing and wakes no
        // watcher: an event is a change of value (IEEE 1800-2023 9.4.2).
        if (auto stored = writePlainSequentialSlot(
                fast.lane, header, uint64_t(fast.index), fast.append,
                fast.value, fast.unknown, fast.flags, fast.notify,
                fast.realSignOnly)) {
          fast.notify &= *stored == TALOS_RT_OK;
          return *stored;
        }
        fast.needsPreparation = header.element;
        return TALOS_RT_OK;
      });
  if constexpr (ReportsChange) {
    outChanged = status == TALOS_RT_OK && !fast.needsPreparation && fast.notify;
    if (outRealSignOnly && outChanged)
      *outRealSignOnly = fast.realSignOnly;
  }
  if (status != TALOS_RT_OK) [[unlikely]]
    return status;
  if (!fast.needsPreparation) [[likely]] {
    if (!fast.notify || (!watched && !fast.mailbox)) [[likely]]
      return TALOS_RT_OK;
    return finishQueueMutation(container, fast.mailbox, TALOS_RT_OK,
                               &fast.index, fast.realSignOnly);
  }
  return writeSequentialElementSlow(
      lane, container, index, value, unknown, flags, fast.needsPreparation,
      fast.grow, fast.append, fast.mailbox, outChanged, outRealSignOnly);
}

extern "C" talos_rt_status talos_rt_v1_container_write_element(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *container, int64_t index,
    const talos_rt_assoc_key_v1 *key, const void *value, const void *unknown,
    uint64_t planeSize, uint32_t flags) {
  bool changed = false;
  return writeContainerElementImpl<false>(lane, container, index, key, value,
                                          unknown, planeSize, flags, changed);
}

extern "C" talos_rt_status
talos_rt_v1_container_clone(talos_rt_gc_lane_v1 *lane,
                            talos_rt_object_v1 *container,
                            talos_rt_object_v1 **outContainer) {
  return cloneContainerImpl(lane, container, outContainer);
}

extern "C" talos_rt_status talos_rt_v1_container_clone_changed(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *container,
    talos_rt_object_v1 *current, talos_rt_object_v1 **outContainer) {
  if (!lane || !outContainer)
    return TALOS_RT_INVALID_ARGUMENT;
  // An array that is not allocated yet equals an empty one.
  ValueComparison comparison;
  if (!container != !current &&
      storedContainersEqual(talos_rt_managed_word_from_object(container),
                            talos_rt_managed_word_from_object(current), 0,
                            comparison)) {
    if (comparison.referenced)
      return outdateReferences(lane, current, outContainer);
    *outContainer = current;
    return TALOS_RT_OK;
  }
  return cloneContainerImpl(lane, container, outContainer, current);
}

extern "C" talos_rt_status
talos_rt_v1_container_swap(talos_rt_object_v1 *container, int64_t left,
                           int64_t right) {
  if (!container)
    return TALOS_RT_INVALID_ARGUMENT;
  if (left < 0 || right < 0)
    return TALOS_RT_OK;
  struct Swap {
    talos_rt_object_v1 *container;
    uint64_t left;
    uint64_t right;
    bool changed = false;
  } swap{container, static_cast<uint64_t>(left), static_cast<uint64_t>(right)};
  talos_rt_status status = talos_rt_managed_object_access(
      container, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *swap = static_cast<Swap *>(opaque);
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->kind != TALOS_RT_CONTAINER_DYNAMIC_ARRAY &&
            header->kind != TALOS_RT_CONTAINER_QUEUE)
          return TALOS_RT_INVALID_ARGUMENT;
        if (swap->left >= header->size || swap->right >= header->size ||
            swap->left == swap->right)
          return TALOS_RT_OK;
        talos_rt_status status = swapSequentialReferences(
            swap->container, *header, swap->left, swap->right);
        if (status != TALOS_RT_OK)
          return status;
        uint64_t stride = elementStride(header->element);
        status =
            accessSequentialStorage(*header, [&](uint8_t *data, uint64_t size) {
              uint64_t leftOffset = physicalIndex(*header, swap->left) * stride;
              uint64_t rightOffset =
                  physicalIndex(*header, swap->right) * stride;
              if (leftOffset > size || stride > size - leftOffset ||
                  rightOffset > size || stride > size - rightOffset)
                return TALOS_RT_INVALID_HANDLE;
              swap->changed = std::memcmp(data + leftOffset, data + rightOffset,
                                          static_cast<size_t>(stride)) != 0 ||
                              valueHasNaN(header->element, data + leftOffset);
              std::swap_ranges(data + leftOffset, data + leftOffset + stride,
                               data + rightOffset);
              return TALOS_RT_OK;
            });
        if (status == TALOS_RT_OK && swap->changed)
          ++header->epoch;
        return status;
      },
      &swap);
  return finishContainerMutation(container, status);
}

static talos_rt_status materializeReferenceAssocKey(
    const ReferencePathHeader &path, std::vector<uint8_t> &storage,
    std::vector<uint8_t> &unknownStorage, talos_rt_assoc_key_v1 &key);

static talos_rt_status
detachAllAssocReferences(talos_rt_object_v1 *array, ContainerHeader &header,
                         std::vector<talos_rt_object_v1 *> *detached = nullptr) {
  if (header.referenceCount == 0)
    return TALOS_RT_OK;
  return accessBuffer(header.referenceBuffer, [&](uint8_t *data,
                                                  uint64_t size) {
    if (header.referenceCount > size / sizeof(void *))
      return TALOS_RT_INVALID_HANDLE;
    auto *references = reinterpret_cast<talos_rt_object_v1 **>(data);
    uint64_t retained = 0;
    for (uint64_t ordinal = 0; ordinal != header.referenceCount; ++ordinal) {
      talos_rt_object_v1 *pathObject = nullptr;
      talos_rt_status status =
          talos_rt_v1_weak_get(references[ordinal], &pathObject);
      if (status != TALOS_RT_OK)
        return status;
      if (!pathObject)
        continue;
      references[retained++] = references[ordinal];
      struct DetachAll {
        talos_rt_object_v1 *array;
        ContainerHeader *header;
        std::vector<talos_rt_object_v1 *> *detached;
      } detach{array, &header, detached};
      status = talos_rt_managed_object_access(
          pathObject, TALOS_RT_MANAGED_REFERENCE_PATH,
          [](void *opaque, uint8_t *object,
             uint64_t extent) -> talos_rt_status {
            if (extent != sizeof(ReferencePathHeader))
              return TALOS_RT_INVALID_HANDLE;
            auto *detach = static_cast<DetachAll *>(opaque);
            auto *path = reinterpret_cast<ReferencePathHeader *>(object);
            if (path->descriptor != &referencePathDescriptorToken ||
                path->selector != ReferenceSelector::Associative ||
                path->owner != detach->array || path->detached)
              return TALOS_RT_OK;
            std::vector<uint8_t> keyStorage;
            std::vector<uint8_t> unknownStorage;
            talos_rt_assoc_key_v1 key{};
            talos_rt_status status = materializeReferenceAssocKey(
                *path, keyStorage, unknownStorage, key);
            if (status != TALOS_RT_OK)
              return status;
            NormalizedAssocKey normalized;
            status = normalizeAssocKey(
                talos_rt_managed_object_context(detach->array), *detach->header,
                &key, normalized);
            if (status != TALOS_RT_OK || normalized.ignored)
              return status;
            status =
                accessBuffer(detach->header->buffer, [&](uint8_t *source,
                                                         uint64_t sourceSize) {
                  std::optional<uint64_t> found = findAssocSlot(
                      *detach->header, source, sourceSize, normalized);
                  if (!found)
                    return TALOS_RT_INVALID_LIFECYCLE;
                  uint64_t stride = assocSlotStride(path->element);
                  uint64_t sourceOffset =
                      *found * stride + assocValueOffset(path->element);
                  uint64_t valueStride = elementStride(path->element);
                  if (sourceOffset > sourceSize ||
                      valueStride > sourceSize - sourceOffset)
                    return TALOS_RT_INVALID_HANDLE;
                  return accessBuffer(
                      path->detachedValue,
                      [&](uint8_t *destination, uint64_t destinationSize) {
                        if (valueStride > destinationSize)
                          return TALOS_RT_INVALID_HANDLE;
                        std::memcpy(destination, source + sourceOffset,
                                    static_cast<size_t>(valueStride));
                        return TALOS_RT_OK;
                      });
                });
            if (status == TALOS_RT_OK) {
              path->detached = 1;
              if (detach->detached && path->detachedValue) {
                TALOS_RT_TRY {
                  detach->detached->push_back(path->detachedValue);
                }
                TALOS_RT_CATCH(const std::bad_alloc &) {
                  return TALOS_RT_OUT_OF_MEMORY;
                }
              }
            }
            return status;
          },
          &detach);
      if (status != TALOS_RT_OK)
        return status;
    }
    header.referenceCount = retained;
    header.referenceIndex = nullptr;
    header.referenceIndexCapacity = 0;
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status
talos_rt_v1_container_delete(talos_rt_object_v1 *container) {
  if (!container)
    return TALOS_RT_OK;
  if (talos_rt_managed_value_mutation_masked(container))
    return TALOS_RT_OK;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(container, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  std::vector<uint8_t> removedSequential;
  std::vector<uint8_t> removedAssoc;
  ContainerHeader assocSnapshot{};
  bool trackChildren =
      snapshot.size != 0 && holdsContainers(snapshot.element->trace);
  if (trackChildren) {
    if (snapshot.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
      status = snapshotAssocEntries(container, assocSlotStride(snapshot.element),
                                    assocSnapshot, removedAssoc);
    else
      status = snapshotValues(container, snapshot, removedSequential);
    if (status != TALOS_RT_OK)
      return status;
  }
  DetachedWatches detachedWatches{container};
  struct DeleteState {
    std::vector<talos_rt_object_v1 *> *detached;
    bool hadElements = false;
  } state{&detachedWatches.detached};
  status = talos_rt_managed_object_access(
      container, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *state = static_cast<DeleteState *>(opaque);
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        talos_rt_status references =
            header->kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY
                ? detachAllAssocReferences(
                      reinterpret_cast<talos_rt_object_v1 *>(object), *header,
                      state->detached)
                : mutateSequentialReferences(
                      reinterpret_cast<talos_rt_object_v1 *>(object), *header,
                      SequentialReferenceMutation::Clear, 0, state->detached);
        if (references != TALOS_RT_OK)
          return references;
        bool changed = header->size != 0;
        state->hadElements = changed;
        // IEEE 1800-2023 7.9.2 and 7.9.11: delete() removes every element,
        // but an associative array's default is not an element and keeps
        // supplying nonexistent-element reads.
        header->buffer = nullptr;
        header->ordered = nullptr;
        header->size = 0;
        header->capacity = 0;
        header->head = 0;
        if (changed)
          ++header->epoch;
        return TALOS_RT_OK;
      },
      &state);
  detachedWatches.flush();
  if (status == TALOS_RT_OK && trackChildren) {
    talos_rt_context *context = talos_rt_managed_object_context(container);
    if (snapshot.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY) {
      uint64_t slotStride = assocSlotStride(snapshot.element);
      uint64_t valueOffset = assocValueOffset(snapshot.element);
      for (uint64_t index = 0; index != assocSnapshot.size; ++index)
        setTracedContainerParents(
            context, removedAssoc.data() + index * slotStride + valueOffset,
            snapshot.element->trace, nullptr);
    } else {
      uint64_t stride = elementStride(snapshot.element);
      for (uint64_t offset = 0; offset != removedSequential.size();
           offset += stride)
        setTracedContainerParents(context, removedSequential.data() + offset,
                                  snapshot.element->trace, nullptr);
    }
  }
  return state.hadElements
             ? finishQueueMutation(container, snapshot.isMailbox, status)
             : status;
}

/// Whether a put has to wait: an earlier one does, or the messages not kept for
/// blocked gets fill the queue. Without waiters this is queueIsFull.
static bool mailboxIsFull(const ContainerHeader &header,
                          const MailboxView &view) {
  return header.kind == TALOS_RT_CONTAINER_QUEUE &&
         (view.putPending ||
          header.size - std::min(header.size, view.position) >=
              queueElementLimit(header.bound));
}

static talos_rt_status queuePushImpl(talos_rt_gc_lane_v1 *lane,
                                     talos_rt_object_v1 *queue, uint32_t front,
                                     const void *value, const void *unknown,
                                     uint32_t *outInserted,
                                     const MailboxView &view = {}) {
  if (!lane || !queue || front > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  if (outInserted)
    *outInserted = 0;
  auto *context = talos_rt_managed_lane_context(lane);
  ContainerHeader snapshot;
  bool slow = false, inserted = false, mailbox = false;
  bool watched;
  talos_rt_status status = mutateContainerHeader(
      lane, queue, watched, [&](ContainerHeader &header) -> talos_rt_status {
        if (header.kind != TALOS_RT_CONTAINER_QUEUE)
          return TALOS_RT_INVALID_ARGUMENT;
        if (mailboxIsFull(header, view))
          return TALOS_RT_OK;
        // Messages kept for blocked gets may take the queue over its bound.
        if (!front && !queueIsFull(header)) {
          bool appended = false;
          bool realSignOnly = false;
          if (auto stored = writePlainSequentialSlot(lane, header, header.size,
                                                     true, value, unknown, 0u,
                                                     appended, realSignOnly)) {
            inserted = *stored == TALOS_RT_OK;
            mailbox = header.isMailbox;
            return *stored;
          }
        }
        snapshot = header;
        slow = true;
        return TALOS_RT_OK;
      });
  if (inserted && outInserted)
    *outInserted = 1;
  if (status != TALOS_RT_OK || (!slow && (!inserted || (!watched && !mailbox))))
    return status;
  ScopedManagedRoot ownerRoot(lane, &queue);
  if (ownerRoot.getStatus() != TALOS_RT_OK)
    return ownerRoot.getStatus();
  if (!slow)
    return finishQueueMutation(queue, mailbox, status);
  // The access below rechecks the capacity under the object lock.
  if (snapshot.capacity <= snapshot.size) {
    status = ensureCapacity(lane, queue, snapshot.size + 1);
    if (status != TALOS_RT_OK)
      return status;
  }
  std::vector<uint8_t> prepared;
  status = prepareElementValue(lane, context, snapshot.element, value, unknown,
                               prepared);
  if (status != TALOS_RT_OK)
    return status;
  struct Push {
    uint32_t front;
    const std::vector<uint8_t> *value;
    uint32_t *inserted;
    const MailboxView *view;
    bool pushed = false;
  } push{front, &prepared, outInserted, &view};
  status = talos_rt_managed_object_access(
      queue, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        auto *push = static_cast<Push *>(opaque);
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->kind != TALOS_RT_CONTAINER_QUEUE)
          return TALOS_RT_INVALID_ARGUMENT;
        // A competing producer may fill the bounded FIFO after the optimistic
        // snapshot above. That is a normal failed try_put, not a lifecycle
        // error; leave `inserted` clear and report success to the runtime ABI.
        if (mailboxIsFull(*header, *push->view))
          return TALOS_RT_OK;
        if (header->size >= header->capacity)
          return TALOS_RT_INVALID_LIFECYCLE;
        if (push->front) {
          talos_rt_status references = mutateSequentialReferences(
              reinterpret_cast<talos_rt_object_v1 *>(object), *header,
              SequentialReferenceMutation::Insert, 0);
          if (references != TALOS_RT_OK)
            return references;
          header->head = (header->head - 1) & (header->capacity - 1);
        }
        uint64_t physical =
            push->front ? header->head : physicalIndex(*header, header->size);
        uint64_t stride = elementStride(header->element);
        talos_rt_status status =
            accessSequentialStorage(*header, [&](uint8_t *data, uint64_t size) {
              uint64_t offset = physical * stride;
              if (offset > size || stride > size - offset)
                return TALOS_RT_INVALID_HANDLE;
              std::memcpy(data + offset, push->value->data(),
                          static_cast<size_t>(stride));
              return TALOS_RT_OK;
            });
        if (status == TALOS_RT_OK) {
          ++header->size;
          ++header->epoch;
          push->pushed = true;
          if (push->inserted)
            *push->inserted = 1;
        }
        return status;
      },
      &push);
  if (status == TALOS_RT_OK && push.pushed &&
      holdsContainers(snapshot.element->trace))
    setTracedContainerParents(context, prepared.data(), snapshot.element->trace,
                              queue);
  return push.pushed ? finishQueueMutation(queue, snapshot.isMailbox, status)
                     : status;
}

extern "C" talos_rt_status
talos_rt_v1_queue_push(talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *queue,
                       uint32_t front, const void *value, const void *unknown) {
  return queuePushImpl(lane, queue, front, value, unknown, nullptr);
}

extern "C" talos_rt_status
talos_rt_v1_mailbox_try_put(talos_rt_gc_lane_v1 *lane,
                            talos_rt_object_v1 *mailbox, const void *value,
                            const void *unknown, uint32_t *outSuccess) {
  if (!outSuccess)
    return TALOS_RT_INVALID_ARGUMENT;
  *outSuccess = 0;

  ScopedManagedRoot receiverRoot(lane, &mailbox);
  if (receiverRoot.getStatus() != TALOS_RT_OK)
    return receiverRoot.getStatus();
  talos_rt_object_v1 *payload = nullptr;
  talos_rt_status payloadStatus = talos_rt_builtin_class_payload(
      mailbox, BuiltinClassKind::Mailbox, &payload);
  if (payloadStatus != TALOS_RT_OK)
    return payloadStatus;
  if (talos_rt_status refused = checkPostponedChange(payload, kChangesMailbox);
      refused != TALOS_RT_OK)
    return refused;

  return queuePushImpl(
      lane, payload, 0, value, unknown, outSuccess,
      talos_rt_mailbox_operation_view(mailbox, TALOS_RT_WAIT_MAILBOX_NOT_FULL));
}

extern "C" talos_rt_status talos_rt_v1_mailbox_try_put_checked(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *mailbox, const void *value,
    uint64_t valueSize, const void *unknown, uint64_t unknownSize,
    uint32_t *outSuccess) {
  talos_rt_object_v1 *payload = nullptr;
  talos_rt_status payloadStatus = talos_rt_builtin_class_payload(
      mailbox, BuiltinClassKind::Mailbox, &payload);
  if (payloadStatus != TALOS_RT_OK)
    return payloadStatus;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(payload, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  bool fourState = (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
  if (!value || valueSize < snapshot.element->value_size ||
      (fourState && (!unknown || unknownSize < snapshot.element->value_size)) ||
      (!fourState && (unknown || unknownSize != 0)))
    return TALOS_RT_INVALID_ARGUMENT;
  return talos_rt_v1_mailbox_try_put(lane, mailbox, value, unknown, outSuccess);
}

extern "C" talos_rt_status talos_rt_v1_mailbox_num(talos_rt_object_v1 *mailbox,
                                                   uint32_t *outCount) {

  if (!outCount)
    return TALOS_RT_INVALID_ARGUMENT;
  *outCount = 0;
  talos_rt_object_v1 *object = mailbox;
  talos_rt_status payloadStatus = talos_rt_builtin_class_payload(
      mailbox, BuiltinClassKind::Mailbox, &mailbox);
  if (payloadStatus != TALOS_RT_OK)
    return payloadStatus;

  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(mailbox, snapshot);
  if (status != TALOS_RT_OK || snapshot.kind != TALOS_RT_CONTAINER_QUEUE)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  if (snapshot.size > UINT32_MAX)
    return TALOS_RT_INVALID_LIFECYCLE;
  // A message kept for a blocked get has left the mailbox.
  if (snapshot.size != 0)
    if (talos_rt_context *context = talos_rt_managed_object_context(object)) {
      std::unique_lock<TalosContextMutex> lock(context->mutex);
      if (!context->mailboxWaiters.empty())
        snapshot.size -= std::min(
            snapshot.size, talos_rt_mailbox_view(
                               context, object, TALOS_RT_WAIT_MAILBOX_NOT_EMPTY)
                               .position);
    }
  *outCount = static_cast<uint32_t>(snapshot.size);
  return TALOS_RT_OK;
}

void talos_rt_mailbox_message_returned(talos_rt_object_v1 *mailbox) {
  talos_rt_object_v1 *payload = nullptr;
  if (talos_rt_builtin_class_payload(mailbox, BuiltinClassKind::Mailbox,
                                     &payload) == TALOS_RT_OK)
    (void)finishQueueMutation(payload, /*mailbox=*/true, TALOS_RT_OK);
}

talos_rt_status talos_rt_mailbox_wait_ready(talos_rt_context *context,
                                            talos_rt_object_v1 *mailbox,
                                            uint32_t kind, uint64_t sequence,
                                            bool &ready) {
  ready = false;
  talos_rt_object_v1 *payload = nullptr;
  talos_rt_status payloadStatus = talos_rt_builtin_class_payload(
      mailbox, BuiltinClassKind::Mailbox, &payload);
  if (payloadStatus != TALOS_RT_OK)
    return payloadStatus;

  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(payload, snapshot);
  if (status != TALOS_RT_OK || snapshot.kind != TALOS_RT_CONTAINER_QUEUE)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  if (kind > TALOS_RT_WAIT_MAILBOX_PEEK)
    return TALOS_RT_INVALID_ARGUMENT;
  // IEEE 1800-2023 15.4.5: the waiting queue is FIFO.
  if (kind == TALOS_RT_WAIT_MAILBOX_NOT_FULL) {
    MailboxView view = talos_rt_mailbox_view(context, mailbox, kind, sequence);
    ready = !mailboxIsFull(snapshot, view);
    return TALOS_RT_OK;
  }
  if (snapshot.size == 0)
    return TALOS_RT_OK;
  MailboxView view = talos_rt_mailbox_view(context, mailbox, kind, sequence,
                                           /*limit=*/snapshot.size);
  ready = view.position < snapshot.size &&
          (kind == TALOS_RT_WAIT_MAILBOX_PEEK || !view.peekPending);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_queue_pop(talos_rt_object_v1 *queue,
                                                 uint32_t front, void *outValue,
                                                 void *outUnknown,
                                                 uint32_t *outPresent) {
  if (front > 1 || !outValue || !outPresent)
    return TALOS_RT_INVALID_ARGUMENT;
  *outPresent = 0;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(queue, snapshot);
  if (status != TALOS_RT_OK || snapshot.kind != TALOS_RT_CONTAINER_QUEUE)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  if (talos_rt_managed_value_mutation_masked(queue))
    return TALOS_RT_OK;
  if (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) {
    if (!outUnknown)
      return TALOS_RT_INVALID_ARGUMENT;
  }
  initializeElementDefault(snapshot.element, outValue, outUnknown);
  DetachedWatches detachedWatches{queue};
  struct Pop {
    uint32_t front;
    void *value;
    void *unknown;
    uint32_t *present;
    std::vector<talos_rt_object_v1 *> *detached;
  } pop{front, outValue, outUnknown, outPresent, &detachedWatches.detached};
  status = talos_rt_managed_object_access(
      queue, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        auto *pop = static_cast<Pop *>(opaque);
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->kind != TALOS_RT_CONTAINER_QUEUE)
          return TALOS_RT_INVALID_ARGUMENT;
        if (header->size == 0)
          return TALOS_RT_OK;
        uint64_t logical = pop->front ? 0 : header->size - 1;
        talos_rt_status references = mutateSequentialReferences(
            reinterpret_cast<talos_rt_object_v1 *>(object), *header,
            SequentialReferenceMutation::Erase, logical, pop->detached);
        if (references != TALOS_RT_OK)
          return references;
        uint64_t stride = elementStride(header->element);
        talos_rt_status status =
            accessSequentialStorage(*header, [&](uint8_t *data, uint64_t size) {
              uint64_t offset = physicalIndex(*header, logical) * stride;
              if (offset > size || stride > size - offset)
                return TALOS_RT_INVALID_HANDLE;
              std::memcpy(pop->value, data + offset,
                          static_cast<size_t>(header->element->value_size));
              if (header->element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
                std::memcpy(pop->unknown,
                            data + offset + header->element->value_size,
                            static_cast<size_t>(header->element->value_size));
              std::memset(data + offset, 0, static_cast<size_t>(stride));
              return TALOS_RT_OK;
            });
        if (status == TALOS_RT_OK) {
          if (pop->front)
            header->head = (header->head + 1) & (header->capacity - 1);
          --header->size;
          ++header->epoch;
          *pop->present = 1;
        }
        return status;
      },
      &pop);
  detachedWatches.flush();
  if (status == TALOS_RT_OK && *outPresent &&
      holdsContainers(snapshot.element->trace))
    setTracedContainerParents(talos_rt_managed_object_context(queue),
                              static_cast<const uint8_t *>(outValue),
                              snapshot.element->trace, nullptr);
  return *outPresent ? finishQueueMutation(queue, snapshot.isMailbox, status)
                     : status;
}

static talos_rt_status mailboxPeek(talos_rt_object_v1 *mailbox,
                                   uint64_t position, void *outValue,
                                   void *outUnknown, uint32_t *outPresent);

extern "C" talos_rt_status
talos_rt_v1_mailbox_try_peek(talos_rt_object_v1 *mailbox, void *outValue,
                             void *outUnknown, uint32_t *outPresent) {

  if (!outValue || !outPresent)
    return TALOS_RT_INVALID_ARGUMENT;
  *outPresent = 0;
  MailboxView view =
      talos_rt_mailbox_operation_view(mailbox, TALOS_RT_WAIT_MAILBOX_PEEK);
  return mailboxPeek(mailbox, view.position, outValue, outUnknown, outPresent);
}

static talos_rt_status mailboxPeek(talos_rt_object_v1 *mailbox,
                                   uint64_t position, void *outValue,
                                   void *outUnknown, uint32_t *outPresent) {
  talos_rt_status payloadStatus = talos_rt_builtin_class_payload(
      mailbox, BuiltinClassKind::Mailbox, &mailbox);
  if (payloadStatus != TALOS_RT_OK)
    return payloadStatus;

  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(mailbox, snapshot);
  if (status != TALOS_RT_OK || snapshot.kind != TALOS_RT_CONTAINER_QUEUE)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  if ((snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) && !outUnknown)
    return TALOS_RT_INVALID_ARGUMENT;
  initializeElementDefault(snapshot.element, outValue, outUnknown);
  struct Peek {
    uint64_t position;
    void *value;
    void *unknown;
    uint32_t *present;
  } peek{position, outValue, outUnknown, outPresent};
  return talos_rt_managed_object_access(
      mailbox, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        auto *peek = static_cast<Peek *>(opaque);
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->kind != TALOS_RT_CONTAINER_QUEUE)
          return TALOS_RT_INVALID_ARGUMENT;
        if (header->size <= peek->position)
          return TALOS_RT_OK;
        uint64_t stride = elementStride(header->element);
        talos_rt_status status =
            accessSequentialStorage(*header, [&](uint8_t *data, uint64_t size) {
              uint64_t offset = physicalIndex(*header, peek->position) * stride;
              if (offset > size || stride > size - offset)
                return TALOS_RT_INVALID_HANDLE;
              std::memcpy(peek->value, data + offset,
                          static_cast<size_t>(header->element->value_size));
              if (header->element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
                std::memcpy(peek->unknown,
                            data + offset + header->element->value_size,
                            static_cast<size_t>(header->element->value_size));
              return TALOS_RT_OK;
            });
        if (status == TALOS_RT_OK)
          *peek->present = 1;
        return status;
      },
      &peek);
}

static talos_rt_status verifyMailboxOutputBuffers(talos_rt_object_v1 *mailbox,
                                                  void *outValue,
                                                  uint64_t valueSize,
                                                  void *outUnknown,
                                                  uint64_t unknownSize) {
  talos_rt_status payloadStatus = talos_rt_builtin_class_payload(
      mailbox, BuiltinClassKind::Mailbox, &mailbox);
  if (payloadStatus != TALOS_RT_OK)
    return payloadStatus;

  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(mailbox, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  bool fourState = (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
  if (!outValue || valueSize < snapshot.element->value_size ||
      (fourState &&
       (!outUnknown || unknownSize < snapshot.element->value_size)) ||
      (!fourState && (outUnknown || unknownSize != 0)))
    return TALOS_RT_INVALID_ARGUMENT;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_mailbox_try_peek_checked(
    talos_rt_object_v1 *mailbox, void *outValue, uint64_t valueSize,
    void *outUnknown, uint64_t unknownSize, uint32_t *outPresent) {
  talos_rt_status status = verifyMailboxOutputBuffers(
      mailbox, outValue, valueSize, outUnknown, unknownSize);
  return status == TALOS_RT_OK ? talos_rt_v1_mailbox_try_peek(
                                     mailbox, outValue, outUnknown, outPresent)
                               : status;
}

extern "C" talos_rt_status
talos_rt_v1_mailbox_try_get(talos_rt_object_v1 *mailbox, void *outValue,
                            void *outUnknown, uint32_t *outPresent) {
  if (!outValue || !outPresent)
    return TALOS_RT_INVALID_ARGUMENT;
  MailboxView view =
      talos_rt_mailbox_operation_view(mailbox, TALOS_RT_WAIT_MAILBOX_NOT_EMPTY);
  talos_rt_object_v1 *payload = nullptr;
  talos_rt_status payloadStatus = talos_rt_builtin_class_payload(
      mailbox, BuiltinClassKind::Mailbox, &payload);
  if (payloadStatus != TALOS_RT_OK)
    return payloadStatus;
  if (talos_rt_status refused = checkPostponedChange(payload, kChangesMailbox);
      refused != TALOS_RT_OK)
    return refused;
  if (view.position == 0 && !view.peekPending)
    return talos_rt_v1_queue_pop(payload, 1, outValue, outUnknown, outPresent);

  talos_rt_status status =
      mailboxPeek(mailbox, view.position, outValue, outUnknown, outPresent);
  if (status != TALOS_RT_OK || !*outPresent)
    return status;
  if (view.peekPending) {
    // A blocked peek has yet to read this message (IEEE 1800-2023 15.4.7).
    // Until it has, the message is not available to a later get.
    ContainerHeader snapshot;
    status = snapshotHeader(payload, snapshot);
    if (status == TALOS_RT_OK)
      initializeElementDefault(snapshot.element, outValue, outUnknown);
    *outPresent = 0;
    return status;
  }
  return talos_rt_v1_queue_delete_index(payload,
                                        static_cast<int64_t>(view.position));
}

extern "C" talos_rt_status talos_rt_v1_mailbox_try_get_checked(
    talos_rt_object_v1 *mailbox, void *outValue, uint64_t valueSize,
    void *outUnknown, uint64_t unknownSize, uint32_t *outPresent) {
  talos_rt_status status = verifyMailboxOutputBuffers(
      mailbox, outValue, valueSize, outUnknown, unknownSize);
  return status == TALOS_RT_OK ? talos_rt_v1_mailbox_try_get(
                                     mailbox, outValue, outUnknown, outPresent)
                               : status;
}

extern "C" talos_rt_status talos_rt_v1_queue_insert(talos_rt_gc_lane_v1 *lane,
                                                    talos_rt_object_v1 *queue,
                                                    int64_t index,
                                                    const void *value,
                                                    const void *unknown) {
  if (!lane || !queue)
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_managed_object_context(queue) !=
      talos_rt_managed_lane_context(lane))
    return TALOS_RT_INVALID_HANDLE;
  if (talos_rt_managed_value_mutation_masked(queue))
    return TALOS_RT_OK;
  if (index < 0)
    return TALOS_RT_OK;
  ScopedManagedRoot ownerRoot(lane, &queue);
  if (ownerRoot.getStatus() != TALOS_RT_OK)
    return ownerRoot.getStatus();
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(queue, snapshot);
  if (status != TALOS_RT_OK || snapshot.kind != TALOS_RT_CONTAINER_QUEUE)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  if (static_cast<uint64_t>(index) > snapshot.size || queueIsFull(snapshot))
    return TALOS_RT_OK;
  // The access below rechecks the capacity under the object lock.
  if (snapshot.capacity <= snapshot.size) {
    status = ensureCapacity(lane, queue, snapshot.size + 1);
    if (status != TALOS_RT_OK)
      return status;
  }
  std::vector<uint8_t> prepared;
  status = prepareElementValue(lane, talos_rt_managed_object_context(queue),
                               snapshot.element, value, unknown, prepared);
  if (status != TALOS_RT_OK)
    return status;
  struct Insert {
    uint64_t index;
    const std::vector<uint8_t> *value;
  } insert{static_cast<uint64_t>(index), &prepared};
  status = talos_rt_managed_object_access(
      queue, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        auto *insert = static_cast<Insert *>(opaque);
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->kind != TALOS_RT_CONTAINER_QUEUE ||
            insert->index > header->size || header->size >= header->capacity)
          return TALOS_RT_INVALID_LIFECYCLE;
        talos_rt_status references = mutateSequentialReferences(
            reinterpret_cast<talos_rt_object_v1 *>(object), *header,
            SequentialReferenceMutation::Insert, insert->index);
        if (references != TALOS_RT_OK)
          return references;
        uint64_t stride = elementStride(header->element);
        talos_rt_status status =
            accessSequentialStorage(*header, [&](uint8_t *data, uint64_t size) {
              if (size < header->capacity * stride)
                return TALOS_RT_INVALID_HANDLE;
              auto slot = [&](uint64_t logical) {
                return data + physicalIndex(*header, logical) * stride;
              };
              if (insert->index < header->size - insert->index) {
                header->head = (header->head - 1) & (header->capacity - 1);
                for (uint64_t i = 0; i < insert->index; ++i)
                  std::memcpy(slot(i), slot(i + 1), stride);
              } else {
                for (uint64_t i = header->size; i > insert->index; --i)
                  std::memcpy(slot(i), slot(i - 1), stride);
              }
              std::memcpy(slot(insert->index), insert->value->data(), stride);
              return TALOS_RT_OK;
            });
        if (status == TALOS_RT_OK) {
          ++header->size;
          ++header->epoch;
        }
        return status;
      },
      &insert);
  if (status == TALOS_RT_OK && holdsContainers(snapshot.element->trace))
    setTracedContainerParents(talos_rt_managed_object_context(queue),
                              prepared.data(), snapshot.element->trace, queue);
  return finishQueueMutation(queue, snapshot.isMailbox, status);
}

namespace {
struct QueueReadResult {
  void *value;
  uint64_t valueSize;
  void *unknown;
  uint64_t unknownSize;
};

struct ErasedElementCopy {
  const talos_rt_trace_layout_v1 *trace = nullptr;
  uint8_t *bytes = nullptr;
};

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static talos_rt_status
captureErasedElement(const talos_rt_trace_layout_v1 *trace, const uint8_t *slot,
                     uint64_t stride, ErasedElementCopy &out) {
  if (!holdsContainers(trace))
    return TALOS_RT_OK;
  uint8_t *copy =
      static_cast<uint8_t *>(std::malloc(static_cast<size_t>(stride)));
  if (!copy)
    return TALOS_RT_OUT_OF_MEMORY;
  std::memcpy(copy, slot, static_cast<size_t>(stride));
  out.trace = trace;
  out.bytes = copy;
  return TALOS_RT_OK;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noinline))
#endif
static void releaseErasedElement(talos_rt_object_v1 *queue,
                                 ErasedElementCopy &erased, bool clearParents) {
  if (!erased.bytes)
    return;
  if (clearParents && erased.trace)
    setTracedContainerParents(talos_rt_managed_object_context(queue),
                              erased.bytes, erased.trace, nullptr);
  std::free(erased.bytes);
  erased.bytes = nullptr;
}

// A SystemVerilog pop returns the old element and removes its identity.
// Shift the shorter side of the ring. Both endpoints take constant time
// for the slot movement (1800-2023 7.10.2.4--5 and 7.10.3).
talos_rt_status eraseQueueIndex(talos_rt_object_v1 *queue, int64_t index,
                                const QueueReadResult *result) {
  auto read = [&] {
    return talos_rt_v1_container_read_checked(
        queue, index, result->value, result->valueSize, result->unknown,
        result->unknownSize);
  };
  // Typed reads leave the caller's default intact for a null (empty) queue.
  if (!queue || index < 0 || talos_rt_managed_value_mutation_masked(queue))
    return result ? read() : TALOS_RT_OK;

  DetachedWatches detachedWatches{queue};
  bool mailbox = false, erased = false;
  ErasedElementCopy erasedCopy;
  auto status = withContainerHeader(
      queue, [&](ContainerHeader &header) -> talos_rt_status {
        if (header.kind != TALOS_RT_CONTAINER_QUEUE)
          return TALOS_RT_INVALID_ARGUMENT;
        mailbox = header.isMailbox;
        const auto *element = header.element;
        bool fourState = element->flags & TALOS_RT_ELEMENT_FOUR_STATE;
        if (result &&
            (result->valueSize < element->value_size ||
             fourState != (result->unknown != nullptr) ||
             (fourState && result->unknownSize < element->value_size)))
          return TALOS_RT_INVALID_ARGUMENT;
        if (uint64_t(index) >= header.size) {
          if (result)
            initializeElementDefault(element, result->value, result->unknown);
          return TALOS_RT_OK;
        }
        uint64_t stride = elementStride(element);
        auto copyResult = [&](const uint8_t *slot) {
          std::memcpy(result->value, slot, element->value_size);
          if (fourState)
            std::memcpy(result->unknown, slot + element->value_size,
                        element->value_size);
        };
        // A ref detach can fail. Capture the result first in this case and
        // keep the header locked until the same logical slot is removed.
        bool captured = result && header.referenceCount;
        if (captured) {
          auto status = accessSequentialStorage(
              header, [&](uint8_t *data, uint64_t size) {
                if (stride > size / header.capacity)
                  return TALOS_RT_INVALID_HANDLE;
                copyResult(data + physicalIndex(header, index) * stride);
                return TALOS_RT_OK;
              });
          if (status != TALOS_RT_OK) {
            initializeElementDefault(element, result->value, result->unknown);
            return status;
          }
        }
        auto refs = mutateSequentialReferences(
            queue, header, SequentialReferenceMutation::Erase, index,
            &detachedWatches.detached);
        if (refs != TALOS_RT_OK)
          return refs;
        auto removed =
            accessSequentialStorage(header, [&](uint8_t *data, uint64_t size) {
              if (stride > size / header.capacity)
                return TALOS_RT_INVALID_HANDLE;
              auto slot = [&](uint64_t logical) {
                return data + physicalIndex(header, logical) * stride;
              };
              if (result && !captured)
                copyResult(slot(index));
              if (element->trace) {
                auto copyStatus = captureErasedElement(
                    element->trace, slot(index), stride, erasedCopy);
                if (copyStatus != TALOS_RT_OK)
                  return copyStatus;
              }
              uint64_t last = header.size - 1;
              if (uint64_t(index) < last - uint64_t(index)) {
                for (uint64_t i = index; i > 0; --i)
                  std::memcpy(slot(i), slot(i - 1), stride);
                std::memset(slot(0), 0, stride);
                header.head = (header.head + 1) & (header.capacity - 1);
              } else {
                for (uint64_t i = index; i < last; ++i)
                  std::memcpy(slot(i), slot(i + 1), stride);
                std::memset(slot(last), 0, stride);
              }
              return TALOS_RT_OK;
            });
        if (removed == TALOS_RT_OK) {
          --header.size;
          ++header.epoch;
          erased = true;
        } else if (result && !captured) {
          initializeElementDefault(element, result->value, result->unknown);
        }
        return removed;
      });
  detachedWatches.flush();
  if (erasedCopy.bytes)
    releaseErasedElement(queue, erasedCopy, status == TALOS_RT_OK && erased);
  return erased ? finishQueueMutation(queue, mailbox, status) : status;
}
} // namespace

extern "C" talos_rt_status
talos_rt_v1_queue_delete_index(talos_rt_object_v1 *queue, int64_t index) {
  return eraseQueueIndex(queue, index, nullptr);
}

extern "C" talos_rt_status
talos_rt_v1_queue_read_delete_checked(talos_rt_object_v1 *queue, int64_t index,
                                      void *value, uint64_t valueSize,
                                      void *unknown, uint64_t unknownSize) {
  if (!value || ((unknown == nullptr) != (unknownSize == 0)))
    return TALOS_RT_INVALID_ARGUMENT;
  QueueReadResult result{value, valueSize, unknown, unknownSize};
  return eraseQueueIndex(queue, index, &result);
}

extern "C" talos_rt_status
talos_rt_v1_assoc_create(talos_rt_gc_lane_v1 *lane,
                         const talos_rt_element_type_v1 *elementType,
                         talos_rt_assoc_key_kind_v1 keyKind, uint64_t keyWidth,
                         talos_rt_object_v1 **outArray) {
  return initializeAssoc(lane, elementType, keyKind, keyWidth, outArray);
}

static void warnIgnoredAssocKey() {
  std::fputs("warning: associative array operation ignored because the key "
             "contains X or Z bits\n",
             stderr);
}

static talos_rt_status warnMissingAssocKey(talos_rt_context *context,
                                           const char *location,
                                           uint32_t site) {
  if (!context)
    return TALOS_RT_INVALID_HANDLE;
  // The array is locked. Other arrays can share the site, so publish a
  // page once and let only the first reader that sets the bit warn (7.8.6).
  using Page = talos_rt_context::AssocReadPage;
  auto &pages = context->warnedAssocReads;
  auto *head = pages.load(std::memory_order_acquire);
  const uint32_t index = site / Page::size;
  Page *page;
  for (;;) {
    page = head;
    while (page && page->index != index)
      page = page->next;
    if (page)
      break;
    page = new (std::nothrow) Page{index, {}, head};
    if (!page)
      return TALOS_RT_OUT_OF_MEMORY;
    if (pages.compare_exchange_strong(head, page, std::memory_order_acq_rel))
      break;
    delete page;
  }
  auto &word = page->words[site % Page::size / 64];
  uint64_t mask = uint64_t{1} << (site % 64);
  if ((word.load(std::memory_order_relaxed) & mask) ||
      (word.fetch_or(mask, std::memory_order_relaxed) & mask))
    return TALOS_RT_OK;
  const char *column = std::strrchr(location, ':');
  int length = column ? static_cast<int>(column - location) : -1;
  std::fprintf(stderr,
               "warning: %.*s: reading nonexistent associative array entry\n",
               length, location);
  return TALOS_RT_OK;
}

static talos_rt_status assocKeyExists(talos_rt_object_v1 *array,
                                      const NormalizedAssocKey &key,
                                      uint32_t &result) {
  result = 0;
  struct Exists {
    const NormalizedAssocKey *key;
    uint32_t *result;
  } exists{&key, &result};
  return talos_rt_managed_object_access(
      array, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        auto *exists = static_cast<Exists *>(opaque);
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY ||
            !header->buffer)
          return header->kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY
                     ? TALOS_RT_OK
                     : TALOS_RT_INVALID_ARGUMENT;
        return accessBuffer(header->buffer, [&](uint8_t *data, uint64_t size) {
          *exists->result =
              findAssocSlot(*header, data, size, *exists->key).has_value();
          return TALOS_RT_OK;
        });
      },
      &exists);
}

// Make the array's own copy of an element key: a one-element array of the
// key type, whose write deep-copies the key's dynamic members (IEEE 1800-2023
// 7.8.5 indices are values).
static talos_rt_status createAssocKeyBox(talos_rt_gc_lane_v1 *lane,
                                         const ContainerHeader &header,
                                         const talos_rt_assoc_key_v1 *key,
                                         talos_rt_object_v1 **outBox) {
  const talos_rt_element_type_v1 *element = header.associativeKey.element;
  ValueRootEnvironment keyRoots{talos_rt_managed_lane_context(lane),
                                static_cast<uint8_t *>(key->value_data), 1,
                                elementStride(element), element};
  ScopedValueRoots keyRoot(lane, &keyRoots);
  if (keyRoot.getStatus() != TALOS_RT_OK)
    return keyRoot.getStatus();
  // A four-state key passed without its unknown plane has no X or Z bits.
  std::vector<uint8_t> known;
  const void *unknown = key->unknown_data;
  if ((element->flags & TALOS_RT_ELEMENT_FOUR_STATE) && !unknown) {
    TALOS_RT_TRY { known.assign(static_cast<size_t>(element->value_size), 0); }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    unknown = known.data();
  }
  talos_rt_status status = initializeContainer(
      lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, element, 1, 0, outBox);
  if (status != TALOS_RT_OK)
    return status;
  return talos_rt_v1_container_write_element(lane, *outBox, 0, nullptr,
                                             key->value_data, unknown, 0, 0);
}

extern "C" talos_rt_status
talos_rt_v1_assoc_exists(talos_rt_object_v1 *array,
                         const talos_rt_assoc_key_v1 *key,
                         uint32_t *outExists) {
  if (!array || !outExists)
    return TALOS_RT_INVALID_ARGUMENT;
  *outExists = 0;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(array, snapshot);
  if (status != TALOS_RT_OK ||
      snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  NormalizedAssocKey normalized;
  status = normalizeAssocKey(talos_rt_managed_object_context(array), snapshot,
                             key, normalized);
  if (status != TALOS_RT_OK)
    return status;
  if (normalized.ignored) {
    warnIgnoredAssocKey();
    return TALOS_RT_OK;
  }
  return assocKeyExists(array, normalized, *outExists);
}

extern "C" talos_rt_status
talos_rt_v1_assoc_key_info(talos_rt_object_v1 *array,
                           talos_rt_assoc_key_kind_v1 *outKind,
                           uint64_t *outWidth) {
  if (!array || !outKind || !outWidth)
    return TALOS_RT_INVALID_ARGUMENT;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(array, snapshot);
  if (status != TALOS_RT_OK ||
      snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  *outKind = snapshot.keyKind;
  *outWidth = snapshot.keyWidth;
  return TALOS_RT_OK;
}

extern "C" uint32_t talos_rt_v1_assoc_has_default(talos_rt_object_v1 *array) {
  ContainerHeader snapshot;
  return array && snapshotHeader(array, snapshot) == TALOS_RT_OK &&
         snapshot.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY &&
         snapshot.hasDefault;
}

/// Where a read that supplies its own value for a missing entry tells whether
/// the array had an entry or a default of its own, and its source location for
/// the warning, or none for a quiet read (IEEE 1800-2023 7.8.6, 7.9.11).
struct AssocPresence {
  uint32_t *present;
  const char *location;
  explicit operator bool() const { return present; }
};

// Generated reads use the presence argument for their source location.
// A hit never touches the location or the warning set (7.8.6).
template <bool WarnMissing, typename Result>
static talos_rt_status readAssocElement(talos_rt_object_v1 *array,
                                        const talos_rt_assoc_key_v1 *key,
                                        void *outValue, void *outUnknown,
                                        Result result, uint32_t site = 0) {
  if (!array || !outValue || !result)
    return TALOS_RT_INVALID_ARGUMENT;
  constexpr bool hasSite = std::is_same_v<Result, const char *>;
  constexpr bool countsDefault = std::is_same_v<Result, AssocPresence>;
  if constexpr (countsDefault)
    *result.present = 0;
  else if constexpr (!hasSite)
    *result = 0;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(array, snapshot);
  if (status != TALOS_RT_OK ||
      snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  if (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) {
    if (!outUnknown)
      return TALOS_RT_INVALID_ARGUMENT;
  }
  initializeElementDefault(snapshot.element, outValue, outUnknown);
  NormalizedAssocKey normalized;
  auto *context = talos_rt_managed_object_context(array);
  status = normalizeAssocKey(context, snapshot, key, normalized);
  if (status != TALOS_RT_OK)
    return status;
  // IEEE 1800-2023 7.8.6: an X or Z key reads the nonexistent-entry value,
  // which is the user-specified default (7.9.11) without a warning when one
  // exists.
  if (normalized.ignored && !snapshot.hasDefault) {
    bool warns = WarnMissing;
    if constexpr (countsDefault)
      warns = result.location != nullptr;
    if (warns)
      warnIgnoredAssocKey();
    return TALOS_RT_OK;
  }
  struct Read {
    NormalizedAssocKey key;
    void *value;
    void *unknown;
    Result result;
    talos_rt_context *context;
    uint32_t site;
  } read{normalized, outValue, outUnknown, result, context, site};
  return talos_rt_managed_object_access(
      array, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        auto *read = static_cast<Read *>(opaque);
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
          return TALOS_RT_INVALID_ARGUMENT;
        // IEEE 1800-2023 7.8.6, 7.9.11: reading a nonexistent entry issues a
        // warning unless the array has a user-specified default. Keep the
        // warning strictly on this cold miss path so existing-key reads pay
        // nothing more.
        auto readDefault = [&]() -> talos_rt_status {
          if (!header->hasDefault) {
            if constexpr (countsDefault)
              return read->result.location
                         ? warnMissingAssocKey(
                               read->context, read->result.location, read->site)
                         : TALOS_RT_OK;
            else if constexpr (hasSite)
              return warnMissingAssocKey(read->context, read->result,
                                         read->site);
            else if constexpr (WarnMissing)
              return warnMissingAssocKey(read->context, "<unknown>:0:0", 0);
            return TALOS_RT_OK;
          }
          if (!header->defaultValue)
            return TALOS_RT_INVALID_HANDLE;
          return accessBuffer(
              header->defaultValue, [&](uint8_t *data, uint64_t size) {
                uint64_t stride = elementStride(header->element);
                if (size < stride)
                  return TALOS_RT_INVALID_HANDLE;
                std::memcpy(read->value, data,
                            static_cast<size_t>(header->element->value_size));
                if (header->element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
                  std::memcpy(read->unknown, data + header->element->value_size,
                              static_cast<size_t>(header->element->value_size));
                if constexpr (countsDefault)
                  *read->result.present = 1;
                return TALOS_RT_OK;
              });
        };
        if (!header->buffer || read->key.ignored)
          return readDefault();
        return accessBuffer(header->buffer, [&](uint8_t *data, uint64_t size) {
          std::optional<uint64_t> found =
              findAssocSlot(*header, data, size, read->key);
          if (!found)
            return readDefault();
          uint64_t offset = *found * assocSlotStride(header->element) +
                            assocValueOffset(header->element);
          uint64_t stride = elementStride(header->element);
          if (offset > size || stride > size - offset)
            return TALOS_RT_INVALID_HANDLE;
          std::memcpy(read->value, data + offset,
                      static_cast<size_t>(header->element->value_size));
          if (header->element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
            std::memcpy(read->unknown,
                        data + offset + header->element->value_size,
                        static_cast<size_t>(header->element->value_size));
          if constexpr (countsDefault)
            *read->result.present = 1;
          else if constexpr (!hasSite)
            *read->result = 1;
          return TALOS_RT_OK;
        });
      },
      &read);
}

extern "C" talos_rt_status
talos_rt_v1_assoc_read(talos_rt_object_v1 *array,
                       const talos_rt_assoc_key_v1 *key, void *outValue,
                       void *outUnknown, uint32_t *outPresent) {
  return readAssocElement<true>(array, key, outValue, outUnknown, outPresent);
}

template <bool WarnMissing, typename Result>
static talos_rt_status readCheckedAssocElement(
    talos_rt_object_v1 *array, const talos_rt_assoc_key_v1 *key, void *outValue,
    uint64_t valueSize, void *outUnknown, uint64_t unknownSize, Result result,
    uint32_t site = 0) {
  if (!array || !outValue || !result)
    return TALOS_RT_INVALID_ARGUMENT;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(array, snapshot);
  if (status != TALOS_RT_OK ||
      snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  bool fourState = (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
  if (valueSize < snapshot.element->value_size ||
      (fourState && unknownSize < snapshot.element->value_size) ||
      (!fourState && unknownSize != 0) || fourState != (outUnknown != nullptr))
    return TALOS_RT_INVALID_ARGUMENT;
  return readAssocElement<WarnMissing>(array, key, outValue, outUnknown, result,
                                       site);
}

extern "C" talos_rt_status talos_rt_v1_assoc_read_at(
    talos_rt_object_v1 *array, const talos_rt_assoc_key_v1 *key, void *outValue,
    uint64_t valueSize, void *outUnknown, uint64_t unknownSize,
    const char *location, uint32_t site) {
  return readCheckedAssocElement<true>(array, key, outValue, valueSize,
                                       outUnknown, unknownSize, location, site);
}

extern "C" talos_rt_status talos_rt_v1_assoc_try_read(
    talos_rt_object_v1 *array, const talos_rt_assoc_key_v1 *key, void *outValue,
    uint64_t valueSize, void *outUnknown, uint64_t unknownSize,
    uint32_t *outPresent, const char *location, uint32_t site) {
  return readCheckedAssocElement<true>(
      array, key, outValue, valueSize, outUnknown, unknownSize,
      AssocPresence{outPresent, location}, site);
}

extern "C" talos_rt_status
talos_rt_v1_assoc_read_checked(talos_rt_object_v1 *array,
                               const talos_rt_assoc_key_v1 *key, void *outValue,
                               uint64_t valueSize, void *outUnknown,
                               uint64_t unknownSize, uint32_t *outPresent) {
  return readCheckedAssocElement<true>(array, key, outValue, valueSize,
                                       outUnknown, unknownSize, outPresent);
}

extern "C" talos_rt_status
talos_rt_v1_assoc_read_quiet(talos_rt_object_v1 *array,
                             const talos_rt_assoc_key_v1 *key, void *outValue,
                             uint64_t valueSize, void *outUnknown,
                             uint64_t unknownSize, uint32_t *outPresent) {
  return readCheckedAssocElement<false>(array, key, outValue, valueSize,
                                        outUnknown, unknownSize, outPresent);
}

static talos_rt_status compareAssocSlotWithKey(const ContainerHeader &header,
                                               const AssocSlot &slot,
                                               const NormalizedAssocKey &key,
                                               int &comparison);

// `outChanged` tells whether the write changed the array. `flags` follows
// `talos_rt_container_write_flags_v1`: when `OWNED` is set, an existing entry
// preserves unchanged sibling containers in place and takes direct ownership of
// any replaced containers (IEEE 1800-2023 6.12, 7.6, 7.8.6, 7.10.3, 9.4.2,
// 11.4.5, 13.5.2).
static talos_rt_status
writeAssocElementImpl(talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *array,
                      const talos_rt_assoc_key_v1 *key, const void *value,
                      const void *unknown, uint64_t planeSize, uint32_t flags,
                      bool &outChanged, bool *outRealSignOnly) {
  outChanged = false;
  if (outRealSignOnly)
    *outRealSignOnly = false;
  if (!lane || !array || !key ||
      ((flags & TALOS_RT_CONTAINER_WRITE_CHECKED) && !value))
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_managed_object_context(array) !=
      talos_rt_managed_lane_context(lane))
    return TALOS_RT_INVALID_HANDLE;
  if (talos_rt_managed_value_mutation_masked(array))
    return TALOS_RT_OK;
  ScopedManagedRoot ownerRoot(lane, &array);
  if (ownerRoot.getStatus() != TALOS_RT_OK)
    return ownerRoot.getStatus();
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(array, snapshot);
  if (status != TALOS_RT_OK ||
      snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  if ((flags & TALOS_RT_CONTAINER_WRITE_CHECKED) &&
      !validCheckedElementPlane(snapshot.element, unknown, planeSize))
    return TALOS_RT_INVALID_ARGUMENT;
  NormalizedAssocKey normalized;
  status = normalizeAssocKey(talos_rt_managed_object_context(array), snapshot,
                             key, normalized);
  if (status != TALOS_RT_OK)
    return status;
  if (normalized.ignored) {
    warnIgnoredAssocKey();
    return TALOS_RT_OK;
  }
  ScopedManagedRoot keyObjectRoot(lane, &normalized.object);
  if (keyObjectRoot.getStatus() != TALOS_RT_OK)
    return keyObjectRoot.getStatus();
  if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    // Only a new index needs the array's own copy of the key.
    uint32_t exists = 0;
    status = assocKeyExists(array, normalized, exists);
    if (status == TALOS_RT_OK && !exists)
      status = createAssocKeyBox(lane, snapshot, key, &normalized.object);
    if (status != TALOS_RT_OK)
      return status;
  }
  talos_rt_string_v1 keyRootValue = normalized.string;
  ScopedManagedWordRoot keyRoot(lane, &keyRootValue);
  if (keyRoot.getStatus() != TALOS_RT_OK)
    return keyRoot.getStatus();
  normalized.string = keyRootValue;
  if (!snapshot.buffer || snapshot.size >= snapshot.capacity * 3 / 4) {
    status = prepareAssocWriteCapacity(lane, array, keyRootValue, normalized,
                                       snapshot);
    if (status != TALOS_RT_OK)
      return status;
  }
  talos_rt_string_v1 storedKey = normalized.string;
  if ((snapshot.keyKind == TALOS_RT_ASSOC_KEY_UNSIGNED ||
       snapshot.keyKind == TALOS_RT_ASSOC_KEY_SIGNED) &&
      snapshot.keyWidth > 64) {
    status = createString(
        lane, reinterpret_cast<const char *>(normalized.wideIntegral.data()),
        normalized.wideIntegral.size(), &storedKey);
    if (status != TALOS_RT_OK)
      return status;
  }
  ScopedManagedWordRoot storedKeyRoot(lane, &storedKey);
  if (storedKeyRoot.getStatus() != TALOS_RT_OK)
    return storedKeyRoot.getStatus();
  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  std::vector<uint8_t> previous;
  if (snapshot.element->trace) {
    struct Read {
      const NormalizedAssocKey *key;
      std::vector<uint8_t> *value;
    } read{&normalized, &previous};
    status = talos_rt_managed_object_access(
        array, TALOS_RT_MANAGED_CONTAINER,
        [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
          auto *read = static_cast<Read *>(opaque);
          if (extent != sizeof(ContainerHeader))
            return TALOS_RT_INVALID_HANDLE;
          auto *header = reinterpret_cast<ContainerHeader *>(object);
          if (!header->buffer)
            return TALOS_RT_OK;
          return accessBuffer(header->buffer, [&](uint8_t *data,
                                                  uint64_t size) {
            std::optional<uint64_t> found =
                findAssocSlot(*header, data, size, *read->key);
            if (!found)
              return TALOS_RT_OK;
            uint64_t offset = *found * assocSlotStride(header->element) +
                              assocValueOffset(header->element);
            uint64_t valueSize = elementStride(header->element);
            if (offset > size || valueSize > size - offset)
              return TALOS_RT_INVALID_HANDLE;
            TALOS_RT_TRY {
              read->value->assign(data + offset, data + offset + valueSize);
            }
            TALOS_RT_CATCH(const std::bad_alloc &) {
              return TALOS_RT_OUT_OF_MEMORY;
            }
            return TALOS_RT_OK;
          });
        },
        &read);
    if (status != TALOS_RT_OK)
      return status;
  }
  std::vector<uint8_t> prepared;
  bool owned = (flags & TALOS_RT_CONTAINER_WRITE_OWNED) != 0;
  bool preserveOwned = owned && !previous.empty();
  status = preserveOwned
               ? prepareOwnedElementValue(context, snapshot.element, value,
                                          unknown, prepared)
               : prepareElementValue(lane, context, snapshot.element, value,
                                     unknown, prepared);
  if (status != TALOS_RT_OK)
    return status;
  uint64_t slotStride = assocSlotStride(snapshot.element);
  std::vector<uint8_t> candidate;
  TALOS_RT_TRY { candidate.assign(static_cast<size_t>(slotStride), 0); }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  auto *candidateSlot = reinterpret_cast<AssocSlot *>(candidate.data());
  candidateSlot->hash = normalized.hash;
  candidateSlot->integral = normalized.integral;
  if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_CLASS ||
      snapshot.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD ||
      snapshot.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT)
    candidateSlot->object = normalized.object;
  else
    candidateSlot->string = storedKey;
  std::memcpy(candidate.data() + assocValueOffset(snapshot.element),
              prepared.data(), prepared.size());
  std::optional<bool> renewed = containerWriteRenewed(flags);
  ElementSlotStoreAction action = ElementSlotStoreAction::OverwriteChanged;
  if (!previous.empty())
    action = classifyElementSlotStore(context, snapshot.element,
                                      previous.data(), prepared.data(),
                                      renewed, preserveOwned);
  struct Write {
    NormalizedAssocKey key;
    std::vector<uint8_t> *candidate;
    SlotEqualState equal;
    uint32_t flags;
    bool inserted = false;
    bool changed = false;
    bool realSignOnly = false;
  } write{
      normalized, &candidate,
      SlotEqualState{action != ElementSlotStoreAction::OverwriteChanged
                         ? previous.data()
                         : nullptr,
                     action == ElementSlotStoreAction::OverwriteEqualOutdate},
      flags};
  status = talos_rt_managed_object_access(
      array, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        auto *write = static_cast<Write *>(opaque);
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY ||
            !header->buffer)
          return TALOS_RT_INVALID_LIFECYCLE;
        talos_rt_status status =
            accessBuffer(header->buffer, [&](uint8_t *data, uint64_t size) {
              std::optional<uint64_t> found =
                  findAssocSlot(*header, data, size, write->key);
              uint64_t stride = assocSlotStride(header->element);
              if (found) {
                uint64_t valueOffset =
                    *found * stride + assocValueOffset(header->element);
                uint64_t valueSize = elementStride(header->element);
                if (valueOffset > size || valueSize > size - valueOffset)
                  return TALOS_RT_INVALID_HANDLE;
                const uint8_t *value = write->candidate->data() +
                                       assocValueOffset(header->element);
                if (write->equal.expected &&
                    std::memcmp(data + valueOffset, write->equal.expected,
                                static_cast<size_t>(valueSize)) == 0) {
                  if (write->equal.outdateEqual) {
                    std::memcpy(data + valueOffset, value,
                                static_cast<size_t>(valueSize));
                    write->equal.replaced = true;
                    return TALOS_RT_OK;
                  }
                  write->equal.published = publishAllocatedContainers(
                      header->element->trace, data + valueOffset, value);
                  return TALOS_RT_OK;
                }
                RealSliceChange diff = classifyElementChange(
                    header->element, data + valueOffset, value, write->flags);
                write->changed = diff.changed;
                write->realSignOnly = diff.realSignOnly;
                std::memcpy(data + valueOffset, value,
                            static_cast<size_t>(valueSize));
                write->equal.replaced = true;
                return TALOS_RT_OK;
              }
              if (header->size >= header->capacity * 3 / 4 ||
                  (header->keyKind == TALOS_RT_ASSOC_KEY_ELEMENT &&
                   !reinterpret_cast<AssocSlot *>(write->candidate->data())
                        ->object))
                return TALOS_RT_INVALID_LIFECYCLE;
              AssocEndpoints *endpoints = assocEndpoints(*header, data, size);
              if (!endpoints)
                return TALOS_RT_INVALID_HANDLE;
              bool trackEndpoints = endpoints->first != noAssocEndpoint ||
                                    endpoints->last != noAssocEndpoint;
              AssocEndpointTracking tracking{*endpoints};
              auto compareEndpoint = [&](uint64_t index, int &result) {
                if (index >= header->capacity)
                  return TALOS_RT_INVALID_HANDLE;
                const auto *slot =
                    reinterpret_cast<const AssocSlot *>(data + index * stride);
                return compareAssocSlotWithKey(*header, *slot, write->key,
                                               result);
              };
              if (endpoints->first != noAssocEndpoint) {
                int comparison;
                talos_rt_status status =
                    compareEndpoint(endpoints->first, comparison);
                if (status != TALOS_RT_OK)
                  return status;
                if (comparison > 0) {
                  tracking.indices.first = noAssocEndpoint;
                  tracking.incomingFirst = true;
                }
              }
              if (endpoints->last != noAssocEndpoint) {
                int comparison;
                talos_rt_status status =
                    compareEndpoint(endpoints->last, comparison);
                if (status != TALOS_RT_OK)
                  return status;
                if (comparison < 0) {
                  tracking.indices.last = noAssocEndpoint;
                  tracking.incomingLast = true;
                }
              }
              talos_rt_status inserted =
                  insertAssocCandidate(*header, data, size, *write->candidate,
                                       trackEndpoints ? &tracking : nullptr);
              if (inserted == TALOS_RT_OK) {
                if (trackEndpoints)
                  *endpoints = tracking.indices;
                ++header->size;
                write->inserted = write->changed = write->equal.replaced = true;
              }
              return inserted;
            });
        if (status == TALOS_RT_OK) {
          if (write->inserted)
            header->ordered = nullptr;
          if (write->changed)
            header->epoch += write->realSignOnly ? kRealSignEpochStep : 1;
        }
        return status;
      },
      &write);
  if (status == TALOS_RT_OK)
    updateElementContainerParents(context, array, snapshot.element, previous,
                                  prepared, write.inserted, write.equal);
  // Storing the value an index already holds wakes no watcher (9.4.2).
  outChanged = status == TALOS_RT_OK && write.changed;
  if (outRealSignOnly && outChanged)
    *outRealSignOnly = write.realSignOnly;
  return write.changed
             ? finishContainerMutation(array, status, nullptr,
                                       write.realSignOnly)
             : status;
}

extern "C" talos_rt_status
talos_rt_v1_assoc_set_default(talos_rt_gc_lane_v1 *lane,
                              talos_rt_object_v1 *array, const void *value,
                              const void *unknown) {
  if (!lane || !array || !value)
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_managed_object_context(array) !=
      talos_rt_managed_lane_context(lane))
    return TALOS_RT_INVALID_HANDLE;
  if (talos_rt_managed_value_mutation_masked(array))
    return TALOS_RT_OK;
  ScopedManagedRoot ownerRoot(lane, &array);
  if (ownerRoot.getStatus() != TALOS_RT_OK)
    return ownerRoot.getStatus();
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(array, snapshot);
  if (status != TALOS_RT_OK ||
      snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  std::vector<uint8_t> prepared;
  status = prepareElementValue(lane, talos_rt_managed_object_context(array),
                               snapshot.element, value, unknown, prepared);
  if (status != TALOS_RT_OK)
    return status;
  ValueRootEnvironment preparedRoots{
      talos_rt_managed_lane_context(lane), prepared.data(), 1,
      elementStride(snapshot.element), snapshot.element};
  ScopedValueRoots preparedRoot(lane, &preparedRoots);
  if (preparedRoot.getStatus() != TALOS_RT_OK)
    return preparedRoot.getStatus();
  talos_rt_object_v1 *storage = nullptr;
  status = allocateBuffer(lane, 1, elementStride(snapshot.element), &storage);
  if (status != TALOS_RT_OK)
    return status;
  ScopedManagedRoot storageRoot(lane, &storage);
  if (storageRoot.getStatus() != TALOS_RT_OK)
    return storageRoot.getStatus();
  status = accessBuffer(storage, [&](uint8_t *data, uint64_t size) {
    if (size < prepared.size())
      return TALOS_RT_INVALID_HANDLE;
    std::memcpy(data, prepared.data(), prepared.size());
    return TALOS_RT_OK;
  });
  if (status != TALOS_RT_OK)
    return status;
  struct Publish {
    talos_rt_object_v1 *storage;
  } publish{storage};
  return talos_rt_managed_object_access(
      array, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) {
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
          return TALOS_RT_INVALID_ARGUMENT;
        header->defaultValue = static_cast<Publish *>(opaque)->storage;
        header->hasDefault = 1;
        ++header->epoch;
        return TALOS_RT_OK;
      },
      &publish);
}

extern "C" talos_rt_status talos_rt_v1_assoc_set_default_checked(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *array, const void *value,
    uint64_t valueSize, const void *unknown, uint64_t unknownSize) {
  if (!lane || !array || !value)
    return TALOS_RT_INVALID_ARGUMENT;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(array, snapshot);
  if (status != TALOS_RT_OK ||
      snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  bool fourState = (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
  if (valueSize < snapshot.element->value_size ||
      (fourState && unknownSize < snapshot.element->value_size) ||
      (!fourState && unknownSize != 0) || fourState != (unknown != nullptr))
    return TALOS_RT_INVALID_ARGUMENT;
  return talos_rt_v1_assoc_set_default(lane, array, value, unknown);
}

static talos_rt_status materializeReferenceAssocKey(
    const ReferencePathHeader &path, std::vector<uint8_t> &storage,
    std::vector<uint8_t> &unknownStorage, talos_rt_assoc_key_v1 &key);

static talos_rt_status normalizedAssocKeysEqual(const ContainerHeader &header,
                                                const NormalizedAssocKey &left,
                                                const NormalizedAssocKey &right,
                                                bool &equal) {
  equal = false;
  if (left.hash != right.hash)
    return TALOS_RT_OK;
  if (header.keyKind == TALOS_RT_ASSOC_KEY_STRING) {
    StringView leftView;
    StringView rightView;
    talos_rt_status status = readString(left.string, leftView);
    if (status != TALOS_RT_OK)
      return status;
    status = readString(right.string, rightView);
    if (status != TALOS_RT_OK)
      return status;
    equal = leftView.size == rightView.size &&
            std::memcmp(leftView.bytes, rightView.bytes,
                        static_cast<size_t>(leftView.size)) == 0;
  } else if (header.keyKind == TALOS_RT_ASSOC_KEY_CLASS) {
    equal = left.object == right.object;
  } else if (header.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD ||
             header.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    equal = left.wideIntegral == right.wideIntegral;
  } else if (header.keyWidth <= 64 ||
             header.keyKind == TALOS_RT_ASSOC_KEY_PROCESS) {
    equal = left.integral == right.integral;
  } else {
    equal = left.wideIntegral == right.wideIntegral;
  }
  return TALOS_RT_OK;
}

static talos_rt_status
detachAssocReferences(talos_rt_object_v1 *array, ContainerHeader &header,
                      const NormalizedAssocKey &deleted, const uint8_t *value,
                      std::vector<talos_rt_object_v1 *> *detached = nullptr) {
  if (header.referenceCount == 0)
    return TALOS_RT_OK;
  return accessBuffer(header.referenceBuffer, [&](uint8_t *data,
                                                  uint64_t size) {
    uint64_t bytes = header.referenceCount * sizeof(void *);
    if (bytes > size)
      return TALOS_RT_INVALID_HANDLE;
    auto *references = reinterpret_cast<talos_rt_object_v1 **>(data);
    uint64_t retained = 0;
    for (uint64_t ordinal = 0; ordinal != header.referenceCount; ++ordinal) {
      talos_rt_object_v1 *pathObject = nullptr;
      talos_rt_status status =
          talos_rt_v1_weak_get(references[ordinal], &pathObject);
      if (status != TALOS_RT_OK)
        return status;
      if (!pathObject)
        continue;
      references[retained++] = references[ordinal];
      struct Detach {
        talos_rt_object_v1 *array;
        ContainerHeader *header;
        const NormalizedAssocKey *deleted;
        const uint8_t *value;
        std::vector<talos_rt_object_v1 *> *detached;
      } detach{array, &header, &deleted, value, detached};
      status = talos_rt_managed_object_access(
          pathObject, TALOS_RT_MANAGED_REFERENCE_PATH,
          [](void *opaque, uint8_t *object,
             uint64_t extent) -> talos_rt_status {
            if (extent != sizeof(ReferencePathHeader))
              return TALOS_RT_INVALID_HANDLE;
            auto *detach = static_cast<Detach *>(opaque);
            auto *path = reinterpret_cast<ReferencePathHeader *>(object);
            if (path->descriptor != &referencePathDescriptorToken ||
                path->selector != ReferenceSelector::Associative ||
                path->owner != detach->array || path->detached)
              return TALOS_RT_OK;
            std::vector<uint8_t> keyStorage;
            std::vector<uint8_t> unknownStorage;
            talos_rt_assoc_key_v1 key{};
            talos_rt_status status = materializeReferenceAssocKey(
                *path, keyStorage, unknownStorage, key);
            if (status != TALOS_RT_OK)
              return status;
            NormalizedAssocKey normalized;
            status = normalizeAssocKey(
                talos_rt_managed_object_context(detach->array), *detach->header,
                &key, normalized);
            if (status != TALOS_RT_OK)
              return status;
            bool equal = false;
            status = normalizedAssocKeysEqual(*detach->header, normalized,
                                              *detach->deleted, equal);
            if (status != TALOS_RT_OK || !equal)
              return status;
            uint64_t stride = elementStride(path->element);
            status = accessBuffer(
                path->detachedValue,
                [&](uint8_t *destination, uint64_t destinationSize) {
                  if (stride > destinationSize)
                    return TALOS_RT_INVALID_HANDLE;
                  std::memcpy(destination, detach->value,
                              static_cast<size_t>(stride));
                  return TALOS_RT_OK;
                });
            if (status == TALOS_RT_OK) {
              path->detached = 1;
              if (detach->detached && path->detachedValue) {
                TALOS_RT_TRY {
                  detach->detached->push_back(path->detachedValue);
                }
                TALOS_RT_CATCH(const std::bad_alloc &) {
                  return TALOS_RT_OUT_OF_MEMORY;
                }
              }
            }
            return status;
          },
          &detach);
      if (status != TALOS_RT_OK)
        return status;
    }
    header.referenceCount = retained;
    header.referenceIndex = nullptr;
    header.referenceIndexCapacity = 0;
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status
talos_rt_v1_assoc_delete(talos_rt_object_v1 *array,
                         const talos_rt_assoc_key_v1 *key) {
  if (!array || !key)
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_managed_value_mutation_masked(array))
    return TALOS_RT_OK;
  ContainerHeader snapshot;
  talos_rt_status status = snapshotHeader(array, snapshot);
  if (status != TALOS_RT_OK ||
      snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  NormalizedAssocKey normalized;
  status = normalizeAssocKey(talos_rt_managed_object_context(array), snapshot,
                             key, normalized);
  if (status != TALOS_RT_OK)
    return status;
  if (normalized.ignored) {
    warnIgnoredAssocKey();
    return TALOS_RT_OK;
  }
  DetachedWatches detachedWatches{array};
  struct Delete {
    NormalizedAssocKey key;
    bool trackDeleted;
    std::vector<uint8_t> deletedBytes;
    std::vector<talos_rt_object_v1 *> *detached;
    bool deleted = false;
  } remove{normalized, holdsContainers(snapshot.element->trace), {},
           &detachedWatches.detached};
  status = talos_rt_managed_object_access(
      array, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        auto *remove = static_cast<Delete *>(opaque);
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
          return TALOS_RT_INVALID_ARGUMENT;
        if (!header->buffer)
          return TALOS_RT_OK;
        talos_rt_status status =
            accessBuffer(header->buffer, [&](uint8_t *data, uint64_t size) {
              std::optional<uint64_t> found =
                  findAssocSlot(*header, data, size, remove->key);
              if (!found)
                return TALOS_RT_OK;
              uint64_t stride = assocSlotStride(header->element);
              uint64_t valueOffset =
                  *found * stride + assocValueOffset(header->element);
              uint64_t valueSize = elementStride(header->element);
              if (valueOffset > size || valueSize > size - valueOffset)
                return TALOS_RT_INVALID_HANDLE;
              if (remove->trackDeleted) {
                TALOS_RT_TRY {
                  remove->deletedBytes.assign(data + valueOffset,
                                              data + valueOffset + valueSize);
                }
                TALOS_RT_CATCH(const std::bad_alloc &) {
                  return TALOS_RT_OUT_OF_MEMORY;
                }
              }
              talos_rt_status references = detachAssocReferences(
                  reinterpret_cast<talos_rt_object_v1 *>(object), *header,
                  remove->key, data + valueOffset, remove->detached);
              if (references != TALOS_RT_OK)
                return references;
              AssocEndpoints *endpoints = assocEndpoints(*header, data, size);
              if (!endpoints)
                return TALOS_RT_INVALID_HANDLE;
              if (endpoints->first == *found)
                endpoints->first = noAssocEndpoint;
              if (endpoints->last == *found)
                endpoints->last = noAssocEndpoint;
              uint64_t current = *found;
              uint64_t next = (current + 1) & (header->capacity - 1);
              while (true) {
                auto *nextSlot =
                    reinterpret_cast<AssocSlot *>(data + next * stride);
                if (nextSlot->hash == emptyAssocHash || nextSlot->distance == 0)
                  break;
                std::memcpy(data + current * stride, data + next * stride,
                            static_cast<size_t>(stride));
                auto *moved =
                    reinterpret_cast<AssocSlot *>(data + current * stride);
                --moved->distance;
                if (endpoints->first == next)
                  endpoints->first = current;
                if (endpoints->last == next)
                  endpoints->last = current;
                current = next;
                next = (next + 1) & (header->capacity - 1);
              }
              std::memset(data + current * stride, 0,
                          static_cast<size_t>(stride));
              remove->deleted = true;
              return TALOS_RT_OK;
            });
        if (status == TALOS_RT_OK && remove->deleted) {
          --header->size;
          header->ordered = nullptr;
          ++header->epoch;
        }
        return status;
      },
      &remove);
  detachedWatches.flush();
  if (status == TALOS_RT_OK && remove.deleted && !remove.deletedBytes.empty())
    setTracedContainerParents(talos_rt_managed_object_context(array),
                              remove.deletedBytes.data(),
                              snapshot.element->trace, nullptr);
  return remove.deleted ? finishContainerMutation(array, status) : status;
}

static int64_t signedAssocValue(uint64_t value, uint64_t width) {
  if (width == 64)
    return static_cast<int64_t>(value);
  uint64_t mask = (UINT64_C(1) << width) - 1;
  uint64_t sign = UINT64_C(1) << (width - 1);
  value &= mask;
  return static_cast<int64_t>((value & sign) ? (value | ~mask) : value);
}

static talos_rt_status compareAssocSlotWithKey(const ContainerHeader &header,
                                               const AssocSlot &slot,
                                               const NormalizedAssocKey &key,
                                               int &comparison) {
  if (header.keyKind == TALOS_RT_ASSOC_KEY_STRING) {
    StringView slotView;
    StringView keyView;
    talos_rt_status status = readString(slot.string, slotView);
    if (status != TALOS_RT_OK)
      return status;
    status = readString(key.string, keyView);
    if (status != TALOS_RT_OK)
      return status;
    comparison = compareViews(slotView, keyView, false);
    return TALOS_RT_OK;
  }
  if (header.keyKind == TALOS_RT_ASSOC_KEY_CLASS) {
    comparison = slot.integral < key.integral   ? -1
                 : slot.integral > key.integral ? 1
                                                : 0;
    return TALOS_RT_OK;
  }
  if (header.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD) {
    NormalizedAssocKey stored;
    talos_rt_status status = normalizeWildcardAssocObject(
        talos_rt_managed_object_context(slot.object), slot.object, stored);
    if (status != TALOS_RT_OK)
      return status;
    comparison =
        compareWildcardAssocKeys(stored.wideIntegral, key.wideIntegral);
    return TALOS_RT_OK;
  }
  if (header.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    std::vector<uint8_t> stored;
    talos_rt_status status =
        serializeAssocKeyBox(header, slot.object, stored, 0);
    if (status != TALOS_RT_OK)
      return status;
    comparison = compareAssocKeyBytes(stored, key.wideIntegral);
    return TALOS_RT_OK;
  }
  if (header.keyKind == TALOS_RT_ASSOC_KEY_SIGNED) {
    if (header.keyWidth <= 64) {
      int64_t left = signedAssocValue(slot.integral, header.keyWidth);
      int64_t right = signedAssocValue(key.integral, header.keyWidth);
      comparison = left < right ? -1 : left > right ? 1 : 0;
      return TALOS_RT_OK;
    }
  }
  if (header.keyWidth <= 64) {
    comparison = slot.integral < key.integral   ? -1
                 : slot.integral > key.integral ? 1
                                                : 0;
    return TALOS_RT_OK;
  }
  StringView stored;
  talos_rt_status status = readIntegralSlot(header, slot, stored);
  if (status != TALOS_RT_OK)
    return status;
  comparison = compareIntegralBytes(
      reinterpret_cast<const uint8_t *>(stored.bytes), key.wideIntegral.data(),
      key.wideIntegral.size(), header.keyWidth,
      header.keyKind == TALOS_RT_ASSOC_KEY_SIGNED);
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_assoc_snapshot(talos_rt_object_v1 *array,
                                        VPIAssocSnapshot *outSnapshot) {
  if (!outSnapshot)
    return TALOS_RT_INVALID_ARGUMENT;
  *outSnapshot = {};
  ContainerHeader snapshot{};
  auto status = snapshotHeader(array, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  if (snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return TALOS_RT_INVALID_ARGUMENT;
  struct Entry {
    VPIAssocSnapshotEntry value;
    std::vector<uint8_t> order;
    uint64_t integral = 0;
  };
  struct Copy {
    VPIAssocSnapshot result;
    std::vector<Entry> entries;
  } copy;
  TALOS_RT_TRY {
    status = talos_rt_managed_object_access(
        array, TALOS_RT_MANAGED_CONTAINER,
        [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
          auto &copy = *static_cast<Copy *>(opaque);
          if (extent != sizeof(ContainerHeader))
            return TALOS_RT_INVALID_HANDLE;
          const auto &header = *reinterpret_cast<ContainerHeader *>(object);
          if (header.descriptor != &containerDescriptorToken ||
              header.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
            return TALOS_RT_INVALID_HANDLE;
          copy.result.keyKind = header.keyKind;
          copy.result.keyWidth = header.keyWidth;
          copy.result.keyElement = header.associativeKey.element;
          copy.result.element = header.element;
          if (header.size > SIZE_MAX)
            return TALOS_RT_OUT_OF_RESOURCES;
          copy.entries.reserve(static_cast<size_t>(header.size));
          if (!header.size)
            return TALOS_RT_OK;
          const uint64_t stride = assocSlotStride(header.element);
          const uint64_t valueSize = elementStride(header.element);
          uint64_t capacityBytes = 0;
          if (valueSize > SIZE_MAX ||
              !multiplyFits(header.capacity, stride, capacityBytes))
            return TALOS_RT_OUT_OF_RESOURCES;
          return accessBuffer(header.buffer, [&](uint8_t *data,
                                                 uint64_t extent) {
            if (extent < capacityBytes)
              return TALOS_RT_INVALID_HANDLE;
            for (uint64_t index = 0; index != header.capacity; ++index) {
              const auto &slot =
                  *reinterpret_cast<AssocSlot *>(data + index * stride);
              if (slot.hash == emptyAssocHash)
                continue;
              Entry entry;
              entry.integral = slot.integral;
              entry.value.keyWidth = header.keyWidth;
              const auto *value =
                  data + index * stride + assocValueOffset(header.element);
              entry.value.value.assign(value, value + valueSize);
              auto word = [&](uint64_t bits) {
                entry.value.key.resize(sizeof(bits));
                std::memcpy(entry.value.key.data(), &bits, sizeof(bits));
              };
              talos_rt_status status = TALOS_RT_OK;
              switch (header.keyKind) {
              case TALOS_RT_ASSOC_KEY_STRING: {
                word(slot.string);
                StringView view;
                status = readString(slot.string, view);
                if (status != TALOS_RT_OK)
                  return status;
                entry.order.assign(view.bytes, view.bytes + view.size);
                break;
              }
              case TALOS_RT_ASSOC_KEY_CLASS:
                word(talos_rt_managed_word_from_object(slot.object));
                break;
              case TALOS_RT_ASSOC_KEY_PROCESS:
                word(slot.integral);
                break;
              case TALOS_RT_ASSOC_KEY_WILDCARD: {
                NormalizedAssocKey key;
                status = normalizeWildcardAssocObject(
                    talos_rt_managed_object_context(slot.object), slot.object,
                    key);
                if (status != TALOS_RT_OK)
                  return status;
                if (key.wideIntegral.size() < 24)
                  return TALOS_RT_INVALID_HANDLE;
                std::memcpy(&entry.value.keyWidth, key.wideIntegral.data() + 8,
                            sizeof(uint64_t));
                entry.value.key.assign(key.wideIntegral.begin() + 24,
                                       key.wideIntegral.end());
                entry.order = std::move(key.wideIntegral);
                break;
              }
              case TALOS_RT_ASSOC_KEY_ELEMENT: {
                talos_rt_assoc_key_v1 key{};
                status = readAssocKeyBox(slot.object, entry.value.key, key);
                if (status == TALOS_RT_OK)
                  status =
                      serializeAssocKeyBox(header, slot.object, entry.order, 0);
                if (status != TALOS_RT_OK)
                  return status;
                break;
              }
              case TALOS_RT_ASSOC_KEY_SIGNED:
              case TALOS_RT_ASSOC_KEY_UNSIGNED:
                if (header.keyWidth <= 64) {
                  word(slot.integral);
                  entry.value.key.resize((header.keyWidth + 7) / 8);
                } else {
                  StringView view;
                  status = readIntegralSlot(header, slot, view);
                  if (status != TALOS_RT_OK)
                    return status;
                  entry.value.key.assign(view.bytes, view.bytes + view.size);
                }
                break;
              default:
                return TALOS_RT_INVALID_HANDLE;
              }
              status = serializeStoredAssocKey(header, slot,
                                               entry.value.identity, 0);
              if (status != TALOS_RT_OK)
                return status;
              copy.entries.push_back(std::move(entry));
            }
            return copy.entries.size() == header.size ? TALOS_RT_OK
                                                      : TALOS_RT_INVALID_HANDLE;
          });
        },
        &copy);
    if (status != TALOS_RT_OK)
      return status;
    // Only independent host buffers are read by this comparator. No runtime
    // lock, allocation, or fallible managed lookup is hidden inside std::sort.
    std::sort(copy.entries.begin(), copy.entries.end(),
              [&](const Entry &left, const Entry &right) {
                switch (copy.result.keyKind) {
                case TALOS_RT_ASSOC_KEY_STRING:
                case TALOS_RT_ASSOC_KEY_ELEMENT:
                  return compareAssocKeyBytes(left.order, right.order) < 0;
                case TALOS_RT_ASSOC_KEY_WILDCARD:
                  return compareWildcardAssocKeys(left.order, right.order) < 0;
                case TALOS_RT_ASSOC_KEY_CLASS:
                case TALOS_RT_ASSOC_KEY_PROCESS:
                  return left.integral < right.integral;
                default:
                  return compareIntegralBytes(
                             left.value.key.data(), right.value.key.data(),
                             left.value.key.size(), copy.result.keyWidth,
                             copy.result.keyKind == TALOS_RT_ASSOC_KEY_SIGNED) <
                         0;
                }
              });
    copy.result.entries.reserve(copy.entries.size());
    for (auto &entry : copy.entries)
      copy.result.entries.push_back(std::move(entry.value));
    *outSnapshot = std::move(copy.result);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

using AllocateOrderBuffer = talos_rt_status (*)(talos_rt_gc_lane_v1 *, uint64_t,
                                                talos_rt_object_v1 **);

static talos_rt_status allocateOrderBuffer(talos_rt_gc_lane_v1 *lane,
                                           uint64_t count,
                                           talos_rt_object_v1 **outBuffer) {
  return allocateBuffer(lane, count, sizeof(uint64_t), outBuffer);
}

static TALOS_RT_FEATURE_HELPER talos_rt_status
allocateOrderBufferWithoutSafepoint(talos_rt_gc_lane_v1 *lane, uint64_t count,
                                    talos_rt_object_v1 **outBuffer) {
  return allocateBufferWithoutSafepoint(lane, count, sizeof(uint64_t),
                                        outBuffer);
}

static talos_rt_status
ensureAssocOrderedImpl(talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *array,
                       AllocateOrderBuffer allocateOrder) {
  if (!lane || !array)
    return TALOS_RT_INVALID_ARGUMENT;
  ScopedManagedRoot ownerRoot(lane, &array);
  if (ownerRoot.getStatus() != TALOS_RT_OK)
    return ownerRoot.getStatus();
  while (true) {
    ContainerHeader snapshot;
    talos_rt_status status = snapshotHeader(array, snapshot);
    if (status != TALOS_RT_OK ||
        snapshot.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
      return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
    if (snapshot.ordered || snapshot.size == 0)
      return TALOS_RT_OK;
    std::vector<uint64_t> indices;
    TALOS_RT_TRY { indices.resize(static_cast<size_t>(snapshot.size)); }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    struct Order {
      ContainerHeader snapshot;
      std::vector<uint64_t> *indices;
      bool retry = false;
    } order{snapshot, &indices};
    status = talos_rt_managed_object_access(
        array, TALOS_RT_MANAGED_CONTAINER,
        [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
          auto *order = static_cast<Order *>(opaque);
          if (extent != sizeof(ContainerHeader))
            return TALOS_RT_INVALID_HANDLE;
          auto *header = reinterpret_cast<ContainerHeader *>(object);
          if (header->epoch != order->snapshot.epoch ||
              header->buffer != order->snapshot.buffer ||
              header->size != order->snapshot.size) {
            order->retry = true;
            return TALOS_RT_OK;
          }
          uint64_t stride = assocSlotStride(header->element);
          return accessBuffer(header->buffer, [&](uint8_t *data,
                                                  uint64_t size) {
            if (size < header->capacity * stride)
              return TALOS_RT_INVALID_HANDLE;
            std::vector<NormalizedAssocKey> wildcardKeys;
            std::vector<std::vector<uint8_t>> elementKeys;
            TALOS_RT_TRY {
              if (header->keyKind == TALOS_RT_ASSOC_KEY_WILDCARD)
                wildcardKeys.resize(static_cast<size_t>(header->capacity));
              if (header->keyKind == TALOS_RT_ASSOC_KEY_ELEMENT)
                elementKeys.resize(static_cast<size_t>(header->capacity));
            }
            TALOS_RT_CATCH(const std::bad_alloc &) {
              return TALOS_RT_OUT_OF_MEMORY;
            }
            uint64_t count = 0;
            for (uint64_t index = 0; index != header->capacity; ++index) {
              auto *slot = reinterpret_cast<AssocSlot *>(data + index * stride);
              if (slot->hash == emptyAssocHash)
                continue;
              (*order->indices)[count++] = index;
              talos_rt_status keyStatus = TALOS_RT_OK;
              if (!wildcardKeys.empty())
                keyStatus = normalizeWildcardAssocObject(
                    talos_rt_managed_object_context(slot->object), slot->object,
                    wildcardKeys[static_cast<size_t>(index)]);
              else if (!elementKeys.empty())
                keyStatus = serializeAssocKeyBox(
                    *header, slot->object,
                    elementKeys[static_cast<size_t>(index)], 0);
              if (keyStatus != TALOS_RT_OK)
                return keyStatus;
            }
            if (count != header->size)
              return TALOS_RT_INVALID_HANDLE;
            std::sort(
                order->indices->begin(), order->indices->end(),
                [&](uint64_t leftIndex, uint64_t rightIndex) {
                  auto *left =
                      reinterpret_cast<AssocSlot *>(data + leftIndex * stride);
                  auto *right =
                      reinterpret_cast<AssocSlot *>(data + rightIndex * stride);
                  if (header->keyKind == TALOS_RT_ASSOC_KEY_STRING) {
                    StringView leftView;
                    StringView rightView;
                    if (readString(left->string, leftView) != TALOS_RT_OK ||
                        readString(right->string, rightView) != TALOS_RT_OK)
                      return leftIndex < rightIndex;
                    return compareViews(leftView, rightView, false) < 0;
                  }
                  if (header->keyKind == TALOS_RT_ASSOC_KEY_CLASS)
                    return left->integral < right->integral;
                  if (header->keyKind == TALOS_RT_ASSOC_KEY_WILDCARD)
                    return compareWildcardAssocKeys(
                               wildcardKeys[static_cast<size_t>(leftIndex)]
                                   .wideIntegral,
                               wildcardKeys[static_cast<size_t>(rightIndex)]
                                   .wideIntegral) < 0;
                  if (header->keyKind == TALOS_RT_ASSOC_KEY_ELEMENT)
                    return compareAssocKeyBytes(
                               elementKeys[static_cast<size_t>(leftIndex)],
                               elementKeys[static_cast<size_t>(rightIndex)]) <
                           0;
                  if (header->keyKind == TALOS_RT_ASSOC_KEY_SIGNED &&
                      header->keyWidth <= 64)
                    return signedAssocValue(left->integral, header->keyWidth) <
                           signedAssocValue(right->integral, header->keyWidth);
                  if (header->keyWidth <= 64)
                    return left->integral < right->integral;
                  StringView leftView;
                  StringView rightView;
                  if (readIntegralSlot(*header, *left, leftView) !=
                          TALOS_RT_OK ||
                      readIntegralSlot(*header, *right, rightView) !=
                          TALOS_RT_OK)
                    return leftIndex < rightIndex;
                  return compareIntegralBytes(
                             reinterpret_cast<const uint8_t *>(leftView.bytes),
                             reinterpret_cast<const uint8_t *>(rightView.bytes),
                             static_cast<size_t>(leftView.size),
                             header->keyWidth,
                             header->keyKind == TALOS_RT_ASSOC_KEY_SIGNED) < 0;
                });
            return TALOS_RT_OK;
          });
        },
        &order);
    if (status != TALOS_RT_OK)
      return status;
    if (order.retry)
      continue;
    talos_rt_object_v1 *ordered = nullptr;
    status = allocateOrder(lane, snapshot.size, &ordered);
    if (status != TALOS_RT_OK)
      return status;
    ScopedManagedRoot orderedRoot(lane, &ordered);
    if (orderedRoot.getStatus() != TALOS_RT_OK)
      return orderedRoot.getStatus();
    status = accessBuffer(ordered, [&](uint8_t *data, uint64_t size) {
      uint64_t bytes = snapshot.size * sizeof(uint64_t);
      if (size < bytes)
        return TALOS_RT_INVALID_HANDLE;
      std::memcpy(data, indices.data(), static_cast<size_t>(bytes));
      return TALOS_RT_OK;
    });
    if (status != TALOS_RT_OK)
      return status;
    struct Publish {
      ContainerHeader snapshot;
      talos_rt_object_v1 *ordered;
      bool retry = false;
    } publish{snapshot, ordered};
    status = talos_rt_managed_object_access(
        array, TALOS_RT_MANAGED_CONTAINER,
        [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
          auto *publish = static_cast<Publish *>(opaque);
          if (extent != sizeof(ContainerHeader))
            return TALOS_RT_INVALID_HANDLE;
          auto *header = reinterpret_cast<ContainerHeader *>(object);
          if (header->epoch != publish->snapshot.epoch ||
              header->buffer != publish->snapshot.buffer ||
              header->size != publish->snapshot.size) {
            publish->retry = true;
            return TALOS_RT_OK;
          }
          if (!header->ordered)
            header->ordered = publish->ordered;
          return TALOS_RT_OK;
        },
        &publish);
    if (status != TALOS_RT_OK)
      return status;
    if (!publish.retry)
      return TALOS_RT_OK;
  }
}

talos_rt_status
talos::runtime_detail::ensureAssocOrdered(talos_rt_gc_lane_v1 *lane,
                                          talos_rt_object_v1 *array) {
  return ensureAssocOrderedImpl(lane, array, allocateOrderBuffer);
}

TALOS_RT_FEATURE_HELPER talos_rt_status
talos::runtime_detail::ensureAssocOrderedWithoutSafepoint(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *array) {
  return ensureAssocOrderedImpl(lane, array,
                                allocateOrderBufferWithoutSafepoint);
}

static talos_rt_status storeAssocTraversalKey(const ContainerHeader &header,
                                              const AssocSlot &slot,
                                              talos_rt_assoc_key_v1 &key,
                                              uint32_t &success) {
  key.kind = header.keyKind;
  key.reserved = 0;
  key.width = header.keyWidth;
  if (header.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    std::vector<uint8_t> stored;
    talos_rt_assoc_key_v1 storedKey;
    talos_rt_status read = readAssocKeyBox(slot.object, stored, storedKey);
    if (read != TALOS_RT_OK)
      return read;
    if (!key.value_data)
      return TALOS_RT_INVALID_ARGUMENT;
    size_t size =
        static_cast<size_t>(header.associativeKey.element->value_size);
    std::memcpy(key.value_data, storedKey.value_data, size);
    if (key.unknown_data) {
      if (storedKey.unknown_data)
        std::memcpy(key.unknown_data, storedKey.unknown_data, size);
      else
        std::memset(key.unknown_data, 0, size);
    }
    key.string = 0;
  } else if (header.keyKind == TALOS_RT_ASSOC_KEY_STRING) {
    key.string = slot.string;
  } else if (header.keyKind == TALOS_RT_ASSOC_KEY_CLASS ||
             header.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD) {
    key.value = 0;
    key.object = slot.object;
    key.unknown = 0;
    key.string = 0;
  } else {
    if (header.keyWidth > 64 && !key.value_data)
      return TALOS_RT_INVALID_ARGUMENT;
    if (header.keyWidth <= 64) {
      key.value = slot.integral;
      key.unknown = 0;
    } else {
      StringView stored;
      talos_rt_status read = readIntegralSlot(header, slot, stored);
      if (read != TALOS_RT_OK)
        return read;
      std::memcpy(key.value_data, stored.bytes,
                  static_cast<size_t>(stored.size));
      if (key.unknown_data)
        std::memset(key.unknown_data, 0, static_cast<size_t>(stored.size));
    }
    key.string = 0;
  }
  success = 1;
  return TALOS_RT_OK;
}

static talos_rt_status loadAssocEndpointKey(const ContainerHeader &header,
                                            const AssocSlot &slot,
                                            NormalizedAssocKey &key) {
  if (header.keyKind == TALOS_RT_ASSOC_KEY_STRING) {
    key.string = slot.string;
    return TALOS_RT_OK;
  }
  if (header.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT ||
      header.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD || header.keyWidth > 64) {
    key.wideIntegral.clear();
    TALOS_RT_TRY {
      return serializeStoredAssocKey(header, slot, key.wideIntegral, 0);
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  }
  key.integral = slot.integral;
  return TALOS_RT_OK;
}

// IEEE 1800-2023 7.9.4–7.9.5 (LRM lines 10380–10381 and 10396–10397)
// require only the smallest or largest index. Scan the table when an
// endpoint is queried for the first time or after its slot was deleted.
static talos_rt_status readAssocEndpoint(talos_rt_object_v1 *array,
                                         talos_rt_assoc_key_v1 &key,
                                         uint32_t &success, int direction) {
  struct Query {
    talos_rt_assoc_key_v1 *key;
    uint32_t *success;
    int direction;
  } query{&key, &success, direction};
  return talos_rt_managed_object_access(
      array, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *query = static_cast<Query *>(opaque);
        auto *header = reinterpret_cast<ContainerHeader *>(object);
        if (header->size == 0)
          return TALOS_RT_OK;
        return accessBuffer(header->buffer, [&](uint8_t *data, uint64_t size) {
          AssocEndpoints *endpoints = assocEndpoints(*header, data, size);
          if (!endpoints)
            return TALOS_RT_INVALID_HANDLE;
          uint64_t stride = assocSlotStride(header->element);
          auto slotAt = [&](uint64_t index) -> const AssocSlot & {
            return *reinterpret_cast<const AssocSlot *>(data + index * stride);
          };
          bool first = query->direction > 0;
          uint64_t &cached = first ? endpoints->first : endpoints->last;
          if (cached == noAssocEndpoint) {
            uint64_t best = noAssocEndpoint;
            NormalizedAssocKey bestKey;
            for (uint64_t index = 0; index < header->capacity; ++index) {
              const AssocSlot &slot = slotAt(index);
              if (slot.hash == emptyAssocHash)
                continue;
              if (best != noAssocEndpoint) {
                int comparison;
                talos_rt_status status =
                    compareAssocSlotWithKey(*header, slot, bestKey, comparison);
                if (status != TALOS_RT_OK)
                  return status;
                if (first ? comparison >= 0 : comparison <= 0)
                  continue;
              }
              talos_rt_status status =
                  loadAssocEndpointKey(*header, slot, bestKey);
              if (status != TALOS_RT_OK)
                return status;
              best = index;
            }
            cached = best;
          }
          if (cached >= header->capacity ||
              slotAt(cached).hash == emptyAssocHash)
            return TALOS_RT_INVALID_HANDLE;
          return storeAssocTraversalKey(*header, slotAt(cached), *query->key,
                                        *query->success);
        });
      },
      &query);
}

static talos_rt_status assocTraverse(talos_rt_gc_lane_v1 *lane,
                                     talos_rt_object_v1 *array,
                                     talos_rt_assoc_key_v1 *inoutKey,
                                     uint32_t *outSuccess, int direction,
                                     bool endpoint) {
  if (!lane || !array || !inoutKey || !outSuccess ||
      (direction != -1 && direction != 1))
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_managed_object_context(array) !=
      talos_rt_managed_lane_context(lane))
    return TALOS_RT_INVALID_HANDLE;
  *outSuccess = 0;
  ContainerHeader preflightHeader;
  talos_rt_status status = snapshotHeader(array, preflightHeader);
  if (status != TALOS_RT_OK ||
      preflightHeader.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  NormalizedAssocKey preflightKey;
  if (!endpoint) {
    status = normalizeAssocKey(talos_rt_managed_object_context(array),
                               preflightHeader, inoutKey, preflightKey);
    if (status != TALOS_RT_OK)
      return status;
    if (preflightKey.ignored) {
      warnIgnoredAssocKey();
      return TALOS_RT_OK;
    }
  }
  ScopedManagedRoot ownerRoot(lane, &array);
  if (ownerRoot.getStatus() != TALOS_RT_OK)
    return ownerRoot.getStatus();
  if (endpoint)
    return readAssocEndpoint(array, *inoutKey, *outSuccess, direction);
  talos_rt_object_v1 *keyObject = preflightKey.object;
  ScopedManagedRoot keyObjectRoot(lane, &keyObject);
  if (keyObjectRoot.getStatus() != TALOS_RT_OK)
    return keyObjectRoot.getStatus();
  talos_rt_string_v1 keyRootValue = preflightKey.string;
  ScopedManagedWordRoot keyRoot(lane, &keyRootValue);
  if (keyRoot.getStatus() != TALOS_RT_OK)
    return keyRoot.getStatus();
  status = ensureAssocOrdered(lane, array);
  preflightKey.object = keyObject;
  preflightKey.string = keyRootValue;
  struct Traverse {
    talos_rt_assoc_key_v1 *key;
    const NormalizedAssocKey *current;
    uint32_t *success;
    int direction;
  } traverse{inoutKey, &preflightKey, outSuccess, direction};
  if (status == TALOS_RT_OK)
    status = talos_rt_managed_object_access(
        array, TALOS_RT_MANAGED_CONTAINER,
        [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
          auto *traverse = static_cast<Traverse *>(opaque);
          if (extent != sizeof(ContainerHeader))
            return TALOS_RT_INVALID_HANDLE;
          auto *header = reinterpret_cast<ContainerHeader *>(object);
          if (header->kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
            return TALOS_RT_INVALID_ARGUMENT;
          if (header->size == 0 || !header->ordered || !header->buffer)
            return TALOS_RT_OK;
          uint64_t stride = assocSlotStride(header->element);
          return accessBuffer(header->ordered, [&](uint8_t *orderData,
                                                   uint64_t orderSize) {
            if (orderSize < header->size * sizeof(uint64_t))
              return TALOS_RT_INVALID_HANDLE;
            auto *indices = reinterpret_cast<uint64_t *>(orderData);
            return accessBuffer(header->buffer, [&](uint8_t *data,
                                                    uint64_t size) {
              if (size < header->capacity * stride)
                return TALOS_RT_INVALID_HANDLE;
              // IEEE 1800-2023 7.9.6–7.9.7 (LRM lines 10412–10415,
              // 10445–10447) permit a starting index absent from the
              // array. Search for the strict successor or predecessor in
              // the same key order used to build the cache.
              uint64_t low = 0;
              uint64_t high = header->size;
              while (low < high) {
                uint64_t middle = low + (high - low) / 2;
                auto *slot = reinterpret_cast<AssocSlot *>(
                    data + indices[middle] * stride);
                int comparison = 0;
                talos_rt_status compared = compareAssocSlotWithKey(
                    *header, *slot, *traverse->current, comparison);
                if (compared != TALOS_RT_OK)
                  return compared;
                if (traverse->direction > 0 ? comparison <= 0 : comparison < 0)
                  low = middle + 1;
                else
                  high = middle;
              }
              int64_t ordinal = traverse->direction > 0
                                    ? static_cast<int64_t>(low)
                                    : static_cast<int64_t>(low) - 1;
              if (ordinal < 0 || static_cast<uint64_t>(ordinal) >= header->size)
                return TALOS_RT_OK;
              uint64_t slotIndex = indices[ordinal];
              if (slotIndex >= header->capacity)
                return TALOS_RT_INVALID_HANDLE;
              auto *slot =
                  reinterpret_cast<AssocSlot *>(data + slotIndex * stride);
              if (slot->hash == emptyAssocHash)
                return TALOS_RT_INVALID_HANDLE;
              return storeAssocTraversalKey(*header, *slot, *traverse->key,
                                            *traverse->success);
            });
          });
        },
        &traverse);
  return status;
}

extern "C" talos_rt_status
talos_rt_v1_assoc_first(talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *array,
                        talos_rt_assoc_key_v1 *inoutKey, uint32_t *outSuccess) {
  return assocTraverse(lane, array, inoutKey, outSuccess, 1, true);
}

extern "C" talos_rt_status
talos_rt_v1_assoc_last(talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *array,
                       talos_rt_assoc_key_v1 *inoutKey, uint32_t *outSuccess) {
  return assocTraverse(lane, array, inoutKey, outSuccess, -1, true);
}

extern "C" talos_rt_status
talos_rt_v1_assoc_next(talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *array,
                       talos_rt_assoc_key_v1 *inoutKey, uint32_t *outSuccess) {
  return assocTraverse(lane, array, inoutKey, outSuccess, 1, false);
}

extern "C" talos_rt_status
talos_rt_v1_assoc_prev(talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *array,
                       talos_rt_assoc_key_v1 *inoutKey, uint32_t *outSuccess) {
  return assocTraverse(lane, array, inoutKey, outSuccess, -1, false);
}

static talos_rt_status snapshotReferencePath(talos_rt_object_v1 *path,
                                             ReferencePathHeader &snapshot) {
  struct Snapshot {
    ReferencePathHeader *output;
  } environment{&snapshot};
  return talos_rt_managed_object_access(
      path, TALOS_RT_MANAGED_REFERENCE_PATH,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        if (extent != sizeof(ReferencePathHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *path = reinterpret_cast<ReferencePathHeader *>(object);
        if (path->descriptor != &referencePathDescriptorToken ||
            !path->element || path->ownerManaged > 2 || path->detached > 1 ||
            path->reserved != 0 ||
            ((path->ownerManaged == 0) != (path->watchOwner == nullptr)) ||
            (path->selector != ReferenceSelector::Index &&
             path->selector != ReferenceSelector::Associative &&
             path->selector != ReferenceSelector::StringCharacter &&
             path->selector != ReferenceSelector::AggregateElement &&
             !isCovergroupReference(path->selector)) ||
            (path->selector == ReferenceSelector::StringCharacter &&
             (path->owner != nullptr || path->detachedValue != nullptr ||
              path->detached != 0 ||
              (path->ownerManaged == 0 && !path->stateValue))) ||
            (path->selector == ReferenceSelector::AggregateElement &&
             (path->owner != nullptr || path->detachedValue != nullptr ||
              path->detached != 0 || path->aggregate.elementSpan == 0 ||
              path->aggregate.ownerBitWidth == 0 ||
              path->aggregate.ownerPlaneSize == 0 ||
              path->aggregate.ownerFourState > 1 ||
              (path->ownerManaged == 0 && !path->stateValue))) ||
            (path->selector != ReferenceSelector::StringCharacter &&
             path->selector != ReferenceSelector::AggregateElement &&
             !isCovergroupReference(path->selector) &&
             (!path->owner || !path->detachedValue)))
          return TALOS_RT_INVALID_HANDLE;
        if (isCovergroupReference(path->selector)) {
          bool string =
              path->coverage.option == TALOS_RT_COVERGROUP_OPTION_COMMENT ||
              path->coverage.option == TALOS_RT_COVERGROUP_OPTION_NAME;
          bool character =
              path->selector == ReferenceSelector::CovergroupCharacter;
          uint32_t width =
              string ? 64
              : path->coverage.option ==
                          TALOS_RT_COVERGROUP_OPTION_MERGE_INSTANCES ||
                      path->coverage.option ==
                          TALOS_RT_COVERGROUP_OPTION_DISTRIBUTE_FIRST
                  ? 1
                  : 32;
          const auto *element = character ? &stringCharacterElement
                                : string  ? &coverageStringElement
                                          : &coverageIntegerElement;
          if ((path->coverage.handle == 0) == (path->coverage.type == 0) ||
              path->owner || path->detachedValue || path->detached ||
              path->element != element || (character && !string) ||
              path->coverage.fieldWidth != width ||
              (string && path->coverage.mask) ||
              (!string && (path->coverage.mask >> width)) ||
              (path->coverage.type && path->ownerManaged == 0 &&
               !path->stateValue) ||
              (path->coverage.handle &&
               (path->watchOwner || path->ownerPayload || path->ownerManaged ||
                path->stateValue || path->stateUnknown || path->stateBitCount)))
            return TALOS_RT_INVALID_HANDLE;
        }
        *static_cast<Snapshot *>(opaque)->output = *path;
        return TALOS_RT_OK;
      },
      &environment);
}

talos_rt_status
talos_rt_reference_path_watch_target(talos_rt_object_v1 *path,
                                     talos_rt_reference_path_watch &watch) {
  // A part of a value climbs to what holds the value, as a store through it
  // does (signalReferenceOwners).
  for (unsigned depth = 0; depth != maxStoredValueDepth; ++depth) {
    ReferencePathHeader snapshot;
    talos_rt_status status = snapshotReferencePath(path, snapshot);
    if (status != TALOS_RT_OK)
      return status;
    // An element removed from its array is watched by itself (13.5.2). A live
    // element watches its array under the ref selector so an equal assignment
    // can move the watch to the outdated copy without waking array readers.
    if (snapshot.selector == ReferenceSelector::Index ||
        snapshot.selector == ReferenceSelector::Associative) {
      watch = {snapshot.detached ? snapshot.detachedValue : snapshot.owner,
               nullptr, 0, 0, !snapshot.detached};
      return TALOS_RT_OK;
    }
    if (isCovergroupReference(snapshot.selector))
      return TALOS_RT_INVALID_HANDLE;
    switch (snapshot.ownerManaged) {
    case 0:
      watch = {nullptr, nullptr, snapshot.ownerPayload,
               snapshot.selector == ReferenceSelector::StringCharacter
                   ? 64
                   : snapshot.aggregate.ownerBitWidth};
      return TALOS_RT_OK;
    case 1:
      watch = {nullptr, snapshot.watchOwner, snapshot.ownerPayload, 0};
      return TALOS_RT_OK;
    default:
      path = snapshot.watchOwner;
      break;
    }
  }
  return TALOS_RT_INVALID_HANDLE;
}

talos_rt_status talos_rt_reference_path_shape(talos_rt_object_v1 *path,
                                              uint64_t valueSize,
                                              uint64_t bitWidth,
                                              uint32_t fourState,
                                              uint32_t managedValue) {
  ReferencePathHeader snapshot;
  talos_rt_status status = snapshotReferencePath(path, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  bool pathFourState =
      (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
  bool pathManaged =
      snapshot.element->kind == TALOS_RT_ELEMENT_CLASS_HANDLE ||
      snapshot.element->kind == TALOS_RT_ELEMENT_STRING ||
      snapshot.element->kind == TALOS_RT_ELEMENT_CONTAINER_HANDLE;
  bool widthMatches = false;
  switch (snapshot.element->kind) {
  case TALOS_RT_ELEMENT_BITS:
  case TALOS_RT_ELEMENT_LOGIC:
    widthMatches = snapshot.element->bit_width == bitWidth;
    break;
  case TALOS_RT_ELEMENT_REAL:
    widthMatches = bitWidth == snapshot.element->value_size * 8;
    break;
  case TALOS_RT_ELEMENT_EVENT:
    widthMatches = bitWidth == 64;
    break;
  case TALOS_RT_ELEMENT_CLASS_HANDLE:
  case TALOS_RT_ELEMENT_STRING:
  case TALOS_RT_ELEMENT_CONTAINER_HANDLE:
    widthMatches = bitWidth == sizeof(talos_rt_managed_word_v1) * 8;
    break;
  case TALOS_RT_ELEMENT_AGGREGATE:
    // Fixed aggregate descriptors store byte capacity; typed references carry
    // the exact provenance span, which may end in a partial byte.
    widthMatches = bitWidth && bitWidth / 8 + (bitWidth % 8 != 0) ==
                                   snapshot.element->value_size;
    break;
  default:
    return TALOS_RT_INVALID_DESIGN;
  }
  return snapshot.element->value_size == valueSize && widthMatches &&
                 pathFourState == (fourState != 0) &&
                 pathManaged == (managedValue != 0)
             ? TALOS_RT_OK
             : TALOS_RT_ARGUMENT_MISMATCH;
}

talos_rt_status
talos_rt_reference_path_element(talos_rt_object_v1 *path,
                                const talos_rt_element_type_v1 **outElement) {
  if (!outElement)
    return TALOS_RT_INVALID_ARGUMENT;
  ReferencePathHeader snapshot;
  talos_rt_status status = snapshotReferencePath(path, snapshot);
  if (status == TALOS_RT_OK)
    *outElement = snapshot.element;
  return status;
}

static talos_rt_status
ensureReferencePathCurrent(talos_rt_object_v1 *path,
                           ReferencePathHeader &snapshot);
static bool aggregateReferenceOffset(const ReferencePathHeader &path,
                                     uint64_t &offset);

namespace {

struct ReferenceIndexSlot {
  uint64_t hash;
  uint64_t ordinalPlusOne;
};

struct ReferenceBinding {
  talos_rt_object_v1 *owner;
  uint64_t payload;
  uint32_t managed;
  uint64_t bitOffset = 0;
  bool invalid = false;
};

static bool referenceBinding(const ReferencePathHeader &path,
                             ReferenceBinding &binding) {
  binding = {path.watchOwner, path.ownerPayload, path.ownerManaged};
  // Independently captured member views still denote the same variable.
  // Normalize their physical binding for lookup, retaining the original typed
  // view in the path itself for checked loads and managed lifetime tracing.
  while (binding.managed == 2) {
    ReferencePathHeader parent;
    if (snapshotReferencePath(binding.owner, parent) != TALOS_RT_OK)
      return false;
    if (parent.selector != ReferenceSelector::AggregateElement)
      break;
    uint64_t offset = 0;
    // An enclosing fixed-array select outside its bounds names no storage slot
    // (IEEE 1800-2023 7.4.6), but a reference through its default still has a
    // valid identity without failing lookup.
    if (!aggregateReferenceOffset(parent, offset)) {
      binding = {path.watchOwner, path.ownerPayload, path.ownerManaged, 0,
                 true};
      return true;
    }
    if (offset > UINT64_MAX - binding.bitOffset)
      return false;
    binding.bitOffset += offset;
    binding.owner = parent.watchOwner;
    binding.payload = parent.ownerPayload;
    binding.managed = parent.ownerManaged;
  }
  if (binding.managed == 0) {
    if (binding.bitOffset > INT64_MAX)
      return false;
    binding.payload = talos_rt_v1_native_handle_offset(
        binding.payload, static_cast<int64_t>(binding.bitOffset));
    binding.bitOffset = 0;
  } else if (binding.managed == 1 && (binding.bitOffset & 7) == 0) {
    uint64_t bytes = binding.bitOffset / 8;
    if (bytes > UINT64_MAX - binding.payload)
      return false;
    binding.payload += bytes;
    binding.bitOffset = 0;
  }
  return true;
}

// The identity of a path's element key: its canonical bytes, or for an
// index with X or Z bits, which the path keeps so that every access through it
// is invalid, its planes. The path's owner must not be locked.
static talos_rt_status referenceAssocKeyBytes(const ReferencePathHeader &path,
                                              std::vector<uint8_t> &bytes) {
  ContainerHeader owner;
  talos_rt_status status = snapshotHeader(path.owner, owner);
  if (status != TALOS_RT_OK)
    return status;
  std::vector<uint8_t> storage;
  talos_rt_assoc_key_v1 key;
  status = readAssocKeyBox(path.key.object, storage, key);
  if (status != TALOS_RT_OK)
    return status;
  // A leading byte keeps the two spellings apart.
  TALOS_RT_TRY { bytes.assign(1, 0); }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  AssocKeySerializer serializer(talos_rt_managed_object_context(path.owner),
                                owner.associativeKey.plan, bytes);
  status =
      serializer.serialize(static_cast<const uint8_t *>(key.value_data),
                           static_cast<const uint8_t *>(key.unknown_data), 0);
  if (status != TALOS_RT_OK || !serializer.invalid)
    return status;
  TALOS_RT_TRY {
    bytes.assign(1, 1);
    bytes.insert(bytes.end(), storage.begin(), storage.end());
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  return TALOS_RT_OK;
}

static talos_rt_status referenceIdentityHash(const ReferencePathHeader &path,
                                             uint64_t &hash) {
  ReferenceBinding binding;
  if (!referenceBinding(path, binding))
    return TALOS_RT_INVALID_HANDLE;
  hash = TALOS_STABLE_HASH_OFFSET_BASIS;
  auto append = [&](uint64_t word) {
    hash = talos_stable_hash_append_uint_le(hash, word, 8);
  };
  append(static_cast<uint32_t>(path.selector));
  append(reinterpret_cast<uintptr_t>(binding.owner));
  append(binding.payload);
  append(binding.managed);
  append(binding.bitOffset);
  append(binding.invalid ? 1 : 0);
  append(reinterpret_cast<uintptr_t>(path.stateValue));
  append(reinterpret_cast<uintptr_t>(path.stateUnknown));
  append(path.stateBitCount);
  if (path.selector == ReferenceSelector::Index) {
    append(static_cast<uint64_t>(path.index));
  } else if (path.key.kind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    std::vector<uint8_t> bytes;
    talos_rt_status status = referenceAssocKeyBytes(path, bytes);
    if (status != TALOS_RT_OK)
      return status;
    append(path.key.kind);
    append(
        hashBytes(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
  } else {
    append(path.key.kind);
    append(path.key.width);
    append(path.key.value);
    append(path.key.unknown);
    for (talos_rt_string_v1 word : {path.key.string, path.keyUnknown}) {
      HashedStringView view;
      talos_rt_status status = readString(word, view);
      if (status != TALOS_RT_OK)
        return status;
      append(view.hash);
      append(view.size);
    }
  }
  hash = mixAssocHash(hash);
  return TALOS_RT_OK;
}

static bool sameReferenceIdentity(const ReferencePathHeader &left,
                                  const ReferencePathHeader &right) {
  ReferenceBinding a, b;
  if (!referenceBinding(left, a) || !referenceBinding(right, b))
    return false;
  if (left.selector != right.selector || left.owner != right.owner ||
      a.owner != b.owner || a.payload != b.payload || a.managed != b.managed ||
      a.bitOffset != b.bitOffset || a.invalid != b.invalid ||
      left.stateValue != right.stateValue ||
      left.stateUnknown != right.stateUnknown ||
      left.stateBitCount != right.stateBitCount)
    return false;
  if (left.selector == ReferenceSelector::Index)
    return left.index == right.index;
  if (left.key.kind == TALOS_RT_ASSOC_KEY_ELEMENT ||
      right.key.kind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    std::vector<uint8_t> leftBytes;
    std::vector<uint8_t> rightBytes;
    return left.key.kind == right.key.kind &&
           referenceAssocKeyBytes(left, leftBytes) == TALOS_RT_OK &&
           referenceAssocKeyBytes(right, rightBytes) == TALOS_RT_OK &&
           leftBytes == rightBytes;
  }
  if (left.key.kind != right.key.kind || left.key.width != right.key.width ||
      left.key.value != right.key.value ||
      left.key.unknown != right.key.unknown)
    return false;
  auto sameString = [](talos_rt_string_v1 lhs, talos_rt_string_v1 rhs) {
    if (lhs == rhs)
      return true;
    StringView a, b;
    return readString(lhs, a) == TALOS_RT_OK &&
           readString(rhs, b) == TALOS_RT_OK && a.size == b.size &&
           std::memcmp(a.bytes, b.bytes, static_cast<size_t>(a.size)) == 0;
  };
  return sameString(left.key.string, right.key.string) &&
         sameString(left.keyUnknown, right.keyUnknown);
}

static talos_rt_status indexContainerReferences(talos_rt_gc_lane_v1 *lane,
                                                talos_rt_object_v1 *container,
                                                talos_rt_object_v1 *addedPath,
                                                uint64_t addedOrdinal) {
  ContainerHeader header;
  talos_rt_status status = snapshotHeader(container, header);
  if (status != TALOS_RT_OK || header.referenceCount == 0)
    return status;
  bool rebuild = !header.referenceIndex ||
                 header.referenceCount > header.referenceIndexCapacity / 2;
  uint64_t capacity = header.referenceIndexCapacity;
  talos_rt_object_v1 *index = header.referenceIndex;
  if (rebuild) {
    capacity = 4;
    while (header.referenceCount > capacity / 2) {
      if (capacity > UINT64_MAX / 2)
        return TALOS_RT_OUT_OF_RESOURCES;
      capacity *= 2;
    }
    status = allocateBuffer(lane, capacity, sizeof(ReferenceIndexSlot), &index);
    if (status != TALOS_RT_OK)
      return status;
  } else if (!addedPath) {
    return TALOS_RT_OK;
  }
  status = accessBuffer(index, [&](uint8_t *data, uint64_t bytes) {
    if (capacity > bytes / sizeof(ReferenceIndexSlot))
      return TALOS_RT_INVALID_HANDLE;
    auto *slots = reinterpret_cast<ReferenceIndexSlot *>(data);
    if (rebuild)
      std::memset(slots, 0, capacity * sizeof(ReferenceIndexSlot));
    auto insert = [&](talos_rt_object_v1 *path, uint64_t ordinal) {
      ReferencePathHeader snapshot;
      talos_rt_status result = snapshotReferencePath(path, snapshot);
      if (result != TALOS_RT_OK)
        return result;
      if (snapshot.detached || snapshot.owner != container)
        return TALOS_RT_OK;
      uint64_t hash = 0;
      result = referenceIdentityHash(snapshot, hash);
      if (result != TALOS_RT_OK)
        return result;
      uint64_t slot = hash & (capacity - 1);
      while (slots[slot].ordinalPlusOne)
        slot = (slot + 1) & (capacity - 1);
      slots[slot] = {hash, ordinal + 1};
      return TALOS_RT_OK;
    };
    if (!rebuild)
      return insert(addedPath, addedOrdinal);
    return accessBuffer(header.referenceBuffer, [&](uint8_t *registry,
                                                    uint64_t registryBytes) {
      if (header.referenceCount > registryBytes / sizeof(void *))
        return TALOS_RT_INVALID_HANDLE;
      auto **references = reinterpret_cast<talos_rt_object_v1 **>(registry);
      for (uint64_t ordinal = 0; ordinal != header.referenceCount; ++ordinal) {
        talos_rt_object_v1 *path = nullptr;
        talos_rt_status result =
            talos_rt_v1_weak_get(references[ordinal], &path);
        if (result != TALOS_RT_OK)
          return result;
        if (path && (result = insert(path, ordinal)) != TALOS_RT_OK)
          return result;
      }
      return TALOS_RT_OK;
    });
  });
  if (status != TALOS_RT_OK || !rebuild)
    return status;
  struct Publish {
    talos_rt_object_v1 *index;
    uint64_t capacity;
  } publish{index, capacity};
  return talos_rt_managed_object_access(
      container, TALOS_RT_MANAGED_CONTAINER,
      [](void *opaque, uint8_t *data, uint64_t extent) {
        if (extent != sizeof(ContainerHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *publish = static_cast<Publish *>(opaque);
        auto *header = reinterpret_cast<ContainerHeader *>(data);
        header->referenceIndex = publish->index;
        header->referenceIndexCapacity = publish->capacity;
        return TALOS_RT_OK;
      },
      &publish);
}

static talos_rt_status findContainerReference(talos_rt_gc_lane_v1 *lane,
                                              talos_rt_object_v1 *container,
                                              const ReferencePathHeader &wanted,
                                              talos_rt_object_v1 **outPath) {
  talos_rt_status status = indexContainerReferences(lane, container);
  if (status != TALOS_RT_OK)
    return status;
  ContainerHeader owner;
  status = snapshotHeader(container, owner);
  if (status != TALOS_RT_OK || owner.referenceCount == 0)
    return status;
  uint64_t hash = 0;
  status = referenceIdentityHash(wanted, hash);
  if (status != TALOS_RT_OK)
    return status;
  return accessBuffer(owner.referenceIndex, [&](uint8_t *data, uint64_t bytes) {
    if (owner.referenceIndexCapacity > bytes / sizeof(ReferenceIndexSlot))
      return TALOS_RT_INVALID_HANDLE;
    auto *slots = reinterpret_cast<ReferenceIndexSlot *>(data);
    return accessBuffer(owner.referenceBuffer, [&](uint8_t *registry,
                                                   uint64_t registryBytes) {
      if (owner.referenceCount > registryBytes / sizeof(void *))
        return TALOS_RT_INVALID_HANDLE;
      auto **references = reinterpret_cast<talos_rt_object_v1 **>(registry);
      uint64_t slot = hash & (owner.referenceIndexCapacity - 1);
      while (slots[slot].ordinalPlusOne) {
        uint64_t ordinal = slots[slot].ordinalPlusOne - 1;
        if (ordinal >= owner.referenceCount)
          return TALOS_RT_INVALID_HANDLE;
        if (slots[slot].hash == hash) {
          talos_rt_object_v1 *path = nullptr;
          talos_rt_status result =
              talos_rt_v1_weak_get(references[ordinal], &path);
          if (result != TALOS_RT_OK)
            return result;
          ReferencePathHeader snapshot;
          if (path) {
            result = snapshotReferencePath(path, snapshot);
            if (result != TALOS_RT_OK)
              return result;
            if (!snapshot.detached && sameReferenceIdentity(snapshot, wanted)) {
              result = ensureReferencePathCurrent(path, snapshot);
              if (result != TALOS_RT_OK)
                return result;
              if (!snapshot.detached) {
                *outPath = path;
                return TALOS_RT_OK;
              }
            }
          }
        }
        slot = (slot + 1) & (owner.referenceIndexCapacity - 1);
      }
      return TALOS_RT_OK;
    });
  });
}

} // namespace

static talos_rt_status
allocateDetachedValue(talos_rt_gc_lane_v1 *lane,
                      const talos_rt_element_type_v1 *element,
                      talos_rt_object_v1 **outValue) {
  talos_rt_status status =
      allocateBuffer(lane, 1, elementStride(element), outValue);
  if (status != TALOS_RT_OK)
    return status;
  return accessBuffer(*outValue, [&](uint8_t *data, uint64_t size) {
    if (size < elementStride(element))
      return TALOS_RT_INVALID_HANDLE;
    initializeElementRange(element, data, 1);
    return TALOS_RT_OK;
  });
}

extern "C" talos_rt_status talos_rt_v1_reference_path_index_create(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *container, int64_t index,
    talos_rt_object_v1 *watchOwner, uint64_t ownerPayload,
    uint32_t ownerManaged, uint8_t *stateValue, uint8_t *stateUnknown,
    uint64_t stateBitCount, talos_rt_object_v1 **outPath) {
  if (!lane || !container || !outPath || ownerManaged > 2)
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_managed_object_context(container) !=
      talos_rt_managed_lane_context(lane))
    return TALOS_RT_INVALID_HANDLE;
  if ((ownerManaged == 0 && watchOwner) ||
      (ownerManaged != 0 &&
       (!watchOwner || talos_rt_managed_object_context(watchOwner) !=
                           talos_rt_managed_lane_context(lane))))
    return TALOS_RT_INVALID_HANDLE;
  *outPath = nullptr;
  ContainerHeader owner;
  talos_rt_status status = snapshotHeader(container, owner);
  if (status != TALOS_RT_OK ||
      owner.kind == TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  ReferencePathHeader wanted{};
  wanted.owner = container;
  wanted.selector = ReferenceSelector::Index;
  wanted.watchOwner = watchOwner;
  wanted.ownerPayload = ownerPayload;
  wanted.ownerManaged = ownerManaged;
  wanted.stateValue = stateValue;
  wanted.stateUnknown = stateUnknown;
  wanted.stateBitCount = stateBitCount;
  wanted.index = index;
  status = findContainerReference(lane, container, wanted, outPath);
  if (status != TALOS_RT_OK || *outPath)
    return status;
  ScopedManagedRoot ownerRoot(lane, &container);
  if (ownerRoot.getStatus() != TALOS_RT_OK)
    return ownerRoot.getStatus();
  ScopedManagedRoot watchRoot(lane, &watchOwner);
  if (watchRoot.getStatus() != TALOS_RT_OK)
    return watchRoot.getStatus();
  talos_rt_object_v1 *detachedValue = nullptr;
  status = allocateDetachedValue(lane, owner.element, &detachedValue);
  if (status != TALOS_RT_OK)
    return status;
  ScopedManagedRoot detachedRoot(lane, &detachedValue);
  if (detachedRoot.getStatus() != TALOS_RT_OK)
    return detachedRoot.getStatus();
  status = accessBuffer(detachedValue, [&](uint8_t *data, uint64_t size) {
    if (size < elementStride(owner.element))
      return TALOS_RT_INVALID_HANDLE;
    void *unknown = (owner.element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
                        ? data + owner.element->value_size
                        : nullptr;
    return talos_rt_v1_container_read(container, index, data, unknown);
  });
  if (status != TALOS_RT_OK)
    return status;
  talos_rt_object_v1 *path = nullptr;
  status = talos_rt_managed_allocate(
      lane, TALOS_RT_MANAGED_REFERENCE_PATH, sizeof(ReferencePathHeader),
      alignof(ReferencePathHeader), &referencePathDescriptorToken, &path);
  if (status != TALOS_RT_OK)
    return status;
  struct Initialize {
    talos_rt_object_v1 *owner;
    const talos_rt_element_type_v1 *element;
    int64_t index;
    talos_rt_object_v1 *watchOwner;
    uint64_t ownerPayload;
    uint32_t ownerManaged;
    uint8_t *stateValue;
    uint8_t *stateUnknown;
    uint64_t stateBitCount;
    talos_rt_object_v1 *detachedValue;
  } initialize{container,     owner.element, index,      watchOwner,
               ownerPayload,  ownerManaged,  stateValue, stateUnknown,
               stateBitCount, detachedValue};
  status = talos_rt_managed_object_access(
      path, TALOS_RT_MANAGED_REFERENCE_PATH,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        if (extent != sizeof(ReferencePathHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *initialize = static_cast<Initialize *>(opaque);
        auto *path = reinterpret_cast<ReferencePathHeader *>(object);
        path->descriptor = &referencePathDescriptorToken;
        path->owner = initialize->owner;
        path->element = initialize->element;
        path->selector = ReferenceSelector::Index;
        path->ownerManaged = initialize->ownerManaged;
        path->index = initialize->index;
        path->watchOwner = initialize->watchOwner;
        path->ownerPayload = initialize->ownerPayload;
        path->stateValue = initialize->stateValue;
        path->stateUnknown = initialize->stateUnknown;
        path->stateBitCount = initialize->stateBitCount;
        path->detachedValue = initialize->detachedValue;
        path->detached = 0;
        return TALOS_RT_OK;
      },
      &initialize);
  if (status == TALOS_RT_OK)
    status = registerContainerReference(lane, container, path);
  if (status == TALOS_RT_OK)
    *outPath = path;
  return status;
}

extern "C" talos_rt_status talos_rt_v1_reference_path_assoc_create(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *array,
    const talos_rt_assoc_key_v1 *key, talos_rt_object_v1 *watchOwner,
    uint64_t ownerPayload, uint32_t ownerManaged, uint8_t *stateValue,
    uint8_t *stateUnknown, uint64_t stateBitCount,
    talos_rt_object_v1 **outPath) {
  if (!lane || !array || !key || !outPath || ownerManaged > 2)
    return TALOS_RT_INVALID_ARGUMENT;
  if (talos_rt_managed_object_context(array) !=
      talos_rt_managed_lane_context(lane))
    return TALOS_RT_INVALID_HANDLE;
  if ((ownerManaged == 0 && watchOwner) ||
      (ownerManaged != 0 &&
       (!watchOwner || talos_rt_managed_object_context(watchOwner) !=
                           talos_rt_managed_lane_context(lane))))
    return TALOS_RT_INVALID_HANDLE;
  *outPath = nullptr;
  ContainerHeader owner;
  talos_rt_status status = snapshotHeader(array, owner);
  if (status != TALOS_RT_OK ||
      owner.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  NormalizedAssocKey normalized;
  status = normalizeAssocKey(talos_rt_managed_object_context(array), owner, key,
                             normalized);
  if (status != TALOS_RT_OK)
    return status;
  ScopedManagedRoot ownerRoot(lane, &array);
  if (ownerRoot.getStatus() != TALOS_RT_OK)
    return ownerRoot.getStatus();
  ScopedManagedRoot watchRoot(lane, &watchOwner);
  if (watchRoot.getStatus() != TALOS_RT_OK)
    return watchRoot.getStatus();
  ScopedManagedRoot keyObjectRoot(lane, &normalized.object);
  if (keyObjectRoot.getStatus() != TALOS_RT_OK)
    return keyObjectRoot.getStatus();
  bool integralKey = owner.keyKind == TALOS_RT_ASSOC_KEY_UNSIGNED ||
                     owner.keyKind == TALOS_RT_ASSOC_KEY_SIGNED;
  // The path keeps its own copy of an element key, as an inserted entry does.
  if (owner.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    status = createAssocKeyBox(lane, owner, key, &normalized.object);
    if (status != TALOS_RT_OK)
      return status;
  }
  talos_rt_string_v1 keyRootValue = normalized.string;
  if (integralKey && owner.keyWidth > 64) {
    status = createString(
        lane, reinterpret_cast<const char *>(normalized.wideIntegral.data()),
        normalized.wideIntegral.size(), &keyRootValue);
    if (status != TALOS_RT_OK)
      return status;
  }
  ScopedManagedWordRoot keyRoot(lane, &keyRootValue);
  if (keyRoot.getStatus() != TALOS_RT_OK)
    return keyRoot.getStatus();
  talos_rt_string_v1 keyUnknown = 0;
  if (integralKey && owner.keyWidth > 64 && key->unknown_data != nullptr) {
    uint64_t byteCount = (owner.keyWidth + 7) / 8;
    std::vector<uint8_t> unknownBytes;
    TALOS_RT_TRY {
      auto *unknown = static_cast<const uint8_t *>(key->unknown_data);
      unknownBytes.assign(unknown, unknown + byteCount);
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
    if (owner.keyWidth % 8 != 0)
      unknownBytes.back() &=
          static_cast<uint8_t>((1u << (owner.keyWidth % 8)) - 1);
    if (std::any_of(unknownBytes.begin(), unknownBytes.end(),
                    [](uint8_t byte) { return byte != 0; })) {
      status = createString(lane,
                            reinterpret_cast<const char *>(unknownBytes.data()),
                            unknownBytes.size(), &keyUnknown);
      if (status != TALOS_RT_OK)
        return status;
    }
  }
  ScopedManagedWordRoot keyUnknownRoot(lane, &keyUnknown);
  if (keyUnknownRoot.getStatus() != TALOS_RT_OK)
    return keyUnknownRoot.getStatus();
  ReferencePathHeader wanted{};
  wanted.owner = array;
  wanted.selector = ReferenceSelector::Associative;
  wanted.watchOwner = watchOwner;
  wanted.ownerPayload = ownerPayload;
  wanted.ownerManaged = ownerManaged;
  wanted.stateValue = stateValue;
  wanted.stateUnknown = stateUnknown;
  wanted.stateBitCount = stateBitCount;
  wanted.key = *key;
  wanted.keyUnknown = keyUnknown;
  if (owner.keyKind == TALOS_RT_ASSOC_KEY_STRING) {
    wanted.key.value = 0;
    wanted.key.unknown = 0;
    wanted.key.string = keyRootValue;
  } else if (owner.keyKind == TALOS_RT_ASSOC_KEY_CLASS ||
             owner.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD ||
             owner.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
    wanted.key.object = normalized.object;
    wanted.key.unknown = 0;
    wanted.key.string = 0;
  } else if (owner.keyWidth <= 64) {
    wanted.key.value = normalized.integral;
    wanted.key.string = 0;
  } else {
    wanted.key.value = 0;
    wanted.key.unknown = 0;
    wanted.key.string = keyRootValue;
  }
  // An invalid key never aliases an entry in the array (IEEE 1800-2023 7.8.6),
  // so keep each path unshared and unregistered.
  if (!normalized.ignored) {
    status = findContainerReference(lane, array, wanted, outPath);
    if (status != TALOS_RT_OK || *outPath)
      return status;
  }
  talos_rt_object_v1 *detachedValue = nullptr;
  status = allocateDetachedValue(lane, owner.element, &detachedValue);
  if (status != TALOS_RT_OK)
    return status;
  ScopedManagedRoot detachedRoot(lane, &detachedValue);
  if (detachedRoot.getStatus() != TALOS_RT_OK)
    return detachedRoot.getStatus();
  status = accessBuffer(detachedValue, [&](uint8_t *data, uint64_t size) {
    if (size < elementStride(owner.element))
      return TALOS_RT_INVALID_HANDLE;
    void *unknown = (owner.element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
                        ? data + owner.element->value_size
                        : nullptr;
    uint32_t present = 0;
    return readAssocElement<false>(array, key, data, unknown, &present);
  });
  if (status != TALOS_RT_OK)
    return status;
  talos_rt_object_v1 *path = nullptr;
  status = talos_rt_managed_allocate(
      lane, TALOS_RT_MANAGED_REFERENCE_PATH, sizeof(ReferencePathHeader),
      alignof(ReferencePathHeader), &referencePathDescriptorToken, &path);
  if (status == TALOS_RT_OK) {
    struct Initialize {
      talos_rt_object_v1 *owner;
      const talos_rt_element_type_v1 *element;
      talos_rt_assoc_key_v1 key;
      talos_rt_string_v1 keyUnknown;
      talos_rt_object_v1 *watchOwner;
      uint64_t ownerPayload;
      uint32_t ownerManaged;
      uint8_t *stateValue;
      uint8_t *stateUnknown;
      uint64_t stateBitCount;
      talos_rt_object_v1 *detachedValue;
    } initialize{array,        owner.element, *key,         keyUnknown,
                 watchOwner,   ownerPayload,  ownerManaged, stateValue,
                 stateUnknown, stateBitCount, detachedValue};
    if (owner.keyKind == TALOS_RT_ASSOC_KEY_STRING) {
      initialize.key.value = 0;
      initialize.key.unknown = 0;
      initialize.key.string = keyRootValue;
    } else if (owner.keyKind == TALOS_RT_ASSOC_KEY_CLASS ||
               owner.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD ||
               owner.keyKind == TALOS_RT_ASSOC_KEY_ELEMENT) {
      initialize.key.object = normalized.object;
      initialize.key.unknown = 0;
      initialize.key.string = 0;
    } else if (owner.keyWidth <= 64) {
      initialize.key.value = normalized.integral;
      initialize.key.string = 0;
    } else {
      initialize.key.value = 0;
      initialize.key.unknown = 0;
      initialize.key.string = keyRootValue;
    }
    status = talos_rt_managed_object_access(
        path, TALOS_RT_MANAGED_REFERENCE_PATH,
        [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
          if (extent != sizeof(ReferencePathHeader))
            return TALOS_RT_INVALID_HANDLE;
          auto *initialize = static_cast<Initialize *>(opaque);
          auto *path = reinterpret_cast<ReferencePathHeader *>(object);
          path->descriptor = &referencePathDescriptorToken;
          path->owner = initialize->owner;
          path->element = initialize->element;
          path->selector = ReferenceSelector::Associative;
          path->key = initialize->key;
          path->keyUnknown = initialize->keyUnknown;
          path->watchOwner = initialize->watchOwner;
          path->ownerPayload = initialize->ownerPayload;
          path->ownerManaged = initialize->ownerManaged;
          path->stateValue = initialize->stateValue;
          path->stateUnknown = initialize->stateUnknown;
          path->stateBitCount = initialize->stateBitCount;
          path->detachedValue = initialize->detachedValue;
          path->detached = 0;
          return TALOS_RT_OK;
        },
        &initialize);
  }
  if (status != TALOS_RT_OK)
    return status;
  ScopedManagedRoot pathRoot(lane, &path);
  if (pathRoot.getStatus() != TALOS_RT_OK)
    return pathRoot.getStatus();
  if (normalized.ignored) {
    // Isolate any containers in a user default so references through an invalid
    // key cannot mutate the array's default in place (IEEE 1800-2023 7.8.6,
    // 7.9.11).
    if (owner.hasDefault && holdsContainers(owner.element->trace)) {
      std::vector<uint8_t> raw;
      status = accessBuffer(detachedValue, [&](uint8_t *data, uint64_t size) {
        uint64_t stride = elementStride(owner.element);
        if (size < stride || stride > SIZE_MAX)
          return TALOS_RT_INVALID_HANDLE;
        TALOS_RT_TRY {
          raw.assign(data, data + static_cast<size_t>(stride));
        }
        TALOS_RT_CATCH(const std::bad_alloc &) {
          return TALOS_RT_OUT_OF_MEMORY;
        }
        return TALOS_RT_OK;
      });
      if (status != TALOS_RT_OK)
        return status;
      std::vector<uint8_t> cloned;
      const void *unknown = (owner.element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
                                ? raw.data() + owner.element->value_size
                                : nullptr;
      status = prepareElementValue(lane, talos_rt_managed_lane_context(lane),
                                   owner.element, raw.data(), unknown, cloned);
      if (status != TALOS_RT_OK)
        return status;
      status = accessBuffer(detachedValue, [&](uint8_t *data, uint64_t size) {
        if (cloned.size() > size)
          return TALOS_RT_INVALID_HANDLE;
        std::memcpy(data, cloned.data(), cloned.size());
        return TALOS_RT_OK;
      });
      if (status != TALOS_RT_OK)
        return status;
    }
    *outPath = path;
    return TALOS_RT_OK;
  }
  status = registerContainerReference(lane, array, path);
  if (status == TALOS_RT_OK) {
    *outPath = path;
  }
  return status;
}

extern "C" talos_rt_status talos_rt_v1_reference_path_covergroup_option_create(
    talos_rt_gc_lane_v1 *lane, uint64_t handle, uint64_t typeID,
    uint64_t itemID, uint32_t option, uint64_t mask, int64_t index,
    uint32_t character, talos_rt_object_v1 *watchOwner, uint64_t ownerPayload,
    uint32_t ownerManaged, uint8_t *stateValue, uint8_t *stateUnknown,
    uint64_t stateBitCount, talos_rt_object_v1 **outPath) {
  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  bool string = option == TALOS_RT_COVERGROUP_OPTION_COMMENT ||
                option == TALOS_RT_COVERGROUP_OPTION_NAME;
  if (!context || !outPath || character > 1 || (character && !string) ||
      ownerManaged > 2 ||
      (typeID &&
       ((ownerManaged == 0 && (!stateValue || watchOwner)) ||
        (ownerManaged != 0 && (!watchOwner || talos_rt_managed_object_context(
                                                  watchOwner) != context)))) ||
      (handle && (watchOwner || ownerPayload || ownerManaged || stateValue ||
                  stateUnknown || stateBitCount)))
    return TALOS_RT_INVALID_ARGUMENT;
  *outPath = nullptr;
  talos_rt_status status = talos_rt_covergroup_validate_option_reference(
      context, handle, typeID, itemID, option);
  if (status != TALOS_RT_OK)
    return status;
  ScopedManagedRoot watchRoot(lane, &watchOwner);
  if (watchRoot.getStatus() != TALOS_RT_OK)
    return watchRoot.getStatus();
  uint32_t width = string ? 64
                   : option == TALOS_RT_COVERGROUP_OPTION_MERGE_INSTANCES ||
                           option == TALOS_RT_COVERGROUP_OPTION_DISTRIBUTE_FIRST
                       ? 1
                       : 32;
  if (typeID) {
    uint64_t previous = 0;
    status = talos_rt_v1_argument_ref_load(
        context, stateValue, stateUnknown, stateBitCount, watchOwner,
        ownerPayload, ownerManaged, width, (width + 7) / 8, 0,
        string ? TALOS_RT_ARGUMENT_VALUE_STRING : TALOS_RT_ARGUMENT_VALUE_BITS,
        &previous, nullptr);
    if (status != TALOS_RT_OK)
      return status;
  }
  ReferencePathHeader captured{};
  captured.descriptor = &referencePathDescriptorToken;
  captured.element = character ? &stringCharacterElement
                     : string  ? &coverageStringElement
                               : &coverageIntegerElement;
  captured.selector = character ? ReferenceSelector::CovergroupCharacter
                                : ReferenceSelector::CovergroupOption;
  captured.index = index;
  captured.watchOwner = watchOwner;
  captured.ownerPayload = ownerPayload;
  captured.ownerManaged = ownerManaged;
  captured.stateValue = stateValue;
  captured.stateUnknown = stateUnknown;
  captured.stateBitCount = stateBitCount;
  captured.coverage.handle = handle;
  captured.coverage.type = typeID;
  captured.coverage.item = itemID;
  captured.coverage.option = option;
  captured.coverage.fieldWidth = width;
  captured.coverage.mask = string ? 0 : mask & ((uint64_t{1} << width) - 1);
  talos_rt_object_v1 *path = nullptr;
  status = talos_rt_managed_allocate(
      lane, TALOS_RT_MANAGED_REFERENCE_PATH, sizeof(ReferencePathHeader),
      alignof(ReferencePathHeader), &referencePathDescriptorToken, &path);
  if (status != TALOS_RT_OK)
    return status;
  status = talos_rt_managed_object_access(
      path, TALOS_RT_MANAGED_REFERENCE_PATH,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        if (extent != sizeof(ReferencePathHeader))
          return TALOS_RT_INVALID_HANDLE;
        *reinterpret_cast<ReferencePathHeader *>(object) =
            *static_cast<ReferencePathHeader *>(opaque);
        return TALOS_RT_OK;
      },
      &captured);
  if (status == TALOS_RT_OK)
    *outPath = path;
  return status;
}

extern "C" talos_rt_status talos_rt_v1_reference_path_string_character_create(
    talos_rt_gc_lane_v1 *lane, talos_rt_string_v1 string, int64_t index,
    talos_rt_object_v1 *watchOwner, uint64_t ownerPayload,
    uint32_t ownerManaged, uint8_t *stateValue, uint8_t *stateUnknown,
    uint64_t stateBitCount, talos_rt_object_v1 **outPath) {
  if (!lane || !outPath || ownerManaged > 2 ||
      (ownerManaged == 0 && (!stateValue || watchOwner)) ||
      (ownerManaged != 0 &&
       (!watchOwner || talos_rt_managed_object_context(watchOwner) !=
                           talos_rt_managed_lane_context(lane))))
    return TALOS_RT_INVALID_ARGUMENT;
  (void)string;
  *outPath = nullptr;
  ScopedManagedRoot watchRoot(lane, &watchOwner);
  if (watchRoot.getStatus() != TALOS_RT_OK)
    return watchRoot.getStatus();
  talos_rt_object_v1 *path = nullptr;
  talos_rt_status status = talos_rt_managed_allocate(
      lane, TALOS_RT_MANAGED_REFERENCE_PATH, sizeof(ReferencePathHeader),
      alignof(ReferencePathHeader), &referencePathDescriptorToken, &path);
  if (status != TALOS_RT_OK)
    return status;
  struct Initialize {
    int64_t index;
    talos_rt_object_v1 *watchOwner;
    uint64_t ownerPayload;
    uint32_t ownerManaged;
    uint8_t *stateValue;
    uint8_t *stateUnknown;
    uint64_t stateBitCount;
  } initialize{index,      watchOwner,   ownerPayload, ownerManaged,
               stateValue, stateUnknown, stateBitCount};
  status = talos_rt_managed_object_access(
      path, TALOS_RT_MANAGED_REFERENCE_PATH,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        if (extent != sizeof(ReferencePathHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *initialize = static_cast<Initialize *>(opaque);
        auto *path = reinterpret_cast<ReferencePathHeader *>(object);
        path->descriptor = &referencePathDescriptorToken;
        path->owner = nullptr;
        path->element = &stringCharacterElement;
        path->selector = ReferenceSelector::StringCharacter;
        path->ownerManaged = initialize->ownerManaged;
        path->index = initialize->index;
        path->watchOwner = initialize->watchOwner;
        path->ownerPayload = initialize->ownerPayload;
        path->stateValue = initialize->stateValue;
        path->stateUnknown = initialize->stateUnknown;
        path->stateBitCount = initialize->stateBitCount;
        path->detachedValue = nullptr;
        path->detached = 0;
        return TALOS_RT_OK;
      },
      &initialize);
  if (status == TALOS_RT_OK)
    *outPath = path;
  return status;
}

extern "C" talos_rt_status talos_rt_v1_reference_path_aggregate_element_create(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *watchOwner,
    uint64_t ownerPayload, uint32_t ownerManaged, uint8_t *stateValue,
    uint8_t *stateUnknown, uint64_t stateBitCount, int64_t index, int64_t left,
    int64_t right, uint64_t elementSpan, uint64_t ownerBitWidth,
    uint64_t ownerPlaneSize, uint32_t ownerFourState, uint64_t typeID,
    uint32_t elementKind, uint32_t elementFlags, uint64_t valueSize,
    uint64_t alignment, uint64_t bitWidth,
    const talos_rt_element_trace_slot_v1 *traceSlots, uint64_t traceSlotCount,
    talos_rt_object_v1 **outPath) {
  if (!lane || !outPath || ownerManaged > 2 || ownerFourState > 1 ||
      elementSpan == 0 || ownerBitWidth == 0 || ownerPlaneSize == 0 ||
      (ownerManaged == 0 && (!stateValue || watchOwner)) ||
      (ownerManaged != 0 &&
       (!watchOwner || talos_rt_managed_object_context(watchOwner) !=
                           talos_rt_managed_lane_context(lane))))
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t distance =
      left >= right
          ? static_cast<uint64_t>(left) - static_cast<uint64_t>(right)
          : static_cast<uint64_t>(right) - static_cast<uint64_t>(left);
  if (distance == UINT64_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t count = distance + 1;
  if (count > ownerBitWidth / elementSpan)
    return TALOS_RT_INVALID_ARGUMENT;
  const talos_rt_element_type_v1 *element = nullptr;
  talos_rt_status status = internElementType(
      lane, typeID, elementKind, elementFlags, valueSize, alignment, bitWidth,
      traceSlots, traceSlotCount, nullptr, 0, &element);
  if (status != TALOS_RT_OK)
    return status;
  *outPath = nullptr;
  ScopedManagedRoot watchRoot(lane, &watchOwner);
  if (watchRoot.getStatus() != TALOS_RT_OK)
    return watchRoot.getStatus();
  talos_rt_object_v1 *path = nullptr;
  status = talos_rt_managed_allocate(
      lane, TALOS_RT_MANAGED_REFERENCE_PATH, sizeof(ReferencePathHeader),
      alignof(ReferencePathHeader), &referencePathDescriptorToken, &path);
  if (status != TALOS_RT_OK)
    return status;
  struct Initialize {
    const talos_rt_element_type_v1 *element;
    talos_rt_object_v1 *watchOwner;
    uint64_t ownerPayload;
    uint32_t ownerManaged;
    uint8_t *stateValue;
    uint8_t *stateUnknown;
    uint64_t stateBitCount;
    int64_t index;
    int64_t left;
    int64_t right;
    uint64_t elementSpan;
    uint64_t ownerBitWidth;
    uint64_t ownerPlaneSize;
    uint32_t ownerFourState;
  } initialize{element,        watchOwner,    ownerPayload,  ownerManaged,
               stateValue,     stateUnknown,  stateBitCount, index,
               left,           right,         elementSpan,   ownerBitWidth,
               ownerPlaneSize, ownerFourState};
  status = talos_rt_managed_object_access(
      path, TALOS_RT_MANAGED_REFERENCE_PATH,
      [](void *opaque, uint8_t *object, uint64_t extent) -> talos_rt_status {
        if (extent != sizeof(ReferencePathHeader))
          return TALOS_RT_INVALID_HANDLE;
        auto *initialize = static_cast<Initialize *>(opaque);
        auto *path = reinterpret_cast<ReferencePathHeader *>(object);
        path->descriptor = &referencePathDescriptorToken;
        path->owner = nullptr;
        path->element = initialize->element;
        path->selector = ReferenceSelector::AggregateElement;
        path->ownerManaged = initialize->ownerManaged;
        path->index = initialize->index;
        path->watchOwner = initialize->watchOwner;
        path->ownerPayload = initialize->ownerPayload;
        path->stateValue = initialize->stateValue;
        path->stateUnknown = initialize->stateUnknown;
        path->stateBitCount = initialize->stateBitCount;
        path->detachedValue = nullptr;
        path->aggregate.left = initialize->left;
        path->aggregate.right = initialize->right;
        path->aggregate.elementSpan = initialize->elementSpan;
        path->aggregate.ownerBitWidth = initialize->ownerBitWidth;
        path->aggregate.ownerPlaneSize = initialize->ownerPlaneSize;
        path->aggregate.ownerFourState = initialize->ownerFourState;
        path->detached = 0;
        return TALOS_RT_OK;
      },
      &initialize);
  if (status == TALOS_RT_OK)
    *outPath = path;
  return status;
}

static talos_rt_status materializeReferenceAssocKey(
    const ReferencePathHeader &path, std::vector<uint8_t> &storage,
    std::vector<uint8_t> &unknownStorage, talos_rt_assoc_key_v1 &key) {
  key = path.key;
  // Detaching paths materializes their keys while the owner is locked.
  if (key.kind == TALOS_RT_ASSOC_KEY_ELEMENT)
    return readAssocKeyBox(path.key.object, storage, key);
  if (key.kind == TALOS_RT_ASSOC_KEY_STRING || key.width <= 64)
    return TALOS_RT_OK;
  StringView stored;
  talos_rt_status status = readString(path.key.string, stored);
  if (status != TALOS_RT_OK || stored.size != (path.key.width + 7) / 8)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_HANDLE : status;
  TALOS_RT_TRY {
    storage.assign(reinterpret_cast<const uint8_t *>(stored.bytes),
                   reinterpret_cast<const uint8_t *>(stored.bytes) +
                       stored.size);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  key.value_data = storage.data();
  if (path.keyUnknown != 0) {
    StringView unknown;
    status = readString(path.keyUnknown, unknown);
    if (status != TALOS_RT_OK || unknown.size != stored.size)
      return status == TALOS_RT_OK ? TALOS_RT_INVALID_HANDLE : status;
    TALOS_RT_TRY {
      unknownStorage.assign(reinterpret_cast<const uint8_t *>(unknown.bytes),
                            reinterpret_cast<const uint8_t *>(unknown.bytes) +
                                unknown.size);
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  }
  key.unknown_data = unknownStorage.empty() ? nullptr : unknownStorage.data();
  key.string = 0;
  return TALOS_RT_OK;
}

static uint64_t
referenceElementBitWidth(const talos_rt_element_type_v1 *element) {
  return element && element->bit_width != 0 ? element->bit_width
                                            : element->value_size * 8;
}

static bool aggregateReferenceOffset(const ReferencePathHeader &path,
                                     uint64_t &offset) {
  bool descending = path.aggregate.left >= path.aggregate.right;
  if ((descending && (path.index > path.aggregate.left ||
                      path.index < path.aggregate.right)) ||
      (!descending &&
       (path.index < path.aggregate.left || path.index > path.aggregate.right)))
    return false;
  uint64_t ordinal = descending
                         ? static_cast<uint64_t>(path.aggregate.left) -
                               static_cast<uint64_t>(path.index)
                         : static_cast<uint64_t>(path.index) -
                               static_cast<uint64_t>(path.aggregate.left);
  if (ordinal > UINT64_MAX / path.aggregate.elementSpan)
    return false;
  offset = ordinal * path.aggregate.elementSpan;
  uint64_t width = referenceElementBitWidth(path.element);
  return offset <= path.aggregate.ownerBitWidth &&
         width <= path.aggregate.ownerBitWidth - offset;
}

// Whether `path` selects bits of a packed value, at an offset from its lowest
// bit.
static bool isPackedWindow(const ReferencePathHeader &path) {
  return path.selector == ReferenceSelector::AggregateElement &&
         path.aggregate.elementSpan == 1 && path.aggregate.left == 0 &&
         static_cast<uint64_t>(path.aggregate.right) ==
             path.aggregate.ownerBitWidth - 1 &&
         (path.element->kind == TALOS_RT_ELEMENT_BITS ||
          path.element->kind == TALOS_RT_ELEMENT_LOGIC);
}

// Whether each fixed-array element that holds the path's element is at a
// valid index: an element of an element at an invalid index is at an invalid
// index too, and reads the default value and ignores writes (IEEE 1800-2023
// 7.4.6).
static bool aggregateAncestorsPresent(const ReferencePathHeader &path) {
  talos_rt_object_v1 *owner = path.watchOwner;
  uint32_t managed = path.ownerManaged;
  while (managed == 2 && owner) {
    ReferencePathHeader parent;
    if (snapshotReferencePath(owner, parent) != TALOS_RT_OK ||
        parent.selector != ReferenceSelector::AggregateElement ||
        parent.detached)
      return true;
    uint64_t offset = 0;
    if (!aggregateReferenceOffset(parent, offset))
      return false;
    owner = parent.watchOwner;
    managed = parent.ownerManaged;
  }
  return true;
}

extern "C" talos_rt_status talos_rt_v1_container_import_fixed(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *container, const void *value,
    const void *unknown, uint64_t planeSize, uint64_t bitWidth,
    uint32_t fourState, uint64_t elementSpan, uint64_t count) {
  if (!lane || fourState > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!container)
    return count == 0 && bitWidth == 0 && planeSize == 0
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_ARGUMENT;
  ContainerHeader header;
  talos_rt_status status = snapshotHeader(container, header);
  if (status != TALOS_RT_OK || header.size != count ||
      ((header.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0) !=
          (fourState != 0))
    return status == TALOS_RT_OK ? TALOS_RT_ARGUMENT_MISMATCH : status;
  if (count == 0)
    return bitWidth == 0 && planeSize == 0 ? TALOS_RT_OK
                                           : TALOS_RT_INVALID_ARGUMENT;
  if (!value || planeSize == 0 || planeSize > SIZE_MAX || bitWidth == 0 ||
      planeSize < bitWidth / 8 + ((bitWidth & 7) != 0) ||
      (fourState && !unknown) || elementSpan == 0 ||
      count > bitWidth / elementSpan)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t elementWidth = referenceElementBitWidth(header.element);
  if (elementWidth > elementSpan || header.element->value_size > SIZE_MAX)
    return TALOS_RT_ARGUMENT_MISMATCH;
  TALOS_RT_TRY {
    std::vector<uint8_t> element(
        static_cast<size_t>(header.element->value_size), 0);
    std::vector<uint8_t> elementUnknown;
    if (fourState)
      elementUnknown.resize(static_cast<size_t>(header.element->value_size));
    for (uint64_t ordinal = 0; ordinal != count; ++ordinal) {
      std::fill(element.begin(), element.end(), 0);
      std::fill(elementUnknown.begin(), elementUnknown.end(), 0);
      copyBitRange(element.data(), 0, static_cast<const uint8_t *>(value),
                   ordinal * elementSpan, elementWidth);
      if (fourState)
        copyBitRange(elementUnknown.data(), 0,
                     static_cast<const uint8_t *>(unknown),
                     ordinal * elementSpan, elementWidth);
      status = talos_rt_v1_container_write_element(
          lane, container, static_cast<int64_t>(ordinal), nullptr,
          element.data(),
          elementUnknown.empty() ? nullptr : elementUnknown.data(), 0, 0);
      if (status != TALOS_RT_OK)
        return status;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

extern "C" talos_rt_status talos_rt_v1_container_export_fixed(
    talos_rt_object_v1 *container, void *outValue, void *outUnknown,
    uint64_t planeSize, uint64_t bitWidth, uint32_t fourState,
    uint64_t elementSpan, uint64_t count) {
  if (fourState > 1)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!container)
    return count == 0 && bitWidth == 0 && planeSize == 0
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_ARGUMENT;
  ContainerHeader header;
  talos_rt_status status = snapshotHeader(container, header);
  if (status != TALOS_RT_OK || header.size != count ||
      ((header.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0) !=
          (fourState != 0))
    return status == TALOS_RT_OK ? TALOS_RT_ARGUMENT_MISMATCH : status;
  if (count == 0)
    return bitWidth == 0 && planeSize == 0 ? TALOS_RT_OK
                                           : TALOS_RT_INVALID_ARGUMENT;
  if (!outValue || planeSize == 0 || bitWidth == 0 ||
      planeSize < bitWidth / 8 + ((bitWidth & 7) != 0) || fourState > 1 ||
      (fourState && !outUnknown) || elementSpan == 0 ||
      count > bitWidth / elementSpan || planeSize > SIZE_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t elementWidth = referenceElementBitWidth(header.element);
  if (elementWidth > elementSpan || header.element->value_size > SIZE_MAX)
    return TALOS_RT_ARGUMENT_MISMATCH;
  std::memset(outValue, 0, static_cast<size_t>(planeSize));
  if (fourState)
    std::memset(outUnknown, 0, static_cast<size_t>(planeSize));
  TALOS_RT_TRY {
    std::vector<uint8_t> element(
        static_cast<size_t>(header.element->value_size), 0);
    std::vector<uint8_t> elementUnknown;
    if (fourState)
      elementUnknown.resize(static_cast<size_t>(header.element->value_size));
    for (uint64_t ordinal = 0; ordinal != count; ++ordinal) {
      status = talos_rt_v1_container_read(
          container, static_cast<int64_t>(ordinal), element.data(),
          elementUnknown.empty() ? nullptr : elementUnknown.data());
      if (status != TALOS_RT_OK)
        return status;
      copyBitRange(static_cast<uint8_t *>(outValue), ordinal * elementSpan,
                   element.data(), 0, elementWidth);
      if (fourState)
        copyBitRange(static_cast<uint8_t *>(outUnknown), ordinal * elementSpan,
                     elementUnknown.data(), 0, elementWidth);
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

// The array that the variable an element path selects from holds now. It
// differs from the path's owner once that array has been replaced as a whole.
static talos_rt_status currentReferenceOwner(talos_rt_object_v1 *path,
                                             const ReferencePathHeader &snapshot,
                                             talos_rt_object_v1 *&current) {
  current = snapshot.owner;
  if (snapshot.ownerManaged == 0 && !snapshot.stateValue)
    return TALOS_RT_OK;
  talos_rt_managed_word_v1 currentWord = 0;
  talos_rt_context *context = talos_rt_managed_object_context(path);
  talos_rt_status status = talos_rt_v1_argument_ref_load(
      context, snapshot.stateValue, snapshot.stateUnknown,
      snapshot.stateBitCount, snapshot.watchOwner, snapshot.ownerPayload,
      snapshot.ownerManaged, sizeof(talos_rt_managed_word_v1) * 8,
      sizeof(talos_rt_managed_word_v1), 0, TALOS_RT_ARGUMENT_VALUE_CLASS,
      &currentWord, nullptr);
  if (status == TALOS_RT_OK)
    current = talos_rt_object_from_managed_word(currentWord);
  return status;
}

// A change of an element removed from its array signals a wait through the
// reference (13.5.2, talos_rt_reference_path_watch_target).
static void signalDetachedElement(const ReferencePathHeader &snapshot,
                                  bool realSignOnly = false) {
  if (snapshot.detachedValue)
    talos_rt_notify_managed_watch(snapshot.detachedValue,
                                  TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE, 0, 0,
                                  realSignOnly);
}

static talos_rt_status
ensureReferencePathCurrent(talos_rt_object_v1 *path,
                           ReferencePathHeader &snapshot) {
  if (snapshot.selector == ReferenceSelector::StringCharacter ||
      snapshot.selector == ReferenceSelector::AggregateElement ||
      isCovergroupReference(snapshot.selector) || snapshot.detached)
    return TALOS_RT_OK;
  talos_rt_object_v1 *current = nullptr;
  talos_rt_status status = currentReferenceOwner(path, snapshot, current);
  if (status != TALOS_RT_OK || current == snapshot.owner)
    return status;
  if (snapshot.selector == ReferenceSelector::Associative) {
    ContainerHeader owner;
    status = snapshotHeader(snapshot.owner, owner);
    if (status != TALOS_RT_OK)
      return status;
    std::vector<uint8_t> keyStorage;
    std::vector<uint8_t> unknownStorage;
    talos_rt_assoc_key_v1 key{};
    status =
        materializeReferenceAssocKey(snapshot, keyStorage, unknownStorage, key);
    if (status != TALOS_RT_OK)
      return status;
    NormalizedAssocKey normalized;
    status = normalizeAssocKey(talos_rt_managed_object_context(path), owner,
                               &key, normalized);
    if (status != TALOS_RT_OK || normalized.ignored)
      return status;
  }
  status =
      accessBuffer(snapshot.detachedValue, [&](uint8_t *data, uint64_t size) {
        if (size < elementStride(snapshot.element))
          return TALOS_RT_INVALID_HANDLE;
        void *unknown = (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
                            ? data + snapshot.element->value_size
                            : nullptr;
        if (snapshot.selector == ReferenceSelector::Index)
          return talos_rt_v1_container_read(snapshot.owner, snapshot.index,
                                            data, unknown);
        std::vector<uint8_t> keyStorage;
        std::vector<uint8_t> unknownStorage;
        talos_rt_assoc_key_v1 key{};
        talos_rt_status keyStatus = materializeReferenceAssocKey(
            snapshot, keyStorage, unknownStorage, key);
        if (keyStatus != TALOS_RT_OK)
          return keyStatus;
        uint32_t present = 0;
        return readAssocElement<false>(snapshot.owner, &key, data, unknown,
                                       &present);
      });
  if (status != TALOS_RT_OK)
    return status;
  status = talos_rt_managed_object_access(
      path, TALOS_RT_MANAGED_REFERENCE_PATH,
      [](void *, uint8_t *object, uint64_t extent) -> talos_rt_status {
        if (extent != sizeof(ReferencePathHeader))
          return TALOS_RT_INVALID_HANDLE;
        reinterpret_cast<ReferencePathHeader *>(object)->detached = 1;
        return TALOS_RT_OK;
      },
      nullptr);
  if (status == TALOS_RT_OK) {
    snapshot.detached = 1;
    if (snapshot.owner && snapshot.detachedValue)
      talos_rt_transfer_managed_ref_watch(snapshot.owner,
                                          snapshot.detachedValue,
                                          /*move=*/false);
  }
  return status;
}

static talos_rt_status
loadCoverageOptionReference(talos_rt_gc_lane_v1 *lane,
                            const ReferencePathHeader &path, uint64_t &value) {
  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  bool string = path.coverage.option == TALOS_RT_COVERGROUP_OPTION_COMMENT ||
                path.coverage.option == TALOS_RT_COVERGROUP_OPTION_NAME;
  value = 0;
  if (path.coverage.type)
    return talos_rt_v1_argument_ref_load(
        context, path.stateValue, path.stateUnknown, path.stateBitCount,
        path.watchOwner, path.ownerPayload, path.ownerManaged,
        path.coverage.fieldWidth, (path.coverage.fieldWidth + 7) / 8, 0,
        string ? TALOS_RT_ARGUMENT_VALUE_STRING : TALOS_RT_ARGUMENT_VALUE_BITS,
        &value, nullptr);
  if (string)
    return talos_rt_v1_covergroup_get_string_option(
        lane, path.coverage.handle, path.coverage.item, path.coverage.option,
        &value);
  int64_t integer = 0;
  talos_rt_status status = talos_rt_v1_covergroup_get_integer_option(
      context, path.coverage.handle, path.coverage.item, path.coverage.option,
      &integer);
  value = static_cast<uint64_t>(integer);
  return status;
}

static talos_rt_status
storeCoverageOptionReference(talos_rt_gc_lane_v1 *lane,
                             const ReferencePathHeader &path,
                             const void *replacement) {
  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  bool string = path.coverage.option == TALOS_RT_COVERGROUP_OPTION_COMMENT ||
                path.coverage.option == TALOS_RT_COVERGROUP_OPTION_NAME;
  talos_rt_status status = TALOS_RT_OK;
  uint64_t value = 0;
  std::optional<ScopedManagedWordRoot> valueRoot;
  if (string) {
    valueRoot.emplace(lane, &value);
    if (valueRoot->getStatus() != TALOS_RT_OK)
      return valueRoot->getStatus();
  }
  if (path.selector == ReferenceSelector::CovergroupCharacter) {
    status = loadCoverageOptionReference(lane, path, value);
    if (status != TALOS_RT_OK)
      return status;
    if (path.index < 0 ||
        static_cast<uint64_t>(path.index) >= talos_rt_v1_string_length(value))
      return TALOS_RT_OK;
    talos_rt_string_v1 updated = 0;
    ScopedManagedWordRoot updatedRoot(lane, &updated);
    if (updatedRoot.getStatus() != TALOS_RT_OK)
      return updatedRoot.getStatus();
    status = talos_rt_v1_string_putc(lane, value, path.index,
                                     *static_cast<const uint8_t *>(replacement),
                                     &updated);
    if (status != TALOS_RT_OK)
      return status;
    value = updated;
  } else if (string) {
    std::memcpy(&value, replacement, sizeof(value));
  } else {
    if (!path.coverage.mask)
      return TALOS_RT_OK;
    // Preserve other bits written by earlier NBAs or blocking assignments.
    // A full-field update needs no read of the previous value.
    uint64_t all = (uint64_t{1} << path.coverage.fieldWidth) - 1;
    if (path.coverage.mask != all) {
      status = loadCoverageOptionReference(lane, path, value);
      if (status != TALOS_RT_OK)
        return status;
    }
    uint64_t bits = 0;
    std::memcpy(&bits, replacement, sizeof(bits));
    value = ((value & ~path.coverage.mask) | (bits & path.coverage.mask)) & all;
  }
  int64_t integer = path.coverage.fieldWidth == 1 ? static_cast<int64_t>(value)
                                                  : static_cast<int32_t>(value);
  if (path.coverage.type)
    status = string ? talos_rt_v1_covergroup_set_type_string_option(
                          context, path.coverage.type, path.coverage.item,
                          path.coverage.option, value)
                    : talos_rt_v1_covergroup_set_type_integer_option(
                          context, path.coverage.type, path.coverage.item,
                          path.coverage.option, integer);
  else if (path.coverage.option == TALOS_RT_COVERGROUP_OPTION_NAME)
    status =
        talos_rt_v1_covergroup_set_name(context, path.coverage.handle, value);
  else if (string)
    status = talos_rt_v1_covergroup_set_string_option(
        context, path.coverage.handle, path.coverage.item, path.coverage.option,
        value);
  else
    status = talos_rt_v1_covergroup_set_integer_option(
        context, path.coverage.handle, path.coverage.item, path.coverage.option,
        integer);
  if (status != TALOS_RT_OK || !path.coverage.type)
    return status;
  return talos_rt_v1_argument_ref_store(
      context, path.stateValue, path.stateUnknown, path.stateBitCount,
      path.watchOwner, path.ownerPayload, path.ownerManaged,
      path.coverage.fieldWidth, (path.coverage.fieldWidth + 7) / 8, 0,
      string ? TALOS_RT_ARGUMENT_VALUE_STRING : TALOS_RT_ARGUMENT_VALUE_BITS,
      &value, nullptr);
}

static void signalReferenceOwners(talos_rt_gc_lane_v1 *lane,
                                  ReferencePathHeader path, bool present,
                                  bool realSignOnly = false);

// Give an element that a write creates from its type's default new events: an
// event declared without an initial value is initialized to a new one (IEEE
// 1800-2023 6.17, 7.8.7), while the default holds null events.
static talos_rt_status
createElementEvents(talos_rt_context *context,
                    const talos_rt_element_type_v1 *element, uint8_t *value) {
  std::shared_ptr<const ElementDefault> elementDefault;
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto declared = context->elementDefaults.find(element->type_id);
    if (declared == context->elementDefaults.end())
      return TALOS_RT_OK;
    elementDefault = declared->second;
  }
  return talos_rt_v1_scheduler_events_create_at(context, value,
                                                elementDefault->events.data(),
                                                elementDefault->events.size());
}

// A projection touches only its selected bits. Parent projections compose
// offsets until a state slot, class field, or container element is reached.
// No whole-owner temporary is needed for a member read or write. `spans` and
// `count` describe IEEE 754 real leaves inside the written window for NaN and
// signed-zero semantics (IEEE 1800-2023 6.12, 9.4.2, 20.5).
static talos_rt_status accessReferenceWindow(
    talos_rt_context *context, talos_rt_gc_lane_v1 *lane, uint8_t *stateValue,
    uint8_t *stateUnknown, uint64_t stateBits, talos_rt_object_v1 *owner,
    uint64_t payload, uint32_t managed, uint64_t ownerWidth, uint64_t ownerSize,
    bool ownerFourState, uint64_t offset, uint64_t width, bool fourState,
    uint8_t *value, uint8_t *unknown, bool store,
    const talos_rt_real_span_v1 *spans = nullptr, uint32_t count = 0) {
  if (!width || offset > ownerWidth || width > ownerWidth - offset ||
      ownerSize > SIZE_MAX ||
      ownerSize < ownerWidth / 8 + ((ownerWidth & 7) != 0) ||
      (fourState && (!ownerFourState || !unknown)))
    return TALOS_RT_INVALID_ARGUMENT;
  uint64_t size = width / 8 + ((width & 7) != 0);
  // Whether a store changed a bit of either plane: an event is a change of
  // value (IEEE 1800-2023 9.4.2).
  bool changed = false;
  bool realSignOnly = false;
  auto differs = [&](const uint8_t *plane, const uint8_t *replacement) {
    return bitRangeDiffers(plane, offset, replacement, width);
  };
  auto accessPlanes = [&](uint8_t *data, uint8_t *bval) -> talos_rt_status {
    if (ownerFourState && !bval)
      return TALOS_RT_INVALID_HANDLE;
    if (store) {
      bool valueChanged = differs(data, value);
      bool unknownChanged =
          ownerFourState && differs(bval, fourState ? unknown : nullptr);
      if (count) {
        RealSliceChange diff = classifyRealSliceChange(
            data, offset, value, width, valueChanged, spans, count);
        changed = changed || diff.changed || unknownChanged;
        realSignOnly = diff.realSignOnly && !unknownChanged;
      } else {
        changed = changed || valueChanged || unknownChanged;
        realSignOnly = false;
      }
      copyBitRange(data, offset, value, 0, width);
      if (ownerFourState) {
        if (fourState)
          copyBitRange(bval, offset, unknown, 0, width);
        else
          for (uint64_t bit = offset; bit != offset + width; ++bit)
            bval[bit / 8] &= static_cast<uint8_t>(~(uint8_t{1} << (bit & 7)));
      }
    } else {
      std::memset(value, 0, static_cast<size_t>(size));
      copyBitRange(value, 0, data, offset, width);
      if (fourState) {
        std::memset(unknown, 0, static_cast<size_t>(size));
        copyBitRange(unknown, 0, bval, offset, width);
      } else if (ownerFourState) {
        // A 2-state member of a union with 4-state members reads their X and
        // Z bits as zeros (IEEE 1800-2023 6.11.2).
        for (uint64_t bit = 0; bit != width; ++bit)
          if (bval[(offset + bit) / 8] >> ((offset + bit) & 7) & 1)
            value[bit / 8] &= static_cast<uint8_t>(~(uint8_t{1} << (bit & 7)));
      }
    }
    return TALOS_RT_OK;
  };
  if (managed == 0) {
    if (offset > INT64_MAX)
      return TALOS_RT_INVALID_ARGUMENT;
    uint64_t selected =
        talos_rt_v1_native_handle_offset(payload, static_cast<int64_t>(offset));
    if (!selected && payload)
      return TALOS_RT_INVALID_HANDLE;
    if (!store) {
      std::vector<uint8_t> bval;
      if (ownerFourState && !fourState)
        bval.resize(static_cast<size_t>(size));
      talos_rt_status status = talos_rt_v1_argument_ref_load(
          context, stateValue, stateUnknown, stateBits, nullptr, selected, 0,
          width, size, ownerFourState, TALOS_RT_ARGUMENT_VALUE_BITS, value,
          bval.empty() ? unknown : bval.data());
      for (size_t index = 0; index != bval.size(); ++index)
        value[index] &= static_cast<uint8_t>(~bval[index]);
      return status;
    }
    std::vector<uint8_t> zeros;
    if (ownerFourState && !fourState)
      zeros.resize(static_cast<size_t>(size));
    if (count)
      return talos_rt_v1_argument_ref_store_reals(
          context, stateValue, stateUnknown, stateBits, nullptr, selected, 0,
          width, size, ownerFourState, value,
          fourState       ? unknown
          : zeros.empty() ? nullptr
                          : zeros.data(),
          spans, count);
    return talos_rt_v1_argument_ref_store(
        context, stateValue, stateUnknown, stateBits, nullptr, selected, 0,
        width, size, ownerFourState, TALOS_RT_ARGUMENT_VALUE_BITS, value,
        fourState       ? unknown
        : zeros.empty() ? nullptr
                        : zeros.data());
  }
  if (managed == 1) {
    if (store && count)
      return talos::runtime_detail::writeObjectSlice(
          owner, payload, ownerSize, offset, width, value,
          fourState ? unknown : nullptr, ownerFourState, spans, count);
    uint64_t byteOffset = offset / 8;
    uint64_t windowSize = (offset % 8 + width + 7) / 8;
    if (byteOffset > UINT64_MAX - payload ||
        (ownerFourState && ownerSize > UINT64_MAX - payload - byteOffset))
      return TALOS_RT_INVALID_ARGUMENT;
    std::vector<uint8_t> bytes(static_cast<size_t>(windowSize));
    std::vector<uint8_t> bval;
    if (ownerFourState)
      bval.resize(static_cast<size_t>(windowSize));
    uint64_t address = payload + byteOffset;
    auto status =
        talos_rt_v1_object_read(owner, address, bytes.data(), windowSize);
    if (status != TALOS_RT_OK)
      return status;
    if (ownerFourState) {
      status = talos_rt_v1_object_read(owner, address + ownerSize, bval.data(),
                                       windowSize);
      if (status != TALOS_RT_OK)
        return status;
    }
    uint64_t originalOffset = offset;
    offset %= 8;
    status = accessPlanes(bytes.data(), bval.empty() ? nullptr : bval.data());
    offset = originalOffset;
    if (status != TALOS_RT_OK || !store)
      return status;
    status = talos_rt_v1_object_write(owner, address, bytes.data(), windowSize);
    if (status == TALOS_RT_OK && ownerFourState)
      status = talos_rt_v1_object_write(owner, address + ownerSize, bval.data(),
                                        windowSize);
    // A wait on the property watches the field it starts at; the writes
    // above name only the bytes they cover.
    if (status == TALOS_RT_OK && changed)
      talos_rt_notify_managed_watch(owner, TALOS_RT_MANAGED_WATCH_FIELD,
                                    payload,
                                    ownerFourState ? 2 * ownerSize : ownerSize);
    return status;
  }
  if (managed != 2 || !owner ||
      talos_rt_managed_object_context(owner) != context)
    return TALOS_RT_INVALID_HANDLE;
  ReferencePathHeader path;
  auto status = snapshotReferencePath(owner, path);
  if (status != TALOS_RT_OK)
    return status;
  // A part of a covergroup option.
  if (path.selector == ReferenceSelector::CovergroupOption && store &&
      path.coverage.fieldWidth == ownerWidth && ownerWidth <= 32 &&
      !ownerFourState) {
    uint64_t bits = 0;
    copyBitRange(reinterpret_cast<uint8_t *>(&bits), offset, value, 0, width);
    path.coverage.mask &= ((uint64_t{1} << width) - 1) << offset;
    return storeCoverageOptionReference(lane, path, &bits);
  }
  if (path.element->value_size != ownerSize ||
      referenceElementBitWidth(path.element) != ownerWidth ||
      bool(path.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != ownerFourState)
    return TALOS_RT_ARGUMENT_MISMATCH;
  status = ensureReferencePathCurrent(owner, path);
  if (status != TALOS_RT_OK)
    return status;
  if (path.selector == ReferenceSelector::AggregateElement && !path.detached) {
    uint64_t parentOffset = 0;
    if (!aggregateReferenceOffset(path, parentOffset))
      return TALOS_RT_INVALID_ARGUMENT;
    return accessReferenceWindow(
        context, lane, path.stateValue, path.stateUnknown, path.stateBitCount,
        path.watchOwner, path.ownerPayload, path.ownerManaged,
        path.aggregate.ownerBitWidth, path.aggregate.ownerPlaneSize,
        path.aggregate.ownerFourState, parentOffset + offset, width, fourState,
        value, unknown, store, spans, count);
  }
  bool trackParents = store && !path.detached &&
                      (path.selector == ReferenceSelector::Index ||
                       path.selector == ReferenceSelector::Associative) &&
                      holdsContainers(path.element->trace);
  std::vector<uint8_t> oldElement;
  std::vector<uint8_t> newElement;
  // A changed element changes the array holding it and what holds that
  // array, as a store of the whole element does. An element removed from its
  // array still exists for the subroutine, but a change of it is not visible
  // outside (13.5.2): only a wait on the reference sees it.
  auto signalStored = [&](talos_rt_status status) {
    if (status != TALOS_RT_OK || !store || !changed ||
        (path.selector != ReferenceSelector::Index &&
         path.selector != ReferenceSelector::Associative))
      return status;
    if (path.detached) {
      signalDetachedElement(path, realSignOnly);
      return status;
    }
    if (!path.owner)
      return status;
    if (!oldElement.empty() && newElement.size() == oldElement.size())
      updateReplacedContainerParents(context, oldElement.data(),
                                     newElement.data(), path.element->trace,
                                     path.owner);
    finishContainerMutation(path.owner, TALOS_RT_OK, nullptr, realSignOnly);
    if (lane)
      signalReferenceOwners(lane, path, true, realSignOnly);
    return status;
  };
  auto accessSlot = [&](uint8_t *data, uint64_t extent, uint64_t start,
                        bool recordParents = false) -> talos_rt_status {
    uint64_t stride = elementStride(path.element);
    if (start > extent || stride > extent - start)
      return TALOS_RT_INVALID_HANDLE;
    if (recordParents && trackParents)
      oldElement.assign(data + start, data + start + stride);
    talos_rt_status result = accessPlanes(
        data + start, ownerFourState ? data + start + ownerSize : nullptr);
    if (result == TALOS_RT_OK && recordParents && trackParents && changed)
      newElement.assign(data + start, data + start + stride);
    return result;
  };
  if (path.detached)
    return signalStored(accessBuffer(path.detachedValue,
                                     [&](uint8_t *data, uint64_t extent) {
                                       return accessSlot(data, extent, 0);
                                     }));
  ContainerHeader container;
  status = snapshotHeader(path.owner, container);
  if (status != TALOS_RT_OK)
    return status;
  if (container.element != path.element)
    return TALOS_RT_ARGUMENT_MISMATCH;
  auto accessAbsent = [&]() -> talos_rt_status {
    if (!store)
      return accessBuffer(path.detachedValue,
                          [&](uint8_t *data, uint64_t extent) {
                            return accessSlot(data, extent, 0);
                          });
    if (!lane)
      return TALOS_RT_INVALID_LIFECYCLE;
    // Creating a record needs its default siblings as well as this field.
    // Publish outside the buffer access: insertion may replace that buffer.
    std::vector<uint8_t> prepared(elementStride(path.element));
    talos_rt_status result =
        accessBuffer(path.detachedValue, [&](uint8_t *data, uint64_t extent) {
          if (prepared.size() > extent)
            return TALOS_RT_INVALID_HANDLE;
          std::memcpy(prepared.data(), data, prepared.size());
          return TALOS_RT_OK;
        });
    // A user-specified default supplies its own events (7.9.11).
    if (result == TALOS_RT_OK && !container.hasDefault)
      result = createElementEvents(context, path.element, prepared.data());
    if (result == TALOS_RT_OK)
      result = accessSlot(prepared.data(), prepared.size(), 0);
    if (result != TALOS_RT_OK)
      return result;
    return talos_rt_v1_reference_path_store(
        lane, owner, prepared.data(),
        ownerFourState ? prepared.data() + ownerSize : nullptr);
  };
  if (path.selector == ReferenceSelector::Index) {
    if (hasInlineQueueStorage(container)) {
      // Write into the live header, never into the snapshot. Queue mutations
      // lock the header before adjusting its element references (7.10.3).
      bool accessed = false;
      status = withContainerHeader(
          path.owner, [&](ContainerHeader &current) -> talos_rt_status {
            auto status = snapshotReferencePath(owner, path);
            if (status != TALOS_RT_OK)
              return status;
            if (path.detached) {
              accessed = true;
              return accessBuffer(path.detachedValue,
                                  [&](uint8_t *data, uint64_t size) {
                                    return accessSlot(data, size, 0);
                                  });
            }
            if (path.index < 0 || uint64_t(path.index) >= current.size) {
              container = current;
              return TALOS_RT_OK;
            }
            accessed = true;
            uint64_t start = physicalIndex(current, uint64_t(path.index)) *
                             elementStride(path.element);
            return accessSequentialStorage(
                current, [&](uint8_t *data, uint64_t size) {
                  return accessSlot(data, size, start, /*recordParents=*/true);
                });
          });
      if (status != TALOS_RT_OK || accessed)
        return signalStored(status);
    }
    if (path.index < 0 || static_cast<uint64_t>(path.index) >= container.size) {
      if (store) {
        if (path.index < 0 || container.kind != TALOS_RT_CONTAINER_QUEUE ||
            static_cast<uint64_t>(path.index) > container.size) {
          if (container.kind == TALOS_RT_CONTAINER_QUEUE)
            warnIgnoredQueueWrite(false);
          return TALOS_RT_OK;
        }
        if (queueIsFull(container)) {
          warnIgnoredQueueWrite(true);
          return TALOS_RT_OK;
        }
      }
      return accessAbsent();
    }
    uint64_t start =
        physicalIndex(container, static_cast<uint64_t>(path.index)) *
        elementStride(path.element);
    return signalStored(
        accessBuffer(container.buffer, [&](uint8_t *data, uint64_t extent) {
          return accessSlot(data, extent, start, /*recordParents=*/true);
        }));
  }
  if (path.selector == ReferenceSelector::Associative) {
    std::vector<uint8_t> keyStorage, unknownStorage;
    talos_rt_assoc_key_v1 key{};
    status =
        materializeReferenceAssocKey(path, keyStorage, unknownStorage, key);
    NormalizedAssocKey normalized;
    if (status == TALOS_RT_OK)
      status = normalizeAssocKey(context, container, &key, normalized);
    if (status != TALOS_RT_OK)
      return status;
    if (!container.size || normalized.ignored) {
      if (store && normalized.ignored)
        return TALOS_RT_OK;
      return accessAbsent();
    }
    bool absent = false;
    status =
        accessBuffer(container.buffer, [&](uint8_t *data, uint64_t extent) {
          auto found = findAssocSlot(container, data, extent, normalized);
          if (!found) {
            absent = true;
            return TALOS_RT_OK;
          }
          uint64_t start = *found * assocSlotStride(path.element) +
                           assocValueOffset(path.element);
          return accessSlot(data, extent, start, /*recordParents=*/true);
        });
    if (status == TALOS_RT_OK && absent)
      return accessAbsent();
    return signalStored(status);
  }
  return TALOS_RT_INVALID_ARGUMENT;
}

extern "C" talos_rt_status
talos_rt_v1_reference_path_load(talos_rt_object_v1 *path, void *outValue,
                                void *outUnknown, uint32_t *outPresent) {
  if (!outValue || !outPresent)
    return TALOS_RT_INVALID_ARGUMENT;
  ReferencePathHeader snapshot;
  talos_rt_status status = snapshotReferencePath(path, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  if ((snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) && !outUnknown)
    return TALOS_RT_INVALID_ARGUMENT;
  status = ensureReferencePathCurrent(path, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  if (isCovergroupReference(snapshot.selector)) {
    talos_rt_context *context = talos_rt_managed_object_context(path);
    ManagedExecutionScope execution(context);
    if (execution.getStatus() != TALOS_RT_OK)
      return execution.getStatus();
    talos_rt_gc_lane_v1 *lane = execution.getLane();
    uint64_t value = 0;
    status = loadCoverageOptionReference(lane, snapshot, value);
    if (status != TALOS_RT_OK)
      return status;
    *outPresent = 1;
    if (snapshot.selector == ReferenceSelector::CovergroupCharacter) {
      *outPresent =
          snapshot.index >= 0 && static_cast<uint64_t>(snapshot.index) <
                                     talos_rt_v1_string_length(value);
      *static_cast<uint8_t *>(outValue) =
          talos_rt_v1_string_getc(value, snapshot.index);
    } else
      std::memcpy(outValue, &value, sizeof(value));
    return TALOS_RT_OK;
  }
  if (snapshot.detached) {
    *outPresent = 1;
    return accessBuffer(
        snapshot.detachedValue, [&](uint8_t *data, uint64_t size) {
          uint64_t stride = elementStride(snapshot.element);
          if (stride > size)
            return TALOS_RT_INVALID_HANDLE;
          std::memcpy(outValue, data, snapshot.element->value_size);
          if (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
            std::memcpy(outUnknown, data + snapshot.element->value_size,
                        snapshot.element->value_size);
          return TALOS_RT_OK;
        });
  }
  if (snapshot.selector == ReferenceSelector::AggregateElement) {
    uint64_t offset = 0;
    *outPresent = aggregateReferenceOffset(snapshot, offset) &&
                          aggregateAncestorsPresent(snapshot)
                      ? 1
                      : 0;
    if (!*outPresent) {
      initializeElementDefault(snapshot.element, outValue, outUnknown);
      return TALOS_RT_OK;
    }
    std::memset(outValue, 0, static_cast<size_t>(snapshot.element->value_size));
    if (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
      std::memset(outUnknown, 0,
                  static_cast<size_t>(snapshot.element->value_size));
    TALOS_RT_TRY {
      return accessReferenceWindow(
          talos_rt_managed_object_context(path), nullptr, snapshot.stateValue,
          snapshot.stateUnknown, snapshot.stateBitCount, snapshot.watchOwner,
          snapshot.ownerPayload, snapshot.ownerManaged,
          snapshot.aggregate.ownerBitWidth, snapshot.aggregate.ownerPlaneSize,
          snapshot.aggregate.ownerFourState, offset,
          referenceElementBitWidth(snapshot.element),
          snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE,
          static_cast<uint8_t *>(outValue), static_cast<uint8_t *>(outUnknown),
          false);
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  }

  if (snapshot.selector == ReferenceSelector::StringCharacter) {
    talos_rt_string_v1 string = 0;
    status = talos_rt_v1_argument_ref_load(
        talos_rt_managed_object_context(path), snapshot.stateValue,
        snapshot.stateUnknown, snapshot.stateBitCount, snapshot.watchOwner,
        snapshot.ownerPayload, snapshot.ownerManaged, 64, sizeof(string), 0,
        TALOS_RT_ARGUMENT_VALUE_STRING, &string, nullptr);
    if (status != TALOS_RT_OK)
      return status;
    uint64_t length = talos_rt_v1_string_length(string);
    *outPresent =
        snapshot.index >= 0 && static_cast<uint64_t>(snapshot.index) < length;
    *static_cast<uint8_t *>(outValue) =
        static_cast<uint8_t>(talos_rt_v1_string_getc(string, snapshot.index));
    return TALOS_RT_OK;
  }
  if (snapshot.selector == ReferenceSelector::Associative) {
    std::vector<uint8_t> keyStorage;
    std::vector<uint8_t> unknownStorage;
    talos_rt_assoc_key_v1 key{};
    status =
        materializeReferenceAssocKey(snapshot, keyStorage, unknownStorage, key);
    if (status != TALOS_RT_OK)
      return status;
    ContainerHeader owner;
    status = snapshotHeader(snapshot.owner, owner);
    if (status != TALOS_RT_OK)
      return status;
    if (owner.hasDefault && holdsContainers(snapshot.element->trace)) {
      NormalizedAssocKey normalized;
      status = normalizeAssocKey(talos_rt_managed_object_context(path), owner,
                                 &key, normalized);
      if (status != TALOS_RT_OK)
        return status;
      if (normalized.ignored) {
        *outPresent = 0;
        return accessBuffer(
            snapshot.detachedValue, [&](uint8_t *data, uint64_t size) {
              uint64_t stride = elementStride(snapshot.element);
              if (stride > size)
                return TALOS_RT_INVALID_HANDLE;
              std::memcpy(outValue, data, snapshot.element->value_size);
              if (snapshot.element->flags & TALOS_RT_ELEMENT_FOUR_STATE)
                std::memcpy(outUnknown, data + snapshot.element->value_size,
                            snapshot.element->value_size);
              return TALOS_RT_OK;
            });
      }
    }
    return readAssocElement<false>(snapshot.owner, &key, outValue, outUnknown,
                                   outPresent);
  }
  ContainerHeader owner;
  status = snapshotHeader(snapshot.owner, owner);
  if (status != TALOS_RT_OK)
    return status;
  *outPresent =
      snapshot.index >= 0 && static_cast<uint64_t>(snapshot.index) < owner.size;
  return talos_rt_v1_container_read(snapshot.owner, snapshot.index, outValue,
                                    outUnknown);
}

// Climb AggregateElement wrappers from `path` to find the enclosing storage
// slot, class property (at its base field offset), or container element to
// notify.
static bool referenceOwnerToSignal(const ReferencePathHeader &path,
                                   talos_rt_object_v1 *&owner,
                                   uint64_t &payload, uint32_t &managed) {
  owner = path.watchOwner;
  payload = path.ownerPayload;
  managed = path.ownerManaged;
  uint64_t bitOffset = 0;
  if (path.selector == ReferenceSelector::AggregateElement &&
      !aggregateReferenceOffset(path, bitOffset))
    return false;
  while (managed == 2) {
    ReferencePathHeader parent;
    if (snapshotReferencePath(owner, parent) != TALOS_RT_OK)
      return false;
    if (parent.selector != ReferenceSelector::AggregateElement)
      break;
    uint64_t offset = 0;
    if (!aggregateReferenceOffset(parent, offset) ||
        offset > UINT64_MAX - bitOffset)
      return false;
    bitOffset += offset;
    owner = parent.watchOwner;
    payload = parent.ownerPayload;
    managed = parent.ownerManaged;
  }
  if (managed == 0) {
    if (payload == 0 || payload == UINT64_MAX || bitOffset > INT64_MAX)
      return false;
    payload = talos_rt_v1_native_handle_offset(payload,
                                               static_cast<int64_t>(bitOffset));
  }
  // A class property watch subscribes to the base field offset (`payload`),
  // even when the mutated container lives inside an aggregate property.
  return true;
}

// A store through `path` changed an element of the dynamic array it
// selects in. That array is held, through member selects, by a variable, a
// class property, or an element of an enclosing array; that one changes with
// it, and so on up to a variable or property: wake their watchers (IEEE
// 1800-2023 9.4.2). A top-level element signals its variable only when it was
// there before. An enclosing element that was removed or replaced no longer
// holds the array (13.5.2): signal only watchers of the detached element.
static void signalReferenceOwners(talos_rt_context *context,
                                  ReferencePathHeader path, bool present,
                                  bool realSignOnly = false) {
  if (!context)
    return;
  for (unsigned depth = 0; depth != maxStoredValueDepth; ++depth) {
    talos_rt_object_v1 *owner = nullptr;
    uint64_t payload = UINT64_MAX;
    uint32_t managed = 0;
    if (!referenceOwnerToSignal(path, owner, payload, managed))
      return;
    if (managed == 0) {
      if (present && payload != UINT64_MAX) {
        if (realSignOnly)
          talos_rt_signal_real_sign_change(
              context, payload, sizeof(talos_rt_managed_word_v1) * 8);
        else
          talos_rt_v1_scheduler_signal(context, payload,
                                       sizeof(talos_rt_managed_word_v1) * 8,
                                       TALOS_RT_SIGNAL_CHANGE);
      }
      return;
    }
    if (managed == 1) {
      if (present && owner)
        talos_rt_notify_managed_watch(owner, TALOS_RT_MANAGED_WATCH_FIELD,
                                      payload, 0, realSignOnly);
      return;
    }
    ReferencePathHeader parent;
    if (managed != 2 || !owner ||
        snapshotReferencePath(owner, parent) != TALOS_RT_OK ||
        (parent.selector != ReferenceSelector::Index &&
         parent.selector != ReferenceSelector::Associative) ||
        ensureReferencePathCurrent(owner, parent) != TALOS_RT_OK)
      return;
    if (parent.detached) {
      signalDetachedElement(parent, realSignOnly);
      return;
    }
    // Enclosing container-size watches were already notified by
    // finishContainerMutation walking parentContainer; continue climbing to
    // wake the owning variable or class property.
    path = parent;
    present = true;
  }
}

static void signalReferenceOwners(talos_rt_gc_lane_v1 *lane,
                                  ReferencePathHeader path, bool present,
                                  bool realSignOnly) {
  signalReferenceOwners(talos_rt_managed_lane_context(lane), path, present,
                        realSignOnly);
}

extern "C" uint64_t talos_rt_v1_container_epoch(talos_rt_object_v1 *container) {
  uint64_t epoch = 0;
  if (container)
    withContainerHeader(container, [&](ContainerHeader &header) {
      epoch = header.epoch;
      return TALOS_RT_OK;
    });
  return epoch;
}

bool talos_rt_container_snapshot_info(talos_rt_object_v1 *container,
                                      uint64_t &epoch,
                                      bool &hasNestedContainers,
                                      bool &isEmpty) noexcept {
  epoch = 0;
  hasNestedContainers = false;
  isEmpty = false;
  if (!container ||
      talos_rt_managed_object_kind(container) != TALOS_RT_MANAGED_CONTAINER)
    return false;
  bool ok = false;
  (void)withContainerHeader(container, [&](const ContainerHeader &header) {
    if (header.isMailbox)
      return TALOS_RT_OK;
    epoch = header.epoch;
    isEmpty = header.size == 0 && !header.hasDefault;
    hasNestedContainers =
        header.element && holdsContainers(header.element->trace);
    ok = true;
    return TALOS_RT_OK;
  });
  return ok;
}

extern "C" talos_rt_status talos_rt_v1_container_notify_owner(
    talos_rt_context *context, talos_rt_object_v1 *container,
    uint64_t previousEpoch, talos_rt_object_v1 *owner, uint64_t payload,
    uint32_t managed) {
  uint64_t currentEpoch = talos_rt_v1_container_epoch(container);
  if (!context || currentEpoch == previousEpoch)
    return TALOS_RT_OK;
  bool realSignOnly =
      (currentEpoch & kValueEpochMask) == (previousEpoch & kValueEpochMask);
  if (managed == 0) {
    if (payload != UINT64_MAX) {
      if (realSignOnly)
        talos_rt_signal_real_sign_change(context, payload,
                                         sizeof(talos_rt_managed_word_v1) * 8);
      else
        talos_rt_v1_scheduler_signal(context, payload,
                                     sizeof(talos_rt_managed_word_v1) * 8,
                                     TALOS_RT_SIGNAL_CHANGE);
    }
    return TALOS_RT_OK;
  }
  if (managed == 1) {
    if (owner)
      talos_rt_notify_managed_watch(owner, TALOS_RT_MANAGED_WATCH_FIELD,
                                    payload, 0, realSignOnly);
    return TALOS_RT_OK;
  }
  if (managed != 2 || !owner)
    return TALOS_RT_OK;
  ReferencePathHeader path;
  talos_rt_status status = snapshotReferencePath(owner, path);
  if (status != TALOS_RT_OK)
    return status;
  status = ensureReferencePathCurrent(owner, path);
  if (status != TALOS_RT_OK)
    return status;
  if (path.detached) {
    signalDetachedElement(path, realSignOnly);
    return TALOS_RT_OK;
  }
  if (path.selector == ReferenceSelector::Index ||
      path.selector == ReferenceSelector::Associative) {
    // Enclosing container-size watches were already notified in place via
    // parentContainer; signal only the owning variable or class property.
    signalReferenceOwners(context, path, /*present=*/true, realSignOnly);
    return TALOS_RT_OK;
  }
  if (path.selector == ReferenceSelector::AggregateElement &&
      aggregateAncestorsPresent(path))
    signalReferenceOwners(context, path, /*present=*/true, realSignOnly);
  return TALOS_RT_OK;
}

namespace {
/// The bits that a store through packed selections writes. A selection can
/// reach outside of the packed value that it selects from: the bits outside do
/// not exist (IEEE 1800-2023 11.5.1).
struct PackedWindow {
  /// Where the bits are in the owner, and in the stored value.
  uint64_t offset = 0;
  uint64_t source = 0;
  uint64_t width = 0;

  /// Clips the selection that `path` names to the value that it selects from,
  /// and so on outwards. `path` ends as the outermost selection.
  talos_rt_status resolve(ReferencePathHeader &path) {
    width = referenceElementBitWidth(path.element);
    for (;;) {
      __int128 start = static_cast<__int128>(path.index) + offset;
      const uint64_t ownerWidth = path.aggregate.ownerBitWidth;
      if (start >= ownerWidth || start + width <= 0) {
        width = 0;
        return TALOS_RT_OK;
      }
      if (start < 0) {
        const uint64_t missing = static_cast<uint64_t>(-start);
        source += missing;
        width -= missing;
        start = 0;
      }
      offset = static_cast<uint64_t>(start);
      width = std::min(width, ownerWidth - offset);
      if (path.ownerManaged != 2)
        return TALOS_RT_OK;
      ReferencePathHeader parent;
      talos_rt_status status = snapshotReferencePath(path.watchOwner, parent);
      if (status != TALOS_RT_OK || !isPackedWindow(parent) || parent.detached)
        return status;
      path = parent;
    }
  }

  /// The written bits of a plane of the stored value, from its first bit on.
  uint8_t *select(uint8_t *plane, std::vector<uint8_t> &bits) const {
    if (source == 0)
      return plane;
    bits.resize(static_cast<size_t>((width + 7) / 8));
    copyBitRange(bits.data(), 0, plane, source, width);
    return bits.data();
  }
};
} // namespace

static talos_rt_status referencePathStoreImpl(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *path, const void *value,
    const void *unknown, uint32_t writeFlags,
    const talos_rt_real_span_v1 *spans = nullptr, uint32_t count = 0) {
  if (!lane || !value)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!path || talos_rt_managed_object_context(path) !=
                   talos_rt_managed_lane_context(lane))
    return TALOS_RT_INVALID_HANDLE;
  ScopedManagedRoot pathRoot(lane, &path);
  if (pathRoot.getStatus() != TALOS_RT_OK)
    return pathRoot.getStatus();
  ReferencePathHeader snapshot;
  talos_rt_status status = snapshotReferencePath(path, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  status = ensureReferencePathCurrent(path, snapshot);
  if (status != TALOS_RT_OK)
    return status;
  if (isCovergroupReference(snapshot.selector))
    return storeCoverageOptionReference(lane, snapshot, value);
  bool owned = (writeFlags & TALOS_RT_CONTAINER_WRITE_OWNED) != 0;
  bool part = (writeFlags & TALOS_RT_CONTAINER_WRITE_PART) != 0;
  if (!part && snapshot.element) {
    spans = snapshot.element->real_spans;
    count = snapshot.element->real_span_count;
  } else if (count != 0) {
    if (!snapshot.element ||
        !validateRealSpans(spans, count, snapshot.element->value_size * 8))
      return TALOS_RT_INVALID_ARGUMENT;
    if (realSpansHaveNaN(spans, count, [&](uint64_t bit, uint32_t width) {
          return loadPackedBytes(static_cast<const uint8_t *>(value), bit,
                                 width);
        }))
      writeFlags |= TALOS_RT_CONTAINER_WRITE_RENEWED;
  }
  talos_rt_context *context = talos_rt_managed_lane_context(lane);
  if (snapshot.detached) {
    std::vector<uint8_t> prepared;
    status = owned ? prepareOwnedElementValue(context, snapshot.element, value,
                                              unknown, prepared)
                   : prepareElementValue(lane, context, snapshot.element, value,
                                         unknown, prepared);
    if (status != TALOS_RT_OK)
      return status;
    RealSliceChange diff;
    status = accessBuffer(snapshot.detachedValue,
                          [&](uint8_t *data, uint64_t size) {
                            if (prepared.size() > size)
                              return TALOS_RT_INVALID_HANDLE;
                            diff = classifyElementChange(snapshot.element, data,
                                                         prepared.data(),
                                                         writeFlags);
                            std::memcpy(data, prepared.data(),
                                        prepared.size());
                            return TALOS_RT_OK;
                          });
    // The element removed from its array still exists for the subroutine,
    // but a change of it is not visible outside (IEEE 1800-2023 13.5.2): it
    // signals only a wait on the reference.
    if (status == TALOS_RT_OK && diff.changed)
      signalDetachedElement(snapshot, diff.realSignOnly);
    return status;
  }
  if (snapshot.selector == ReferenceSelector::AggregateElement) {
    const talos_rt_element_type_v1 *element = snapshot.element;
    PackedWindow window;
    if (isPackedWindow(snapshot)) {
      status = window.resolve(snapshot);
      if (status != TALOS_RT_OK || window.width == 0)
        return status;
    } else {
      window.width = referenceElementBitWidth(element);
      if (!aggregateReferenceOffset(snapshot, window.offset))
        return TALOS_RT_OK;
    }
    if (!aggregateAncestorsPresent(snapshot))
      return TALOS_RT_OK;
    std::vector<uint8_t> prepared;
    status = owned ? prepareOwnedElementValue(context, element, value, unknown,
                                              prepared)
                   : prepareElementValue(lane, context, element, value, unknown,
                                         prepared);
    if (status != TALOS_RT_OK)
      return status;
    TALOS_RT_TRY {
      const bool fourState = element->flags & TALOS_RT_ELEMENT_FOUR_STATE;
      std::vector<uint8_t> data, bval;
      return accessReferenceWindow(
          context, lane, snapshot.stateValue, snapshot.stateUnknown,
          snapshot.stateBitCount, snapshot.watchOwner, snapshot.ownerPayload,
          snapshot.ownerManaged, snapshot.aggregate.ownerBitWidth,
          snapshot.aggregate.ownerPlaneSize, snapshot.aggregate.ownerFourState,
          window.offset, window.width, fourState,
          window.select(prepared.data(), data),
          fourState ? window.select(prepared.data() + element->value_size, bval)
                    : nullptr,
          true, spans, count);
    }
    TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  }

  if (snapshot.selector == ReferenceSelector::StringCharacter) {
    talos_rt_string_v1 string = 0;
    status = talos_rt_v1_argument_ref_load(
        context, snapshot.stateValue, snapshot.stateUnknown,
        snapshot.stateBitCount, snapshot.watchOwner, snapshot.ownerPayload,
        snapshot.ownerManaged, 64, sizeof(string), 0,
        TALOS_RT_ARGUMENT_VALUE_STRING, &string, nullptr);
    if (status != TALOS_RT_OK)
      return status;
    talos_rt_string_v1 updated = 0;
    status =
        talos_rt_v1_string_putc(lane, string, snapshot.index,
                                *static_cast<const uint8_t *>(value), &updated);
    if (status != TALOS_RT_OK)
      return status;
    return talos_rt_v1_argument_ref_store(
        context, snapshot.stateValue, snapshot.stateUnknown,
        snapshot.stateBitCount, snapshot.watchOwner, snapshot.ownerPayload,
        snapshot.ownerManaged, 64, sizeof(updated), 0,
        TALOS_RT_ARGUMENT_VALUE_STRING, &updated, nullptr);
  }
  if (snapshot.selector == ReferenceSelector::Associative) {
    std::vector<uint8_t> keyStorage;
    std::vector<uint8_t> unknownStorage;
    talos_rt_assoc_key_v1 key{};
    status =
        materializeReferenceAssocKey(snapshot, keyStorage, unknownStorage, key);
    // Storing the value the element already holds is no change (IEEE
    // 1800-2023 9.4.2): the variable holding the array is not signaled.
    bool changed = false;
    bool realSignOnly = false;
    if (status == TALOS_RT_OK)
      status = writeContainerElementImpl<true>(lane, snapshot.owner, 0, &key,
                                               value, unknown, 0, writeFlags,
                                               changed, &realSignOnly);
    if (status == TALOS_RT_OK && changed)
      signalReferenceOwners(lane, snapshot, true, realSignOnly);
    return status;
  }
  ContainerHeader owner;
  status = snapshotHeader(snapshot.owner, owner);
  if (status != TALOS_RT_OK)
    return status;
  bool present =
      snapshot.index >= 0 && static_cast<uint64_t>(snapshot.index) < owner.size;
  bool changed = false;
  bool realSignOnly = false;
  status = writeContainerElementImpl<true>(lane, snapshot.owner, snapshot.index,
                                           nullptr, value, unknown, 0,
                                           writeFlags, changed, &realSignOnly);
  if (status == TALOS_RT_OK && changed)
    signalReferenceOwners(lane, snapshot, present, realSignOnly);
  return status;
}

talos_rt_status talos::runtime_detail::storeReferencePath(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *path, const void *value,
    const void *unknown, uint32_t flags, const talos_rt_real_span_v1 *spans,
    uint32_t count) {
  return referencePathStoreImpl(lane, path, value, unknown, flags, spans,
                                count);
}

bool talos_rt_refers_to_design(talos_rt_context *context,
                               talos_rt_object_v1 *owner, uint64_t payload,
                               uint32_t managed) {
  // A path to an element leads to the variable or property that holds the
  // array.
  while (managed == 2) {
    ReferencePathHeader path;
    if (snapshotReferencePath(owner, path) != TALOS_RT_OK)
      return false;
    // No other code sees a change of an element that left its array (13.5.2).
    if (path.detached)
      return false;
    if (isCovergroupReference(path.selector))
      return true;
    // A path need not name the variable that holds the array.
    if (!path.watchOwner && path.ownerManaged == 0 &&
        path.ownerPayload == UINT64_MAX)
      return false;
    owner = path.watchOwner;
    payload = path.ownerPayload;
    managed = path.ownerManaged;
  }
  if (managed == 1)
    return !talos_rt_made_postponed(context, owner);
  uint32_t id = 0;
  int64_t offset = 0;
  return !decodeNativeAutomatic(payload, id, offset);
}

extern "C" talos_rt_status
talos_rt_v1_reference_path_store(talos_rt_gc_lane_v1 *lane,
                                 talos_rt_object_v1 *path, const void *value,
                                 const void *unknown) {
  return referencePathStoreImpl(lane, path, value, unknown, /*writeFlags=*/0);
}
