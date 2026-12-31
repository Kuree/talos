//===- ElementWatches.cpp - Waits for elements of a container --------===//
//
// always_comb waits for the longest static prefix of a select (IEEE 1800-2023
// 9.2.2.2.1, 11.5.3), so a constant index of a queue, dynamic or associative
// array wakes it only when that element changes. A record for each watched
// element keeps its value. A write to the array and a new array in the
// variable compare the element with it.
//
//===----------------------------------------------------------------------===//

#include "ProcessShared.h"
#include "RuntimeInternal.h"
#include "VPIValueChange.h"
#include "talos/Runtime/ContainerLayout.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

using namespace talos::process;
using namespace talos::runtime;
using talos::runtime_detail::ContainerHeader;

struct ElementWatches {
  struct Part {
    uint64_t key, low, width;
    std::string text;
    std::vector<uint8_t> value;
  };
  struct Watch {
    uint64_t token = 0;
    uint64_t container = 0;
    uint32_t flags;
    std::vector<uint8_t> table;
    std::vector<Part> parts;
    std::vector<uint8_t> scratch;
    bool fourState() const { return flags & 1; }
    bool strings() const { return flags & 2; }
  };
  std::unordered_map<uint64_t, std::vector<std::unique_ptr<Watch>>> bySignal;
  std::unordered_map<uint64_t, std::vector<Watch *>> byContainer;
  std::vector<std::unique_ptr<SignalSubscription>> subscriptions;
};

void ElementWatchesDeleter::operator()(ElementWatches *watches) const {
  delete watches;
}

/// The array in the variable at `signal`, or null.
static talos_rt_object_v1 *containerAt(talos_rt_context *context,
                                       uint64_t signal) {
  talos_rt_managed_word_v1 word = 0;
  for (uint64_t bit = 0; bit != sizeof(word) * 8; ++bit) {
    bool value = false, unknown = false;
    if (!talos_rt_read_signal_bit_unlocked(context, signal, bit, value, unknown,
                                           /*useSnapshot=*/false))
      return nullptr;
    word |= talos_rt_managed_word_v1{value} << bit;
  }
  word = talos_rt_v1_gc_candidate_root(context, word,
                                       TALOS_RT_MANAGED_ROOT_KIND_CONTAINER);
  return word ? talos_rt_object_from_managed_word(word) : nullptr;
}

using Watch = ElementWatches::Watch;
using Part = ElementWatches::Part;

// Missing entries have the array default. A variable without an array
// has the element type's default (7.4.5, 7.8.6).
static bool readElement(talos_rt_object_v1 *container, const ContainerHeader &h,
                        Watch &watch, Part &part) {
  size_t size = (part.low + part.width + 7) / 8;
  if (!container) {
    watch.scratch.assign(size, 0);
    watch.scratch.resize(size * 2, watch.fourState() ? 0xff : 0);
    return true;
  }
  if (h.element->value_size < size ||
      bool(h.element->flags & TALOS_RT_ELEMENT_FOUR_STATE) != watch.fourState())
    return false;
  size = h.element->value_size;
  watch.scratch.resize(size * 2);
  uint8_t *value = watch.scratch.data();
  uint8_t *unknown = watch.fourState() ? value + size : nullptr;
  if (h.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return talos_rt_v1_container_read(container, part.key, value, unknown) ==
           TALOS_RT_OK;
  if (watch.strings())
    return talos_rt_read_string_element(container, part.text.data(),
                                        part.text.size(), value, unknown);
  talos_rt_assoc_key_v1 key{};
  key.kind = h.keyKind;
  key.width = h.keyWidth;
  if (key.width > 64 || h.keyKind == TALOS_RT_ASSOC_KEY_STRING)
    return false;
  if (key.width < 64)
    part.key &= (uint64_t{1} << key.width) - 1;
  key.value = part.key;
  uint32_t present;
  return talos_rt_v1_assoc_read_quiet(container, &key, value, size, unknown,
                                      unknown ? size : 0,
                                      &present) == TALOS_RT_OK;
}

// Compare at every commit, including while disarmed. A pulse that ends
// before the process runs must still have set its latch.
static bool refresh(Part &part, const uint8_t *planes, uint64_t size,
                    bool fourState) {
  uint64_t end = part.low + part.width;
  size_t first = part.low / 8, count = (end + 7) / 8 - first;
  bool initial = part.value.empty();
  if (initial)
    part.value.resize(fourState ? 2 * count : count);
  bool changed = false;
  for (unsigned plane = 0; plane != (fourState ? 2u : 1u); ++plane) {
    auto *old = part.value.data() + plane * count;
    auto *now = planes + first + plane * size;
    for (size_t byte = 0; byte < count; ++byte) {
      unsigned mask = 0xff;
      if (!byte)
        mask &= 0xff << (part.low % 8);
      if (byte + 1 == count && end % 8)
        mask &= (1u << (end % 8)) - 1;
      changed |= ((old[byte] ^ now[byte]) & mask) != 0;
      old[byte] = now[byte];
    }
  }
  return !initial && changed;
}

static bool update(talos_rt_context *context, talos_rt_object_v1 *container,
                   Watch &watch, const ElementChange *change = nullptr) {
  bool changed = false;
  if (change && watch.strings() == bool(change->text)) {
    auto compare = [&](const Part &part) {
      if (watch.strings())
        return std::string_view(part.text).compare(
            std::string_view(change->text, change->length));
      return part.key < change->key ? -1 : int(part.key != change->key);
    };
    auto it = std::lower_bound(
        watch.parts.begin(), watch.parts.end(), 0,
        [&](const Part &part, int) { return compare(part) < 0; });
    for (; it != watch.parts.end() && !compare(*it); ++it) {
      if (it->low + it->width > change->size * 8)
        return false;
      changed |= refresh(*it, change->planes, change->size, watch.fourState());
    }
  } else {
    ContainerHeader header{};
    if (container && talos_rt_managed_object_access(
                         container, TALOS_RT_MANAGED_CONTAINER,
                         [](void *copy, uint8_t *object,
                            uint64_t extent) -> talos_rt_status {
                           if (extent != sizeof(ContainerHeader))
                             return TALOS_RT_INVALID_HANDLE;
                           std::memcpy(copy, object, sizeof(ContainerHeader));
                           return TALOS_RT_OK;
                         },
                         &header) != TALOS_RT_OK)
      return false;
    for (auto &part : watch.parts) {
      if (!readElement(container, header, watch, part)) {
        context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
        return false;
      }
      changed |= refresh(part, watch.scratch.data(), watch.scratch.size() / 2,
                         watch.fourState());
    }
  }
  return !changed ||
         (talos_rt_notify_managed_waiters_unlocked(context, watch.token) &&
          talos_rt_notify_observer_managed_unlocked(context, watch.token));
}

/// Makes `watch` follow `container`, the array that its variable holds now.
static void attach(ElementWatches &watches, ElementWatches::Watch &watch,
                   talos_rt_object_v1 *container) {
  uint64_t identity =
      container ? talos_rt_managed_object_identity(container) : 0;
  if (identity == watch.container)
    return;
  if (auto old = watches.byContainer.find(watch.container);
      old != watches.byContainer.end()) {
    auto &list = old->second;
    list.erase(std::remove(list.begin(), list.end(), &watch), list.end());
    if (list.empty())
      watches.byContainer.erase(old);
  }
  if (identity)
    watches.byContainer[identity].push_back(&watch);
  watch.container = identity;
  if (container)
    talos_rt_watch_container_elements(container);
}

bool talos_rt_element_container_replaced_unlocked(talos_rt_context *context,
                                                  uint64_t signal) {
  auto found = context->elementWatches->bySignal.find(signal);
  if (found == context->elementWatches->bySignal.end())
    return true;
  talos_rt_object_v1 *container = containerAt(context, signal);
  TALOS_RT_TRY {
    for (auto &watch : found->second) {
      attach(*context->elementWatches, *watch, container);
      if (!update(context, container, *watch))
        return false;
    }
    return true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return false;
}

bool talos_rt_container_elements_changed_unlocked(talos_rt_context *context,
                                                  talos_rt_object_v1 *container,
                                                  uint64_t identity,
                                                  const ElementChange *change) {
  if (!context->elementWatches)
    return true;
  auto found = context->elementWatches->byContainer.find(identity);
  if (found == context->elementWatches->byContainer.end())
    return true;
  TALOS_RT_TRY {
    for (ElementWatches::Watch *watch : found->second)
      if (!update(context, container, *watch, change))
        return false;
    return true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return false;
}

extern "C" uint64_t talos_rt_v1_element_watch(talos_rt_context *context,
                                              uint64_t signal, int64_t key,
                                              uint64_t low, uint64_t width,
                                              uint32_t fourState) {
  uint64_t table[] = {uint64_t(key), low, width};
  return talos_rt_v1_element_watch_group(context, signal, table, sizeof(table),
                                         fourState != 0);
}

extern "C" uint64_t talos_rt_v1_element_watch_group(talos_rt_context *context,
                                                    uint64_t signal,
                                                    const void *table,
                                                    uint64_t size,
                                                    uint32_t flags) {
  if (!context || signal == UINT64_MAX || !table || !size || size > SIZE_MAX ||
      flags > 3)
    return 0;
  ContextMutexLock lock(context);
  TALOS_RT_TRY {
    if (!context->elementWatches)
      context->elementWatches.reset(new ElementWatches);
    ElementWatches &watches = *context->elementWatches;
    auto &list = watches.bySignal[signal];
    for (const auto &watch : list)
      if (watch->flags == flags && watch->table.size() == size &&
          !std::memcmp(table, watch->table.data(), size))
        return watch->token;
    if (context->nextManagedWatchToken == 0 ||
        context->nextManagedWatchToken >= kClassWatchGroupBit)
      return 0;
    auto watch = std::make_unique<Watch>();
    watch->flags = flags;
    auto *data = static_cast<const uint8_t *>(table);
    watch->table.assign(data, data + size);
    while (size) {
      uint64_t triple[3];
      if (size < sizeof(triple))
        return 0;
      std::memcpy(triple, data, sizeof(triple));
      data += sizeof(triple);
      size -= sizeof(triple);
      if (!triple[2] || triple[1] > UINT32_MAX ||
          triple[2] > UINT32_MAX - triple[1])
        return 0;
      Part part{triple[0], triple[1], triple[2], {}, {}};
      if (watch->strings()) {
        if (part.key > size || size % 8)
          return 0;
        part.text.assign(reinterpret_cast<const char *>(data), part.key);
        uint64_t padded = (part.key + 7) & ~uint64_t(7);
        data += padded;
        size -= padded;
      }
      if (!watch->parts.empty()) {
        auto &last = watch->parts.back();
        if (watch->strings() ? part.text < last.text : part.key < last.key)
          return 0;
      }
      watch->parts.push_back(std::move(part));
    }
    if (list.empty() &&
        !talos_rt_register_runtime_signal_subscription_unlocked(
            context, signal, sizeof(talos_rt_managed_word_v1) * 8,
            SignalSubscription::ContainerVariable, signal,
            watches.subscriptions))
      return 0;
    watch->token = context->nextManagedWatchToken++;
    list.push_back(std::move(watch));
    ElementWatches::Watch &added = *list.back();
    talos_rt_object_v1 *container = containerAt(context, signal);
    attach(watches, added, container);
    return update(context, container, added) ? added.token : 0;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return 0;
}
