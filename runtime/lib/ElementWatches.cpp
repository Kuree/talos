//===- ElementWatches.cpp - Waits for one element of a container --------===//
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
#include <unordered_map>
#include <vector>

using namespace talos::process;
using namespace talos::runtime;
using talos::runtime_detail::ContainerHeader;

struct ElementWatches {
  struct Watch {
    uint64_t signal = 0;
    int64_t key = 0;
    uint64_t low = 0;
    uint64_t width = 0;
    bool fourState = false;
    uint64_t token = 0;
    // The identity of the array that the variable holds, or 0 for none.
    uint64_t container = 0;
    // The element as it was, value plane first. Only the watched bits count.
    std::vector<uint8_t> value;
    std::vector<uint8_t> scratch;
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

/// Reads the watched element of `container` into the scratch copy. A missing
/// element has the default value (7.4.5, 7.8.6). So has any element of a
/// variable that holds no array yet.
static bool readElement(talos_rt_object_v1 *container,
                        ElementWatches::Watch &watch) {
  uint64_t size = (watch.low + watch.width + 7) / 8;
  if (!container) {
    watch.scratch.assign(size, 0);
    watch.scratch.resize(size * 2, watch.fourState ? 0xff : 0);
    return true;
  }
  ContainerHeader header;
  if (talos_rt_managed_object_access(
          container, TALOS_RT_MANAGED_CONTAINER,
          [](void *copy, uint8_t *object, uint64_t extent) -> talos_rt_status {
            if (extent != sizeof(ContainerHeader))
              return TALOS_RT_INVALID_HANDLE;
            std::memcpy(copy, object, sizeof(ContainerHeader));
            return TALOS_RT_OK;
          },
          &header) != TALOS_RT_OK)
    return false;
  bool fourState = header.element->flags & TALOS_RT_ELEMENT_FOUR_STATE;
  if (header.element->value_size < size || fourState != watch.fourState)
    return false;
  size = header.element->value_size;
  watch.scratch.assign(size * 2, 0);
  uint8_t *value = watch.scratch.data();
  uint8_t *unknown = fourState ? value + size : nullptr;
  if (header.kind != TALOS_RT_CONTAINER_ASSOCIATIVE_ARRAY)
    return talos_rt_v1_container_read(container, watch.key, value, unknown) ==
           TALOS_RT_OK;
  talos_rt_assoc_key_v1 key{};
  key.kind = header.keyKind;
  key.width = header.keyWidth;
  key.value = static_cast<uint64_t>(watch.key);
  if (header.keyWidth < 64)
    key.value &= (uint64_t{1} << header.keyWidth) - 1;
  uint32_t present = 0;
  return talos_rt_v1_assoc_read_quiet(container, &key, value, size, unknown,
                                      fourState ? size : 0,
                                      &present) == TALOS_RT_OK;
}

/// Whether the watched bits of the scratch copy differ from those it had.
static bool differs(const ElementWatches::Watch &watch) {
  const uint64_t oldSize = watch.value.size() / 2;
  const uint64_t newSize = watch.scratch.size() / 2;
  const uint64_t end = watch.low + watch.width;
  for (uint64_t byte = watch.low / 8; byte * 8 < end; ++byte) {
    unsigned mask = 0xff;
    if (byte == watch.low / 8)
      mask &= 0xff << (watch.low % 8);
    if (end - byte * 8 < 8)
      mask &= (1u << (end - byte * 8)) - 1;
    if (((watch.value[byte] ^ watch.scratch[byte]) |
         (watch.value[oldSize + byte] ^ watch.scratch[newSize + byte])) &
        mask)
      return true;
  }
  return false;
}

/// Compares the element with what it was, and wakes the processes that wait
/// for it if it differs.
static bool update(talos_rt_context *context, talos_rt_object_v1 *container,
                   ElementWatches::Watch &watch) {
  if (!readElement(container, watch)) {
    context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
    return false;
  }
  bool changed = !watch.value.empty() && differs(watch);
  watch.value.swap(watch.scratch);
  return !changed ||
         talos_rt_notify_managed_waiters_unlocked(context, watch.token);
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
                                                  const int64_t *index) {
  if (!context->elementWatches)
    return true;
  auto found = context->elementWatches->byContainer.find(identity);
  if (found == context->elementWatches->byContainer.end())
    return true;
  TALOS_RT_TRY {
    for (ElementWatches::Watch *watch : found->second)
      if ((!index || *index == watch->key) &&
          !update(context, container, *watch))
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
  if (!context || signal == UINT64_MAX || width == 0)
    return 0;
  ContextMutexLock lock(context);
  TALOS_RT_TRY {
    if (!context->elementWatches)
      context->elementWatches.reset(new ElementWatches);
    ElementWatches &watches = *context->elementWatches;
    auto &list = watches.bySignal[signal];
    for (const auto &watch : list)
      if (watch->key == key && watch->low == low && watch->width == width)
        return watch->token;
    if (context->nextManagedWatchToken == 0 ||
        context->nextManagedWatchToken >= kClassWatchGroupBit)
      return 0;
    // The record stays, and so does its view of the variable: it knows the
    // element also while its process runs.
    if (list.empty() &&
        !talos_rt_register_runtime_signal_subscription_unlocked(
            context, signal, sizeof(talos_rt_managed_word_v1) * 8,
            SignalSubscription::ContainerVariable, signal,
            watches.subscriptions))
      return 0;
    auto watch = std::make_unique<ElementWatches::Watch>();
    watch->signal = signal;
    watch->key = key;
    watch->low = low;
    watch->width = width;
    watch->fourState = fourState != 0;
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
