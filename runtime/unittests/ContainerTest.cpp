//===- ContainerTest.cpp - Managed string and container runtime tests -----===//

#include "talos/Runtime/Runtime.h"

#include "../lib/ContainerStorageInternal.h"
#include "../lib/PrivateEntries.h"
#include "../lib/RuntimeInternal.h"

#include "gtest/gtest.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

const talos_rt_trace_entry_v1 managedWordTraceEntry{
    0, 0, 1, TALOS_RT_TRACE_STRONG, TALOS_RT_MANAGED_SLOT_CONTAINER, nullptr};
const talos_rt_trace_layout_v1 managedWordTraceLayout{
    TALOS_RT_VERSION,
    0,
    sizeof(talos_rt_managed_word_v1),
    alignof(talos_rt_managed_word_v1),
    &managedWordTraceEntry,
    1};
const talos_rt_trace_entry_v1 stringTraceEntry{
    0, 0, 1, TALOS_RT_TRACE_STRONG, TALOS_RT_MANAGED_SLOT_STRING, nullptr};
// A managed string is a tagged 64-bit word, not a pointer, so its slot stays
// eight bytes wide at any pointer width.
const talos_rt_trace_layout_v1 stringTraceLayout{
    TALOS_RT_VERSION,           0,
    sizeof(talos_rt_string_v1), alignof(talos_rt_string_v1),
    &stringTraceEntry,          1};
const talos_rt_element_type_v1 wordElement{
    TALOS_RT_VERSION, TALOS_RT_ELEMENT_BITS, 1,  0,       0,
    sizeof(uint64_t), alignof(uint64_t),     64, nullptr, nullptr};
const talos_rt_element_type_v1 byteElement{
    TALOS_RT_VERSION, TALOS_RT_ELEMENT_BITS, 4, 0,       0,
    sizeof(uint8_t),  alignof(uint8_t),      8, nullptr, nullptr};
const talos_rt_element_type_v1 logicElement{TALOS_RT_VERSION,
                                            TALOS_RT_ELEMENT_LOGIC,
                                            5,
                                            TALOS_RT_ELEMENT_FOUR_STATE,
                                            0,
                                            sizeof(uint8_t),
                                            alignof(uint8_t),
                                            4,
                                            nullptr,
                                            nullptr};
const talos_rt_element_type_v1 stringElement{TALOS_RT_VERSION,
                                             TALOS_RT_ELEMENT_STRING,
                                             2,
                                             0,
                                             0,
                                             sizeof(talos_rt_string_v1),
                                             alignof(talos_rt_string_v1),
                                             0,
                                             &stringTraceLayout,
                                             nullptr};
const talos_rt_element_type_v1 containerElement{
    TALOS_RT_VERSION,
    TALOS_RT_ELEMENT_CONTAINER_HANDLE,
    3,
    0,
    0,
    sizeof(talos_rt_managed_word_v1),
    alignof(talos_rt_managed_word_v1),
    0,
    &managedWordTraceLayout,
    nullptr};

class ManagedValueTest : public ::testing::Test {
protected:
  void SetUp() override {
    ASSERT_EQ(talos_rt_v1_context_create(&context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  }

  void TearDown() override {
    if (lane) {
      EXPECT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
      EXPECT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
    }
    talos_rt_v1_context_destroy(context);
  }

  talos_rt_context *context = nullptr;
  talos_rt_gc_lane_v1 *lane = nullptr;
};

class SampledPropertyTest : public ::testing::Test {
protected:
  using Word = talos_rt_managed_word_v1;
  const talos_rt_trace_entry_v1 entry{sizeof(Word),
                                      sizeof(Word),
                                      2,
                                      TALOS_RT_TRACE_EMBEDDED,
                                      TALOS_RT_MANAGED_SLOT_INVALID,
                                      &managedWordTraceLayout};
  const talos_rt_trace_layout_v1 layout{
      TALOS_RT_VERSION, 0, 3 * sizeof(Word), alignof(Word), &entry, 1};
  talos_rt_class_descriptor_v1 type{};
  talos_rt_context *context = nullptr;
  std::optional<ManagedExecutionScope> scope;
  talos_rt_gc_lane_v1 *lane = nullptr;
  talos_rt_object_v1 *owner = nullptr;
  talos_rt_gc_root_v1 root{};

  void SetUp() override {
    type.version = TALOS_RT_VERSION;
    type.class_id = 1;
    type.instance_size = layout.size;
    type.instance_alignment = layout.alignment;
    type.layout = &layout;
    ASSERT_EQ(talos_rt_v1_context_create(&context), TALOS_RT_OK);
    // Capture and the test must use the same lane for allocation-time GC.
    scope.emplace(context);
    ASSERT_EQ(scope->getStatus(), TALOS_RT_OK);
    lane = scope->getLane();
    ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &owner), TALOS_RT_OK);
  }

  void TearDown() override {
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
    scope.reset();
    talos_rt_v1_context_destroy(context);
  }

  void install(size_t index, talos_rt_object_v1 **queue) {
    ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, queue),
              TALOS_RT_OK);
    Word word = talos_rt_managed_word_from_object(*queue);
    ASSERT_EQ(talos_rt_v1_object_write(owner, index * sizeof(Word), &word,
                                       sizeof(word)),
              TALOS_RT_OK);
  }

  talos_rt_object_v1 *read(size_t index) {
    talos_rt_object_v1 *sample = nullptr;
    EXPECT_EQ(talos_rt_v1_object_sampled(lane, owner, &sample), TALOS_RT_OK);
    Word word = 0;
    EXPECT_EQ(talos_rt_v1_object_read(sample, index * sizeof(Word), &word,
                                      sizeof(Word)),
              TALOS_RT_OK);
    return talos_rt_object_from_managed_word(word);
  }

  bool watched(talos_rt_object_v1 *object) {
    bool result = false;
    EXPECT_EQ(talos_rt_mutate_owned_container(
                  lane, object,
                  [](void *, uint8_t *, uint64_t) { return TALOS_RT_OK; },
                  nullptr, result),
              TALOS_RT_OK);
    return result;
  }

  void registerQueues(unsigned count) {
    ASSERT_EQ(talos_rt_v1_class_register(context, &type), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_sampled_property_register(context, 1, sizeof(Word),
                                                    count * sizeof(Word)),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_object_allocate(lane, &type, &owner), TALOS_RT_OK);
  }

  talos_rt_object_v1 *installNested(size_t index) {
    talos_rt_object_v1 *outer = nullptr, *inner = nullptr;
    EXPECT_EQ(
        talos_rt_v1_queue_create(lane, &containerElement, UINT64_MAX, &outer),
        TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &inner),
              TALOS_RT_OK);
    Word word = talos_rt_managed_word_from_object(inner);
    EXPECT_EQ(talos_rt_v1_queue_push(lane, outer, 0, &word, nullptr),
              TALOS_RT_OK);
    word = talos_rt_managed_word_from_object(outer);
    EXPECT_EQ(talos_rt_v1_object_write(owner, index * sizeof(Word), &word,
                                       sizeof(word)),
              TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_container_read(outer, 0, &word, nullptr),
              TALOS_RT_OK);
    return talos_rt_object_from_managed_word(word);
  }

  void advance() {
    context->schedulerTime++;
    ASSERT_EQ(talos_rt_capture_preponed_unlocked(context), TALOS_RT_OK);
  }
};

// Overlapping registrations share a copy range and one dirty bit per slot.
TEST_F(SampledPropertyTest, CoalescesSampledProperties) {
  ASSERT_EQ(talos_rt_v1_class_register(context, &type), TALOS_RT_OK);
  for (size_t i : {2, 1, 2})
    ASSERT_EQ(talos_rt_v1_sampled_property_register(
                  context, 1, i * sizeof(Word), sizeof(Word)),
              TALOS_RT_OK);
  const auto &plan = context->sampledClasses.at(&type);
  ASSERT_EQ(plan.fields.size(), 1u);
  EXPECT_EQ(plan.fields.front().offset, sizeof(Word));
  EXPECT_EQ(plan.fields.front().size, 2 * sizeof(Word));
  ASSERT_EQ(plan.containers.size(), 2u);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &type, &owner), TALOS_RT_OK);
  talos_rt_object_v1 *queue = nullptr;
  install(2, &queue);
  EXPECT_EQ(context->dirtySampledContainers.size(), 1u);
}

// Writing one word of a fixed array leaves its other slots clean.
TEST_F(SampledPropertyTest, QueuesOnlyWrittenSlice) {
  registerQueues(2);
  talos_rt_object_v1 *a = nullptr, *b = nullptr;
  install(1, &a);
  install(2, &b);
  advance();
  Word word = talos_rt_managed_word_from_object(a);
  for (int i = 0; i < 2; ++i)
    ASSERT_EQ(talos_rt_v1_object_write_slice(owner, sizeof(Word),
                                             2 * sizeof(Word), 64, 64, &word,
                                             nullptr, 0),
              TALOS_RT_OK);
  ASSERT_EQ(context->dirtySampledContainers.size(), 1u);
  EXPECT_EQ(context->dirtySampledContainers[0].second, 1u);
  word = 0;
  ASSERT_EQ(talos_rt_v1_object_write(owner, sizeof(Word), &word, sizeof(word)),
            TALOS_RT_OK);
  EXPECT_EQ(context->dirtySampledContainers.size(), 2u);
}

// A mutation queues every owner. Only Preponed arms the next notification.
TEST_F(SampledPropertyTest, ArmsQueueOncePerCapture) {
  registerQueues(2);
  talos_rt_object_v1 *queue = nullptr;
  install(1, &queue);
  Word word = talos_rt_managed_word_from_object(queue);
  ASSERT_EQ(
      talos_rt_v1_object_write(owner, 2 * sizeof(Word), &word, sizeof(word)),
      TALOS_RT_OK);
  for (Word i = 0; i < 2; ++i) {
    advance();
    EXPECT_TRUE(watched(queue));
    ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &i, nullptr), TALOS_RT_OK);
    EXPECT_FALSE(watched(queue));
    EXPECT_EQ(context->dirtySampledContainers.size(), 2u);
    EXPECT_EQ(talos_rt_v1_container_size(read(1)), i);
    EXPECT_EQ(talos_rt_v1_container_size(read(2)), i);
  }
  // A real size wait must still see subsequent changes.
  ASSERT_NE(talos_rt_v1_managed_watch(queue,
                                      TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE, 0),
            0u);
  EXPECT_TRUE(watched(queue));
}

// Only descendants of the sampled outer queue propagate up the tree.
TEST_F(SampledPropertyTest, SamplesOnlyEnclosingQueues) {
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1u << 20), TALOS_RT_OK);
  registerQueues(1);
  auto *sampled = installNested(1);
  auto *other = installNested(2);
  for (Word i = 0; i < 2; ++i) {
    advance();
    EXPECT_FALSE(talos_rt_notify_container_watch(other, nullptr));
    ASSERT_EQ(talos_rt_v1_queue_push(lane, sampled, 0, &i, nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(context->dirtySampledContainers.size(), 1u);
    EXPECT_FALSE(talos_rt_notify_container_watch(sampled, nullptr));
    Word child = 0;
    ASSERT_EQ(talos_rt_v1_container_read(read(1), 0, &child, nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(
        talos_rt_v1_container_size(talos_rt_object_from_managed_word(child)),
        i);
  }
}

// Save only the selected bytes of a sparse class without traced fields.
// A collection between writes can reuse the storage, never the old value.
TEST_F(SampledPropertyTest, ReusesUntracedSampleBytes) {
  constexpr size_t begin = 2 * sizeof(Word);
  type.instance_size = 1024;
  type.layout = nullptr;
  ASSERT_EQ(talos_rt_v1_class_register(context, &type), TALOS_RT_OK);
  for (size_t offset : {begin, begin + 9, begin + 100})
    ASSERT_EQ(talos_rt_v1_sampled_property_register(context, 1, offset, 1),
              TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &type, &owner), TALOS_RT_OK);
  auto write = [&](size_t offset, uint8_t value) {
    ASSERT_EQ(talos_rt_v1_object_write(owner, offset, &value, 1), TALOS_RT_OK);
  };
  write(begin, 11);
  write(begin + 9, 12);
  write(begin + 100, 13);
  advance();
  write(begin + 1, 21);
  write(begin + 99, 22);
  EXPECT_TRUE(context->sampledObjects.empty());
  // Only the unknown plane overlaps a sampled byte.
  uint8_t value = 31, unknown = 32;
  ASSERT_EQ(talos_rt_v1_object_write_slice(owner, begin + 1, 8, 0, 8, &value,
                                           &unknown, 1),
            TALOS_RT_OK);
  auto id = talos_rt_v1_object_id(owner);
  ASSERT_EQ(context->sampledObjects.count(id), 1u);
  const auto &bytes = context->sampledObjects.at(id).saved;
  EXPECT_EQ(bytes, (std::vector<uint8_t>{11, 12, 13}));
  auto *data = bytes.data();
  advance();
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  ASSERT_EQ(context->sampledObjects.count(id), 1u);
  EXPECT_EQ(context->sampledObjects.at(id).saved.data(), data);
  // A wide store starting and ending in gaps still touches the middle.
  std::array<uint8_t, 80> wide{};
  ASSERT_EQ(
      talos_rt_v1_object_write(owner, begin + 2, wide.data(), wide.size()),
      TALOS_RT_OK);
  talos_rt_object_v1 *image = nullptr;
  ASSERT_EQ(talos_rt_v1_object_sampled(lane, owner, &image), TALOS_RT_OK);
  ASSERT_NE(image, owner);
  for (auto [offset, expected] :
       {std::pair{begin, 11}, {begin + 9, 32}, {begin + 100, 13}}) {
    uint8_t saved = 0;
    EXPECT_EQ(talos_rt_v1_object_read(image, offset, &saved, 1), TALOS_RT_OK);
    EXPECT_EQ(saved, expected);
  }
  owner = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_TRUE(context->sampledObjects.empty());
}

// Replacing a handle can leave its old tree alive through a different
// property. The old tree must stop forwarding changes to the sampled slot.
TEST_F(SampledPropertyTest, DisarmsReplacedTree) {
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1u << 20), TALOS_RT_OK);
  registerQueues(1);
  auto *inner = installNested(1);
  Word handle = 0;
  ASSERT_EQ(talos_rt_v1_object_read(owner, sizeof(Word), &handle, sizeof(Word)),
            TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_object_write(owner, 2 * sizeof(Word), &handle, sizeof(Word)),
      TALOS_RT_OK);
  advance();
  Word zero = 0;
  ASSERT_EQ(talos_rt_v1_object_write(owner, sizeof(Word), &zero, sizeof(Word)),
            TALOS_RT_OK);
  advance();
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_FALSE(watched(talos_rt_object_from_managed_word(handle)));
  EXPECT_FALSE(talos_rt_notify_container_watch(inner, nullptr));
  EXPECT_TRUE(context->sampledContainerOwners.empty());
}

// A packed insert reaches only the bytes that contain surviving bits.
TEST_F(SampledPropertyTest, ChecksInsertedBytes) {
  type.layout = nullptr;
  ASSERT_EQ(talos_rt_v1_class_register(context, &type), TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_sampled_property_register(context, 1, sizeof(Word) + 1, 1),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &type, &owner), TALOS_RT_OK);
  advance();
  auto insert = [&](int64_t low) {
    ASSERT_EQ(talos_rt_v1_object_bits_insert(owner, sizeof(Word), 128, low, 1,
                                             0xffff, 16),
              TALOS_RT_OK);
  };
  insert(-8);
  insert(120);
  EXPECT_TRUE(context->sampledObjects.empty());
  insert(-7);
  EXPECT_EQ(context->sampledObjects.size(), 1u);
}

// Replacing the first copy can collect before the second copy is reused.
TEST_F(SampledPropertyTest, SampledQueueProperty) {
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &type, &owner), TALOS_RT_OK);
  talos_rt_object_v1 *queue = nullptr, *sibling = nullptr, *sample = nullptr;
  ASSERT_EQ(talos_rt_v1_object_sampled(lane, owner, &sample), TALOS_RT_OK);
  install(1, &queue);
  install(2, &sibling);
  for (uint64_t i = 0; i < 7; ++i)
    ASSERT_EQ(talos_rt_v1_queue_push(lane, sibling, 0, &i, nullptr),
              TALOS_RT_OK);
  for (uint64_t i = 1; i <= 2; ++i) {
    advance();
    ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &i, nullptr), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_container_size(read(1)), i - 1);
    EXPECT_EQ(talos_rt_v1_container_size(read(2)), 7u);
  }
  advance();
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  auto *saved = read(1);
  EXPECT_EQ(talos_rt_v1_container_size(saved), 2u);
  advance();
  EXPECT_EQ(read(1), saved);
}

// Only the first queue is sampled. A write to the second cannot set aside
// the object or schedule either queue for capture (16.5.1).
TEST_F(SampledPropertyTest, OnlyWrittenSampledContainersNeedCapture) {
  ASSERT_EQ(talos_rt_v1_class_register(context, &type), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_sampled_property_register(context, 1, sizeof(Word),
                                                  sizeof(Word)),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &type, &owner), TALOS_RT_OK);
  talos_rt_object_v1 *used = nullptr, *unused = nullptr;
  install(2, &unused);
  EXPECT_TRUE(context->sampledObjects.empty());
  install(1, &used);
  ASSERT_EQ(context->dirtySampledContainers.size(), 1u);
  advance();
  uint64_t value = 42;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, unused, 0, &value, nullptr),
            TALOS_RT_OK);
  EXPECT_TRUE(context->dirtySampledContainers.empty());
  for (unsigned i = 0; i < 2; ++i)
    ASSERT_EQ(talos_rt_v1_queue_push(lane, used, 0, &value, nullptr),
              TALOS_RT_OK);
  EXPECT_EQ(context->dirtySampledContainers.size(), 1u);
  EXPECT_EQ(talos_rt_v1_container_size(read(1)), 0u);
  owner = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_TRUE(context->sampledContainerOwners.empty());
  advance();
  EXPECT_TRUE(context->dirtySampledContainers.empty());
}

// Expiring a sample drops discarded referents and materialized images while
// retaining cached container copies needed by later mutations (8.29, 16.5.1).
TEST_F(SampledPropertyTest, ExpiredSampleKeepsCachedContainerCopy) {
  const talos_rt_trace_entry_v1 mixedEntries[2]{
      {sizeof(Word), 0, 1, TALOS_RT_TRACE_STRONG,
       TALOS_RT_MANAGED_SLOT_CONTAINER, nullptr},
      {2 * sizeof(Word), 0, 1, TALOS_RT_TRACE_STRONG,
       TALOS_RT_MANAGED_SLOT_CLASS, nullptr}};
  const talos_rt_trace_layout_v1 mixedLayout{
      TALOS_RT_VERSION, 0, 3 * sizeof(Word), alignof(Word), mixedEntries, 2};
  talos_rt_class_descriptor_v1 mixed{};
  mixed.version = TALOS_RT_VERSION;
  mixed.class_id = 2;
  mixed.instance_size = mixedLayout.size;
  mixed.instance_alignment = mixedLayout.alignment;
  mixed.layout = &mixedLayout;
  ASSERT_EQ(talos_rt_v1_class_register(context, &mixed), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_sampled_property_register(context, 2, sizeof(Word),
                                                  sizeof(Word)),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_sampled_property_register(context, 2, 2 * sizeof(Word),
                                                  sizeof(Word)),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1u << 20), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &mixed, &owner), TALOS_RT_OK);
  auto liveCount = [&]() {
    talos_rt_gc_statistics_v1 stats{};
    EXPECT_EQ(talos_rt_v1_gc_statistics(context, &stats), TALOS_RT_OK);
    return stats.live_objects;
  };
  talos_rt_object_v1 *queue = nullptr, *child = nullptr;
  install(1, &queue);
  uint64_t v1 = 10, v2 = 20, v3 = 30;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &v1, nullptr), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &mixed, &child), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_field_store(owner, 2 * sizeof(Word), child),
            TALOS_RT_OK);
  child = nullptr;
  advance();
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  uint64_t baseWithChild = liveCount();

  // Drop child without touching queue or reading the sample.
  ASSERT_EQ(talos_rt_v1_object_field_store(owner, 2 * sizeof(Word), nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_EQ(liveCount(), baseWithChild);

  // Advancing time expires the unread sample and reclaims child, while the
  // cached queue copy survives for a mutation in the new time step.
  advance();
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_EQ(liveCount(), baseWithChild - 1);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &v2, nullptr), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(read(1)), 1u);

  // Repeat with a materialized image that holds a second discarded child.
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &mixed, &child), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_field_store(owner, 2 * sizeof(Word), child),
            TALOS_RT_OK);
  child = nullptr;
  advance();
  ASSERT_EQ(talos_rt_v1_object_field_store(owner, 2 * sizeof(Word), nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(read(1)), 2u);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_EQ(liveCount(), baseWithChild + 1);

  advance();
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_EQ(liveCount(), baseWithChild - 1);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &v3, nullptr), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(read(1)), 2u);
}

// Reclaiming a sampled object drops its pending container-capture entries and
// disarms the Preponed hook when no static snapshot needs it (8.29, 16.5.1).
TEST_F(SampledPropertyTest, PrunesDeadDirtySampledContainersOnCollection) {
  ASSERT_EQ(talos_rt_v1_class_register(context, &type), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_sampled_property_register(context, 1, sizeof(Word),
                                                  sizeof(Word)),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1u << 20), TALOS_RT_OK);
  talos_rt_object_v1 *queue = nullptr;
  for (unsigned i = 0; i < 128; ++i) {
    ASSERT_EQ(talos_rt_v1_object_allocate(lane, &type, &owner), TALOS_RT_OK);
    install(1, &queue);
  }
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_EQ(context->dirtySampledContainers.size(), 1u);
  EXPECT_NE(context->preponedSlotHooks & kPreponedSnapshotSlotHook, 0u);

  // The surviving owner is still captured at the next Preponed, which then
  // disarms the hook when no static snapshot exists.
  uint64_t v = 7;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &v, nullptr), TALOS_RT_OK);
  advance();
  EXPECT_TRUE(context->dirtySampledContainers.empty());
  EXPECT_EQ(context->preponedSlotHooks & kPreponedSnapshotSlotHook, 0u);

  // Dirty again, then drop the owner before time advances.
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &v, nullptr), TALOS_RT_OK);
  EXPECT_EQ(context->dirtySampledContainers.size(), 1u);
  EXPECT_NE(context->preponedSlotHooks & kPreponedSnapshotSlotHook, 0u);
  owner = nullptr;
  queue = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_TRUE(context->dirtySampledContainers.empty());
  EXPECT_TRUE(context->sampledContainerOwners.empty());
  EXPECT_EQ(context->preponedSlotHooks & kPreponedSnapshotSlotHook, 0u);
}

TEST_F(ManagedValueTest, StringsAreImmutableNonInternedManagedValues) {
  talos_rt_string_v1 first = 0;
  talos_rt_string_v1 second = 0;
  // Eight characters keep both values outside the seven-byte SSO storage.
  ASSERT_EQ(talos_rt_v1_string_create(lane, "Talos!!!", 8, &first),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_create(lane, "Talos!!!", 8, &second),
            TALOS_RT_OK);
  EXPECT_NE(first, second);
  EXPECT_EQ(talos_rt_v1_string_length(first), 8u);
  EXPECT_EQ(talos_rt_v1_string_hash(first), talos_rt_v1_string_hash(second));
  EXPECT_EQ(talos_rt_v1_string_compare(first, second), 0);

  const char *bytes = nullptr;
  uint64_t size = 0;
  char scratch[8];
  ASSERT_EQ(talos_rt_v1_string_view(first, scratch, &bytes, &size),
            TALOS_RT_OK);
  ASSERT_EQ(size, 8u);
  EXPECT_EQ(std::string(bytes, size), "Talos!!!");
  EXPECT_EQ(bytes[size], '\0');
  EXPECT_EQ(talos_rt_v1_string_getc(first, 0), 'T');
  EXPECT_EQ(talos_rt_v1_string_getc(first, -1), 0u);
  EXPECT_EQ(talos_rt_v1_string_getc(first, 8), 0u);

  talos_rt_string_v1 empty = first;
  ASSERT_EQ(talos_rt_v1_string_create(lane, nullptr, 0, &empty), TALOS_RT_OK);
  EXPECT_EQ(empty, 0u);
  EXPECT_EQ(talos_rt_v1_string_length(0), 0u);
  ASSERT_EQ(talos_rt_v1_string_view(0, scratch, &bytes, &size), TALOS_RT_OK);
  EXPECT_EQ(size, 0u);
  EXPECT_STREQ(bytes, "");
}

TEST_F(ManagedValueTest, StringSSOCoversEveryLengthAndEmbeddedNullBytes) {
  talos_rt_gc_statistics_v1 before{};
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &before), TALOS_RT_OK);
  for (uint64_t length = 0; length <= 7; ++length) {
    const char source[7] = {'A', '\0', 'B', static_cast<char>(0xff),
                            'C', '\0', 'D'};
    talos_rt_string_v1 string = UINT64_MAX;
    ASSERT_EQ(talos_rt_v1_string_create(nullptr, source, length, &string),
              TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_string_length(string), length);
    char scratch[8] = {};
    const char *bytes = nullptr;
    uint64_t size = UINT64_MAX;
    ASSERT_EQ(talos_rt_v1_string_view(string, scratch, &bytes, &size),
              TALOS_RT_OK);
    EXPECT_EQ(size, length);
    EXPECT_EQ(std::memcmp(bytes, source, static_cast<size_t>(length)), 0);
    EXPECT_EQ(bytes[length], '\0');
  }
  talos_rt_gc_statistics_v1 after{};
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &after), TALOS_RT_OK);
  EXPECT_EQ(after.allocated_objects, before.allocated_objects);

  char scratch[8];
  const char *bytes = nullptr;
  uint64_t size = 0;
  EXPECT_EQ(talos_rt_v1_string_view(2, scratch, &bytes, &size),
            TALOS_RT_INVALID_HANDLE);
  EXPECT_EQ(talos_rt_v1_string_view(3, scratch, &bytes, &size),
            TALOS_RT_INVALID_HANDLE);
  EXPECT_EQ(talos_rt_v1_string_view(UINT64_C(0x21), scratch, &bytes, &size),
            TALOS_RT_INVALID_HANDLE);
  EXPECT_EQ(talos_rt_v1_string_view(UINT64_C(0x1), scratch, &bytes, &size),
            TALOS_RT_INVALID_HANDLE);
  EXPECT_EQ(talos_rt_v1_string_view(UINT64_C(0x0000000000420005), scratch,
                                    &bytes, &size),
            TALOS_RT_INVALID_HANDLE);
  EXPECT_EQ(talos_rt_v1_string_view(UINT64_C(0x1000), scratch, &bytes, &size),
            TALOS_RT_INVALID_HANDLE);
}

TEST_F(ManagedValueTest, ScansNativeRawWordsWithoutTextInterpretation) {
  // Three native s_vpi_vecval records encode a non-byte-aligned 69-bit value.
  // Runtime logic stores aval^bval in its value plane and bval in unknown.
  std::array<uint32_t, 6> records{UINT32_C(0x80000001), UINT32_C(0x00000000),
                                  UINT32_C(0x00000001), UINT32_C(0x00000003),
                                  UINT32_C(0x00000010), UINT32_C(0x00000000)};
  talos_rt_string_v1 input = 0;
  ASSERT_EQ(talos_rt_v1_string_create(
                lane, reinterpret_cast<const char *>(records.data()),
                sizeof(records), &input),
            TALOS_RT_OK);
  std::array<uint64_t, 2> value{UINT64_MAX, UINT64_MAX};
  std::array<uint64_t, 2> unknown{UINT64_MAX, UINT64_MAX};
  uint32_t cursor = UINT32_MAX;
  uint32_t ok = 0;
  ASSERT_EQ(talos_rt_v1_string_scan_raw(
                input, 0, nullptr, 0, sizeof(records), 69, 1, 0, value.data(),
                sizeof(value), unknown.data(), sizeof(unknown), &cursor, &ok),
            TALOS_RT_OK);
  EXPECT_EQ(ok, 1u);
  EXPECT_EQ(cursor, sizeof(records));
  EXPECT_EQ(value[0], UINT64_C(0x0000000280000001));
  EXPECT_EQ(value[1] & UINT64_C(0x1f), UINT64_C(0x10));
  EXPECT_EQ(unknown[0], UINT64_C(0x0000000300000000));
  EXPECT_EQ(unknown[1] & UINT64_C(0x1f), 0u);

  std::array<uint32_t, 3> twoStateWords{
      UINT32_C(0x80000001), UINT32_C(0x00000003), UINT32_C(0x00000010)};
  ASSERT_EQ(talos_rt_v1_string_create(
                lane, reinterpret_cast<const char *>(twoStateWords.data()),
                sizeof(twoStateWords), &input),
            TALOS_RT_OK);
  value = {UINT64_MAX, UINT64_MAX};
  unknown = {UINT64_MAX, UINT64_MAX};
  ASSERT_EQ(talos_rt_v1_string_scan_raw(
                input, 0, nullptr, 0, sizeof(twoStateWords), 69, 0, 0,
                value.data(), sizeof(value), unknown.data(), sizeof(unknown),
                &cursor, &ok),
            TALOS_RT_OK);
  EXPECT_EQ(value[0], UINT64_C(0x0000000380000001));
  EXPECT_EQ(value[1] & UINT64_C(0x1f), UINT64_C(0x10));
  EXPECT_EQ(unknown[0], 0u);
  EXPECT_EQ(unknown[1] & UINT64_C(0x1f), 0u);

  // Suppressed raw fields consume their explicit byte count with no output
  // storage, while impossible typed widths fail before touching output spans.
  cursor = UINT32_MAX;
  ok = 0;
  EXPECT_EQ(talos_rt_v1_string_scan_raw(input, 0, nullptr, 0, 4, 0, 0, 4,
                                        nullptr, 0, nullptr, 0, &cursor, &ok),
            TALOS_RT_OK);
  EXPECT_EQ(cursor, 4u);
  EXPECT_EQ(ok, 1u);
  EXPECT_EQ(talos_rt_v1_string_scan_raw(
                input, 0, nullptr, 0, 4, UINT64_MAX, 0, 0, value.data(),
                sizeof(value), unknown.data(), sizeof(unknown), &cursor, &ok),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(ManagedValueTest, ConcatManyFusesIntoOneManagedAllocation) {
  talos_rt_string_v1 strings[4]{};
  ASSERT_EQ(talos_rt_v1_string_create(nullptr, "ab", 2, &strings[0]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_create(nullptr, "", 0, &strings[1]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_create(nullptr, "cdef", 4, &strings[2]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_create(nullptr, "ghij", 4, &strings[3]),
            TALOS_RT_OK);
  talos_rt_string_span_v1 spans[4] = {
      {strings[0]}, {strings[1]}, {strings[2]}, {strings[3]}};
  talos_rt_gc_statistics_v1 before{};
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &before), TALOS_RT_OK);
  talos_rt_string_v1 joined = 0;
  ASSERT_EQ(talos_rt_v1_string_concat_many(lane, spans, 4, &joined),
            TALOS_RT_OK);
  talos_rt_gc_statistics_v1 after{};
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &after), TALOS_RT_OK);
  EXPECT_EQ(after.allocated_objects, before.allocated_objects + 1);
  char scratch[8];
  const char *bytes = nullptr;
  uint64_t size = 0;
  ASSERT_EQ(talos_rt_v1_string_view(joined, scratch, &bytes, &size),
            TALOS_RT_OK);
  EXPECT_EQ(std::string(bytes, size), "abcdefghij");
}

TEST_F(ManagedValueTest, RepeatsAndConvertsPackedByteSequences) {
  const uint8_t packed[] = {'D', 'C', 'B', 'A'};
  const uint8_t unknown[] = {0, 0xff, 0, 0};
  talos_rt_string_v1 string = 0;
  ASSERT_EQ(talos_rt_v1_string_from_packed(lane, packed, unknown, 32, &string),
            TALOS_RT_OK);
  char scratch[8] = {};
  const char *bytes = nullptr;
  uint64_t size = 0;
  ASSERT_EQ(talos_rt_v1_string_view(string, scratch, &bytes, &size),
            TALOS_RT_OK);
  ASSERT_EQ(size, 3u);
  EXPECT_EQ(static_cast<uint8_t>(bytes[0]), 'A');
  EXPECT_EQ(static_cast<uint8_t>(bytes[1]), 'B');
  EXPECT_EQ(static_cast<uint8_t>(bytes[2]), 'D');

  talos_rt_string_v1 repeated = 0;
  ASSERT_EQ(talos_rt_v1_string_repeat(lane, string, 3, &repeated), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_view(repeated, scratch, &bytes, &size),
            TALOS_RT_OK);
  ASSERT_EQ(size, 9u);
  EXPECT_EQ(std::string(bytes, size), "ABDABDABD");

  uint8_t narrowed[3] = {0xff, 0xff, 0xff};
  uint8_t narrowedUnknown[3] = {0xff, 0xff, 0xff};
  ASSERT_EQ(
      talos_rt_v1_string_to_packed(repeated, narrowed, narrowedUnknown, 20),
      TALOS_RT_OK);
  EXPECT_EQ(narrowed[0], 'D');
  EXPECT_EQ(narrowed[1], 'B');
  EXPECT_EQ(narrowed[2], 1u);
  EXPECT_EQ(narrowedUnknown[0], 0u);
  EXPECT_EQ(narrowedUnknown[1], 0u);
  EXPECT_EQ(narrowedUnknown[2], 0u);

  const uint8_t sparsePacked[] = {0, 'A', 0, 'B'};
  talos_rt_string_v1 sparse = 0;
  ASSERT_EQ(
      talos_rt_v1_string_from_packed(lane, sparsePacked, nullptr, 32, &sparse),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_view(sparse, scratch, &bytes, &size),
            TALOS_RT_OK);
  EXPECT_EQ(std::string(bytes, size), "BA");

  const uint32_t zero = 0;
  talos_rt_string_v1 convertedEmpty = UINT64_MAX;
  ASSERT_EQ(
      talos_rt_v1_string_from_packed(lane, &zero, nullptr, 32, &convertedEmpty),
      TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_string_length(convertedEmpty), 0u);

  talos_rt_string_v1 empty = UINT64_MAX;
  EXPECT_EQ(talos_rt_v1_string_repeat(lane, string, 0, &empty), TALOS_RT_OK);
  EXPECT_EQ(empty, 0u);
  EXPECT_EQ(talos_rt_v1_string_repeat(lane, string, UINT64_MAX, &empty),
            TALOS_RT_OUT_OF_RESOURCES);
}

TEST_F(ManagedValueTest, ParsesAndFormatsStringNumbers) {
  talos_rt_string_v1 input = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "1_23tail", 8, &input),
            TALOS_RT_OK);
  uint64_t integer = 0;
  ASSERT_EQ(talos_rt_v1_string_parse_integer(input, 10, &integer), TALOS_RT_OK);
  EXPECT_EQ(integer, 123u);

  // IEEE 1800-2023 6.16.9: the scan accepts neither a sign nor leading white
  // space, so both stop before the first digit and return zero.
  for (std::string_view text : {"-1", "+1", " 1"}) {
    ASSERT_EQ(talos_rt_v1_string_create(lane, text.data(), text.size(), &input),
              TALOS_RT_OK);
    integer = UINT64_MAX;
    ASSERT_EQ(talos_rt_v1_string_parse_integer(input, 10, &integer),
              TALOS_RT_OK);
    EXPECT_EQ(integer, 0u) << text;
  }

  ASSERT_EQ(talos_rt_v1_string_create(nullptr, "f_f", 3, &input), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_parse_integer(input, 16, &integer), TALOS_RT_OK);
  EXPECT_EQ(integer, 255u);

  // IEEE 1800-2023 6.16.10: atoreal converts the longest prefix that is a
  // 5.7.2 real constant, which has a digit on each side of a decimal point, a
  // complete exponent, and no sign or leading white space.
  for (auto [text, expected] :
       std::initializer_list<std::pair<std::string_view, double>>{
           {"3.2_5junk", 3.25},
           {"236.123_763_e-12", 236.123763e-12},
           {"23E10", 23e10},
           {"1e1_0", 1e10},
           {"12", 12.0},
           {"9.", 9.0},
           {"4.E3", 4.0},
           {"1.5e", 1.5},
           {"1.5e+x", 1.5},
           {".5", 0.0},
           {" 3.25", 0.0},
           {"-1.5", 0.0},
           {"_1", 0.0},
           {"inf", 0.0},
           {"1e999", std::numeric_limits<double>::infinity()},
           {"1e-999", 0.0},
           {"0.0000000000000000000000000000000000000000000000000000000000000"
            "00000000000000000000000000000000000000000000000000000000000000"
            "00000000000000000000000000000000000000000000000000000000000000"
            "00000000000000000000000000000000000000000000000000000000000000"
            "00000000000000000000000000000000000000000000000000000000000000"
            "0000000000000000000000000000000000000000000000000000000000001",
            0.0}}) {
    ASSERT_EQ(talos_rt_v1_string_create(lane, text.data(), text.size(), &input),
              TALOS_RT_OK);
    double real = -1.0;
    ASSERT_EQ(talos_rt_v1_string_parse_real_constant(input, &real),
              TALOS_RT_OK);
    EXPECT_DOUBLE_EQ(real, expected) << text;
  }
  // A $sscanf floating-point field is not limited to real-constant syntax.
  for (auto [text, expected] :
       std::initializer_list<std::pair<std::string_view, double>>{
           {" 3.2_5junk", 3.25}, {"-1.5", -1.5}, {".5", 0.5}}) {
    ASSERT_EQ(talos_rt_v1_string_create(lane, text.data(), text.size(), &input),
              TALOS_RT_OK);
    double real = 0.0;
    ASSERT_EQ(talos_rt_v1_string_parse_real(input, &real), TALOS_RT_OK);
    EXPECT_DOUBLE_EQ(real, expected) << text;
  }

  auto expectString = [&](talos_rt_string_v1 string,
                          std::string_view expected) {
    char scratch[8] = {};
    const char *bytes = nullptr;
    uint64_t size = 0;
    ASSERT_EQ(talos_rt_v1_string_view(string, scratch, &bytes, &size),
              TALOS_RT_OK);
    EXPECT_EQ(std::string_view(bytes, size), expected);
  };
  talos_rt_string_v1 output = 0;
  ASSERT_EQ(talos_rt_v1_string_format_integer(
                lane, static_cast<uint64_t>(int64_t{-42}), 10, 1, &output),
            TALOS_RT_OK);
  expectString(output, "-42");
  ASSERT_EQ(talos_rt_v1_string_format_integer(lane, 255, 16, 0, &output),
            TALOS_RT_OK);
  expectString(output, "ff");
  // IEEE 1800-2017 6.16.12 through 6.16.14 keep the signed `integer` of
  // 6.16.11 and change only the base, so a negative value stays signed in
  // hexadecimal, octal, and binary.
  ASSERT_EQ(talos_rt_v1_string_format_integer(
                lane, static_cast<uint64_t>(int64_t{-11}), 16, 1, &output),
            TALOS_RT_OK);
  expectString(output, "-b");
  ASSERT_EQ(talos_rt_v1_string_format_integer(
                lane, static_cast<uint64_t>(int64_t{-11}), 8, 1, &output),
            TALOS_RT_OK);
  expectString(output, "-13");
  ASSERT_EQ(talos_rt_v1_string_format_integer(
                lane, static_cast<uint64_t>(int64_t{-11}), 2, 1, &output),
            TALOS_RT_OK);
  expectString(output, "-1011");
  ASSERT_EQ(talos_rt_v1_string_format_real(lane, 3.25, &output), TALOS_RT_OK);
  expectString(output, "3.25");

  EXPECT_EQ(talos_rt_v1_string_parse_integer(input, 3, &integer),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_string_format_integer(lane, 0, 3, 0, &output),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(ManagedValueTest, FormatsManagedStringArguments) {
  talos_rt_string_v1 format = 0;
  talos_rt_string_v1 value = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "value=%s", 8, &format),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_create(lane, "managed!", 8, &value),
            TALOS_RT_OK);
  talos_rt_arg_v1 argument{TALOS_RT_ARG_MANAGED_STRING, 0, 0, &value, nullptr};
  talos_rt_format_env_v1 environment{};
  environment.time_multiplier = 1;
  talos_rt_buffer_v1 output{};
  char scratch[8] = {};
  const char *formatBytes = nullptr;
  uint64_t formatSize = 0;
  ASSERT_EQ(talos_rt_v1_string_view(format, scratch, &formatBytes, &formatSize),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_format(context, formatBytes, formatSize, &argument, 1,
                               &environment, &output),
            TALOS_RT_OK);
  EXPECT_EQ(
      std::string(reinterpret_cast<const char *>(output.data), output.size),
      "value=managed!");
  talos_rt_v1_buffer_release(&output);
}

// IEEE 1800-2023 21.2.1.6: a string in a structure prints as a string literal.
// A literal writes a carriage return as a number, for it has no escape of its
// own (Table 5-1).
TEST_F(ManagedValueTest, FormatsStringLiteralArguments) {
  constexpr std::string_view text = "a\"b\\c\n\t\r";
  talos_rt_string_v1 value = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, text.data(), text.size(), &value),
            TALOS_RT_OK);
  talos_rt_arg_v1 arguments[2] = {
      {TALOS_RT_ARG_MANAGED_STRING, TALOS_RT_ARG_STRING_LITERAL, 0, &value,
       nullptr},
      {TALOS_RT_ARG_MANAGED_STRING, 0, 0, &value, nullptr}};
  talos_rt_format_env_v1 environment{};
  environment.time_multiplier = 1;
  talos_rt_buffer_v1 output{};
  ASSERT_EQ(talos_rt_v1_format(context, "%p|%p", 5, arguments, 2, &environment,
                               &output),
            TALOS_RT_OK);
  EXPECT_EQ(
      std::string(reinterpret_cast<const char *>(output.data), output.size),
      R"("a\"b\\c\n\t\x0d"|)" + std::string(text));
  talos_rt_v1_buffer_release(&output);
}

// IEEE 1800-2023 21.2.1.1, 21.2.1.7, 21.3.3: the pattern of an unpacked
// aggregate is for %p, and an array of bytes also for %s. Every other
// conversion is a type mismatch, not a number made from the text.
TEST_F(ManagedValueTest, PrintsAggregatesOnlyWithTheirConversions) {
  constexpr std::string_view text = "'{'{a:7}}";
  talos_rt_string_v1 pattern = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, text.data(), text.size(), &pattern),
            TALOS_RT_OK);
  talos_rt_raw_aggregate_arg_v1 raw{pattern, pattern, pattern};
  talos_rt_object_v1 *empty = nullptr;
  talos_rt_object_v1 *bytes = nullptr;
  ASSERT_EQ(talos_rt_v1_container_create_typed(
                lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, 779,
                TALOS_RT_ELEMENT_BITS, TALOS_RT_ELEMENT_SIGNED, 1, 1, 8,
                nullptr, 0, 2, 0, &bytes),
            TALOS_RT_OK);
  const int8_t values[] = {'A', 'B'};
  for (int64_t index = 0; index != 2; ++index)
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, bytes, index, nullptr, &values[index], nullptr, 0, 0),
              TALOS_RT_OK);
  const struct {
    talos_rt_arg_v1 argument;
    const char *accepted;
  } cases[] = {{{TALOS_RT_ARG_MANAGED_STRING, TALOS_RT_ARG_PATTERN, 0, &pattern,
                 nullptr},
                "p"},
               {{TALOS_RT_ARG_RAW_AGGREGATE, 0, 0, &raw, nullptr}, "puz"},
               {{TALOS_RT_ARG_MANAGED_CONTAINER, TALOS_RT_ARG_SIGNED, 0, &bytes,
                 nullptr},
                "ps"},
               {{TALOS_RT_ARG_MANAGED_CONTAINER, TALOS_RT_ARG_PATTERN, 0,
                 &empty, nullptr},
                "p"},
               {{TALOS_RT_ARG_MANAGED_CONTAINER, TALOS_RT_ARG_SIGNED, 0, &bytes,
                 &pattern},
                "ps"}};
  talos_rt_format_env_v1 environment{};
  environment.time_multiplier = 1;
  for (const auto &test : cases)
    for (char specifier : std::string_view("pdhobcsveftuz")) {
      SCOPED_TRACE(specifier);
      const char format[] = {'%', specifier};
      talos_rt_buffer_v1 output{};
      EXPECT_EQ(talos_rt_v1_format(context, format, sizeof(format),
                                   &test.argument, 1, &environment, &output),
                std::strchr(test.accepted, specifier)
                    ? TALOS_RT_OK
                    : TALOS_RT_ARGUMENT_MISMATCH);
      talos_rt_v1_buffer_release(&output);
    }
  // %p prints the text beside a container of enum values.
  const talos_rt_arg_v1 named{TALOS_RT_ARG_MANAGED_CONTAINER, 0, 0, &bytes,
                              &pattern};
  talos_rt_buffer_v1 output{};
  ASSERT_EQ(
      talos_rt_v1_format(context, "%p", 2, &named, 1, &environment, &output),
      TALOS_RT_OK);
  EXPECT_EQ(std::string_view(reinterpret_cast<const char *>(output.data),
                             output.size),
            text);
  talos_rt_v1_buffer_release(&output);
}

TEST_F(ManagedValueTest, FormatsByteContainersAsStrings) {
  // IEEE 1800-2023 21.2.1.7: %s also takes an unpacked array of byte, in
  // index order. As in a string assigned from the array, NUL is dropped.
  talos_rt_object_v1 *bytes = nullptr;
  ASSERT_EQ(talos_rt_v1_container_create_typed(
                lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, 778,
                TALOS_RT_ELEMENT_BITS, TALOS_RT_ELEMENT_SIGNED, 1, 1, 8,
                nullptr, 0, 3, 0, &bytes),
            TALOS_RT_OK);
  const uint8_t text[] = {'h', 0, 'i'};
  for (int64_t index = 0; index != 3; ++index)
    ASSERT_EQ(
        talos_rt_v1_container_write_element(lane, bytes, index, nullptr, &text[index], nullptr, 0, 0),
        TALOS_RT_OK);
  talos_rt_arg_v1 argument{TALOS_RT_ARG_MANAGED_CONTAINER, 0, 0, &bytes,
                           nullptr};
  talos_rt_format_env_v1 environment{};
  environment.time_multiplier = 1;
  talos_rt_buffer_v1 output{};
  ASSERT_EQ(talos_rt_v1_format(context, "[%4s]", 5, &argument, 1, &environment,
                               &output),
            TALOS_RT_OK);
  EXPECT_EQ(
      std::string(reinterpret_cast<const char *>(output.data), output.size),
      "[  hi]");
  talos_rt_v1_buffer_release(&output);
  // It is text too where no conversion is given (21.2.1.1).
  testing::internal::CaptureStdout();
  EXPECT_EQ(talos_rt_v1_display(context, 1, 0, TALOS_RT_RADIX_HEX, &argument, 1,
                                &environment),
            TALOS_RT_OK);
  std::fflush(stdout);
  EXPECT_EQ(testing::internal::GetCapturedStdout(), "hi");

  // Wider elements are not characters.
  talos_rt_object_v1 *words = nullptr;
  ASSERT_EQ(talos_rt_v1_container_create_typed(
                lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, 779,
                TALOS_RT_ELEMENT_BITS, 0, sizeof(uint32_t), 1, 32, nullptr, 0,
                1, 0, &words),
            TALOS_RT_OK);
  argument.data = &words;
  EXPECT_EQ(
      talos_rt_v1_format(context, "%s", 2, &argument, 1, &environment, &output),
      TALOS_RT_ARGUMENT_MISMATCH);
  talos_rt_v1_buffer_release(&output);
}

TEST_F(ManagedValueTest, CreatesTypedContainersAndFormatsPatterns) {
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_container_create_typed(
                lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, 777,
                TALOS_RT_ELEMENT_BITS, TALOS_RT_ELEMENT_SIGNED,
                sizeof(uint32_t), 1, 32, nullptr, 0, 2, 0, &array),
            TALOS_RT_OK);
  uint32_t first = 3;
  uint32_t second = 1;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, nullptr, &first, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 1, nullptr, &second, nullptr, 0, 0),
            TALOS_RT_OK);

  talos_rt_arg_v1 argument{TALOS_RT_ARG_MANAGED_CONTAINER, 0, 0, &array,
                           nullptr};
  talos_rt_format_env_v1 environment{};
  environment.time_multiplier = 1;
  talos_rt_buffer_v1 output{};
  ASSERT_EQ(
      talos_rt_v1_format(context, "%p", 2, &argument, 1, &environment, &output),
      TALOS_RT_OK);
  EXPECT_EQ(
      std::string(reinterpret_cast<const char *>(output.data), output.size),
      // IEEE 1800-2017 21.2.1.7: an element that is a plain integral prints
      // "as they would unformatted", which 21.2.1 makes the default decimal
      // format of $display.
      "'{3, 1}");
  talos_rt_v1_buffer_release(&output);

  talos_rt_object_v1 *clone = nullptr;
  ASSERT_EQ(talos_rt_v1_container_clone(lane, array, &clone), TALOS_RT_OK);
  uint32_t replacement = 9;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, clone, 0, nullptr, &replacement, nullptr, 0, 0),
            TALOS_RT_OK);
  uint32_t observed = 0;
  ASSERT_EQ(talos_rt_v1_container_read(array, 0, &observed, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(observed, first);

  talos_rt_object_v1 *conflict = nullptr;
  EXPECT_EQ(talos_rt_v1_container_create_typed(
                lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, 777,
                TALOS_RT_ELEMENT_REAL, 0, sizeof(double), 1, 64, nullptr, 0, 1,
                0, &conflict),
            TALOS_RT_INVALID_DESIGN);
  talos_rt_object_v1 *negativeSize = nullptr;
  EXPECT_EQ(talos_rt_v1_container_create_typed(
                lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, 778,
                TALOS_RT_ELEMENT_BITS, 0, sizeof(uint32_t), 1, 32, nullptr, 0,
                UINT64_MAX, 0, &negativeSize),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(ManagedValueTest, AssignsAPrivateArrayWithoutAnotherCopy) {
  talos_rt_object_v1 *current = nullptr, *copy = nullptr, *result = nullptr;
  talos_rt_gc_root_v1 roots[2]{};
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &current),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[0], &current), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &copy),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[1], &copy), TALOS_RT_OK);
  uint64_t value = 3;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, copy, 0, &value, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_assign_owned(lane, copy, current, &result),
            TALOS_RT_OK);
  EXPECT_EQ(result, copy);
  current = result;
  ASSERT_EQ(talos_rt_v1_container_clone(lane, current, &copy), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_assign_owned(lane, copy, current, &result),
            TALOS_RT_OK);
  EXPECT_EQ(result, current);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[1]), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[0]), TALOS_RT_OK);
}

// IEEE 1800-2023 9.4.2: a variable that is assigned the value that it has does
// not change, so it keeps its array. The assignment outdates references to
// elements all the same (7.10.3).
TEST_F(ManagedValueTest, KeepsAnAssignedArrayOfTheSameValue) {
  talos_rt_object_v1 *queues[2] = {};
  talos_rt_gc_root_v1 roots[2]{};
  for (unsigned i = 0; i != 2; ++i) {
    ASSERT_EQ(
        talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &queues[i]),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &queues[i]),
              TALOS_RT_OK);
  }
  talos_rt_object_v1 *&current = queues[0];
  talos_rt_object_v1 *&assigned = queues[1];
  auto assign = [&] {
    talos_rt_object_v1 *result = nullptr;
    EXPECT_EQ(
        talos_rt_v1_container_clone_changed(lane, assigned, current, &result),
        TALOS_RT_OK);
    return result;
  };
  EXPECT_EQ(assign(), current);
  for (uint64_t value : {3, 4}) {
    ASSERT_EQ(talos_rt_v1_queue_push(lane, assigned, 0, &value, nullptr),
              TALOS_RT_OK);
    talos_rt_object_v1 *copy = assign();
    EXPECT_NE(copy, current);
    EXPECT_NE(copy, assigned);
    // The same value at another place of the ring buffer.
    ASSERT_EQ(talos_rt_v1_queue_push(lane, current, 1, &value, nullptr),
              TALOS_RT_OK);
  }
  EXPECT_NE(assign(), current);
  ASSERT_EQ(talos_rt_v1_container_swap(current, 0, 1), TALOS_RT_OK);
  EXPECT_EQ(assign(), current);

  talos_rt_object_v1 *path = nullptr;
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, current, 0, nullptr, 0, 0, nullptr, nullptr, 0, &path),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 pathRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &pathRoot, &path), TALOS_RT_OK);
  EXPECT_EQ(assign(), current);
  uint64_t value = 9, read = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, path, &value, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_read(current, 0, &read, nullptr),
            TALOS_RT_OK);
  EXPECT_NE(read, value);
  ASSERT_EQ(talos_rt_v1_reference_path_load(path, &read, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(read, value);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &pathRoot), TALOS_RT_OK);

  // An unallocated array has the value of an empty one.
  talos_rt_object_v1 *none = nullptr, *result = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &assigned),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_clone_changed(lane, assigned, none, &result),
            TALOS_RT_OK);
  EXPECT_EQ(result, nullptr);
  ASSERT_EQ(talos_rt_v1_container_clone_changed(lane, none, assigned, &result),
            TALOS_RT_OK);
  EXPECT_EQ(result, assigned);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[1]), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[0]), TALOS_RT_OK);
}

// The entries of associative arrays compare by index, whatever the order in
// which they were written and however many an array had before (IEEE 1800-2023
// 7.8, 9.4.2).
TEST_F(ManagedValueTest, KeepsAnAssignedAssociativeArrayOfTheSameEntries) {
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, UINT64_MAX), TALOS_RT_OK);
  auto check = [&](talos_rt_assoc_key_kind_v1 kind, uint64_t width,
                   auto makeKey) {
    talos_rt_object_v1 *current = nullptr, *assigned = nullptr;
    for (talos_rt_object_v1 **array : {&current, &assigned})
      ASSERT_EQ(
          talos_rt_v1_assoc_create(lane, &wordElement, kind, width, array),
          TALOS_RT_OK);
    auto write = [&](talos_rt_object_v1 *array, uint64_t index,
                     uint64_t value) {
      talos_rt_assoc_key_v1 key = makeKey(index);
      ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &key,
                                                    &value, nullptr, 0, 0),
                TALOS_RT_OK);
    };
    auto keeps = [&] {
      talos_rt_object_v1 *result = nullptr;
      EXPECT_EQ(
          talos_rt_v1_container_clone_changed(lane, assigned, current, &result),
          TALOS_RT_OK);
      return result == current;
    };
    EXPECT_TRUE(keeps());
    for (uint64_t index = 0; index != 20; ++index) {
      write(current, index, index);
      write(assigned, 19 - index, 19 - index);
    }
    EXPECT_TRUE(keeps());
    talos_rt_object_v1 *selfResult = nullptr;
    EXPECT_EQ(talos_rt_v1_container_clone_changed(lane, current, current,
                                                  &selfResult),
              TALOS_RT_OK);
    EXPECT_EQ(selfResult, current);
    write(assigned, 7, 8);
    EXPECT_FALSE(keeps());
    write(assigned, 7, 7);
    EXPECT_TRUE(keeps());
    write(current, 20, 0);
    EXPECT_FALSE(keeps());
    write(assigned, 21, 0);
    EXPECT_FALSE(keeps());
  };
  check(TALOS_RT_ASSOC_KEY_UNSIGNED, 32, [](uint64_t index) {
    talos_rt_assoc_key_v1 key{};
    key.kind = TALOS_RT_ASSOC_KEY_UNSIGNED;
    key.width = 32;
    key.value = index;
    return key;
  });
  std::array<uint64_t, 2> wide{};
  check(TALOS_RT_ASSOC_KEY_UNSIGNED, 100, [&](uint64_t index) {
    wide = {1, index};
    talos_rt_assoc_key_v1 key{};
    key.kind = TALOS_RT_ASSOC_KEY_UNSIGNED;
    key.width = 100;
    key.value_data = wide.data();
    return key;
  });
  check(TALOS_RT_ASSOC_KEY_STRING, 0, [&](uint64_t index) {
    // Longer than an inline string: equal keys are different objects.
    std::string text = "a long index " + std::to_string(index);
    talos_rt_assoc_key_v1 key{};
    key.kind = TALOS_RT_ASSOC_KEY_STRING;
    EXPECT_EQ(
        talos_rt_v1_string_create(lane, text.data(), text.size(), &key.string),
        TALOS_RT_OK);
    return key;
  });
}

// A copy changes the array only when its bits change (6.12, 9.4.2).
TEST_F(ManagedValueTest, RealAssignedArrayKeepsIdenticalBits) {
  const talos_rt_element_type_v1 realElem{
      TALOS_RT_VERSION, TALOS_RT_ELEMENT_REAL, 9801, 0,       0,
      sizeof(double),   alignof(double),       64,   nullptr, nullptr};
  const talos_rt_element_type_v1 shortRealElem{
      TALOS_RT_VERSION, TALOS_RT_ELEMENT_REAL, 9802, 0,       0,
      sizeof(float),    alignof(float),        32,   nullptr, nullptr};

  auto checkQueue = [&](const talos_rt_element_type_v1 *elem,
                        const void *finiteA, const void *negZero,
                        const void *posZero, const void *nanVal) {
    talos_rt_object_v1 *queues[2] = {};
    talos_rt_gc_root_v1 roots[2]{};
    for (unsigned i = 0; i != 2; ++i) {
      ASSERT_EQ(talos_rt_v1_container_create_typed(
                    lane, TALOS_RT_CONTAINER_QUEUE, elem->type_id, elem->kind,
                    elem->flags, elem->value_size, elem->alignment,
                    elem->bit_width, nullptr, 0, 0, UINT64_MAX, &queues[i]),
                TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &queues[i]),
                TALOS_RT_OK);
    }
    auto assign = [&](talos_rt_object_v1 *src, talos_rt_object_v1 *cur) {
      talos_rt_object_v1 *result = nullptr;
      EXPECT_EQ(talos_rt_v1_container_clone_changed(lane, src, cur, &result),
                TALOS_RT_OK);
      return result;
    };
    ASSERT_EQ(talos_rt_v1_queue_push(lane, queues[0], 0, finiteA, nullptr),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_queue_push(lane, queues[1], 0, finiteA, nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(assign(queues[1], queues[0]), queues[0]);
    EXPECT_EQ(assign(queues[0], queues[0]), queues[0]);

    ASSERT_EQ(talos_rt_v1_container_write_element(lane, queues[0], 0, nullptr,
                                                  posZero, nullptr, 0, 0),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, queues[1], 0, nullptr,
                                                  negZero, nullptr, 0, 0),
              TALOS_RT_OK);
    EXPECT_NE(assign(queues[1], queues[0]), queues[0]);
    EXPECT_EQ(assign(queues[1], queues[1]), queues[1]);

    ASSERT_EQ(talos_rt_v1_container_write_element(lane, queues[0], 0, nullptr,
                                                  nanVal, nullptr, 0, 0),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, queues[1], 0, nullptr,
                                                  nanVal, nullptr, 0, 0),
              TALOS_RT_OK);
    EXPECT_EQ(assign(queues[1], queues[0]), queues[0]);
    EXPECT_EQ(assign(queues[0], queues[0]), queues[0]);

    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[1]), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[0]), TALOS_RT_OK);
  };

  double dFinite = 1.0, dPosZero = 0.0, dNegZero = -0.0, dNan = 0.0;
  uint64_t dNanBits = UINT64_C(0x7ff8000000000001);
  std::memcpy(&dNan, &dNanBits, sizeof(dNan));
  checkQueue(&realElem, &dFinite, &dNegZero, &dPosZero, &dNan);

  float fFinite = 1.0f, fPosZero = 0.0f, fNegZero = -0.0f, fNan = 0.0f;
  uint32_t fNanBits = UINT32_C(0x7fc00001);
  std::memcpy(&fNan, &fNanBits, sizeof(fNan));
  checkQueue(&shortRealElem, &fFinite, &fNegZero, &fPosZero, &fNan);
}

TEST_F(ManagedValueTest, CreatesEventsAtBitOffsetsOfAValue) {
  // A logic [3:0] member takes bits 0..3, so the first event starts at bit 4;
  // the other two are byte aligned. Bits outside the events keep their value.
  std::array<uint8_t, 26> value;
  value.fill(0xa5);
  const uint64_t offsets[] = {4, 72, 136};
  ASSERT_EQ(
      talos_rt_v1_scheduler_events_create_at(context, value.data(), offsets, 3),
      TALOS_RT_OK);
  auto bitAt = [&](uint64_t bit) { return (value[bit / 8] >> (bit % 8)) & 1; };
  auto eventAt = [&](uint64_t offset) {
    uint64_t event = 0;
    for (unsigned bit = 0; bit != 64; ++bit)
      event |= static_cast<uint64_t>(bitAt(offset + bit)) << bit;
    return event;
  };
  std::set<uint64_t> events;
  for (uint64_t offset : offsets) {
    EXPECT_NE(eventAt(offset), UINT64_MAX);
    events.insert(eventAt(offset));
  }
  EXPECT_EQ(events.size(), 3u);
  for (uint64_t bit : {0, 1, 2, 3, 68, 69, 70, 71, 200, 207})
    EXPECT_EQ(bitAt(bit), (0xa5u >> (bit % 8)) & 1) << bit;
  EXPECT_EQ(
      talos_rt_v1_scheduler_events_create_at(context, nullptr, nullptr, 0),
      TALOS_RT_OK);
  EXPECT_EQ(
      talos_rt_v1_scheduler_events_create_at(nullptr, value.data(), offsets, 3),
      TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(
      talos_rt_v1_scheduler_events_create_at(context, value.data(), nullptr, 1),
      TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(ManagedValueTest, ReusesInternedTracedElementTypes) {
  // A traced element type is interned once per context. Later matching
  // requests, associative ones and clones share that descriptor; a request
  // that differs in its trace is still a conflict.
  auto created = [&](uint64_t typeID, uint32_t kind, uint64_t size,
                     const talos_rt_element_trace_slot_v1 *slots,
                     uint64_t slotCount, talos_rt_object_v1 **out) {
    // Handles have no bit width; an aggregate's is its size.
    uint64_t bits = kind == TALOS_RT_ELEMENT_AGGREGATE ? size * 8 : 0;
    return talos_rt_v1_container_create_typed(lane, TALOS_RT_CONTAINER_QUEUE,
                                              typeID, kind, 0, size, 8, bits,
                                              slots, slotCount, 0, 0, out);
  };
  talos_rt_object_v1 *handles = nullptr;
  ASSERT_EQ(
      created(790, TALOS_RT_ELEMENT_CLASS_HANDLE, 8, nullptr, 0, &handles),
      TALOS_RT_OK);
  const talos_rt_element_type_v1 *handleType =
      talos_rt_managed_element_type_lookup(context, 790);
  ASSERT_NE(handleType, nullptr);
  ASSERT_NE(handleType->trace, nullptr);
  size_t interned = context->managedOwnedElementTypes.size();
  talos_rt_object_v1 *again = nullptr;
  ASSERT_EQ(created(790, TALOS_RT_ELEMENT_CLASS_HANDLE, 8, nullptr, 0, &again),
            TALOS_RT_OK);
  talos_rt_object_v1 *keyed = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create_typed(
                lane, 790, TALOS_RT_ELEMENT_CLASS_HANDLE, 0, 8, 8, 0, nullptr,
                0, TALOS_RT_ASSOC_KEY_STRING, 0, &keyed),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 keyedRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &keyedRoot, &keyed), TALOS_RT_OK);
  talos_rt_object_v1 *clone = nullptr;
  ASSERT_EQ(talos_rt_v1_container_clone(lane, keyed, &clone), TALOS_RT_OK);
  EXPECT_NE(clone, nullptr);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &keyedRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_managed_element_type_lookup(context, 790), handleType);
  EXPECT_EQ(context->managedOwnedElementTypes.size(), interned);

  const talos_rt_element_trace_slot_v1 slots[] = {
      {0, TALOS_RT_MANAGED_SLOT_CLASS, 0},
      {8, TALOS_RT_MANAGED_SLOT_STRING, 0},
  };
  talos_rt_object_v1 *aggregates = nullptr;
  ASSERT_EQ(created(791, TALOS_RT_ELEMENT_AGGREGATE, 16, slots, 2, &aggregates),
            TALOS_RT_OK);
  const talos_rt_element_type_v1 *aggregateType =
      talos_rt_managed_element_type_lookup(context, 791);
  ASSERT_NE(aggregateType, nullptr);
  ASSERT_EQ(created(791, TALOS_RT_ELEMENT_AGGREGATE, 16, slots, 2, &aggregates),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_managed_element_type_lookup(context, 791), aggregateType);
  EXPECT_EQ(context->managedOwnedElementTypes.size(), interned + 1);

  const talos_rt_element_trace_slot_v1 swapped[] = {
      {0, TALOS_RT_MANAGED_SLOT_STRING, 0},
      {8, TALOS_RT_MANAGED_SLOT_CLASS, 0},
  };
  talos_rt_object_v1 *conflict = nullptr;
  EXPECT_EQ(created(791, TALOS_RT_ELEMENT_AGGREGATE, 16, swapped, 2, &conflict),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(created(791, TALOS_RT_ELEMENT_AGGREGATE, 16, slots, 1, &conflict),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(created(790, TALOS_RT_ELEMENT_STRING, 8, nullptr, 0, &conflict),
            TALOS_RT_INVALID_DESIGN);

  // A mailbox handle keeps its builtin trace slot; a plain container handle
  // of the same type is a different type, either way round.
  const talos_rt_element_trace_slot_v1 mailbox{0, TALOS_RT_MANAGED_SLOT_MAILBOX,
                                               0};
  talos_rt_object_v1 *mailboxes = nullptr;
  ASSERT_EQ(created(792, TALOS_RT_ELEMENT_CONTAINER_HANDLE, 8, &mailbox, 1,
                    &mailboxes),
            TALOS_RT_OK);
  const talos_rt_element_type_v1 *mailboxType =
      talos_rt_managed_element_type_lookup(context, 792);
  ASSERT_NE(mailboxType, nullptr);
  ASSERT_EQ(created(792, TALOS_RT_ELEMENT_CONTAINER_HANDLE, 8, &mailbox, 1,
                    &mailboxes),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_managed_element_type_lookup(context, 792), mailboxType);
  EXPECT_EQ(
      created(792, TALOS_RT_ELEMENT_CONTAINER_HANDLE, 8, nullptr, 0, &conflict),
      TALOS_RT_INVALID_DESIGN);
  talos_rt_object_v1 *containers = nullptr;
  ASSERT_EQ(created(793, TALOS_RT_ELEMENT_CONTAINER_HANDLE, 8, nullptr, 0,
                    &containers),
            TALOS_RT_OK);
  EXPECT_EQ(created(793, TALOS_RT_ELEMENT_CONTAINER_HANDLE, 8, &mailbox, 1,
                    &conflict),
            TALOS_RT_INVALID_DESIGN);
}

TEST_F(ManagedValueTest, CreatesElementsFromDeclaredDefaults) {
  // IEEE 1800-2023 7.2.2: struct member defaults make an element's default
  // differ from Table 6-7. Value plane {7, 0xa}, then a known unknown plane.
  const uint8_t image[] = {7, 0xa, 0, 0};
  ASSERT_EQ(talos_rt_v1_element_type_define_default(context, 779, image,
                                                    sizeof(image), nullptr, 0),
            TALOS_RT_OK);
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_container_create_typed(
                lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, 779,
                TALOS_RT_ELEMENT_AGGREGATE, TALOS_RT_ELEMENT_FOUR_STATE, 2, 1,
                16, nullptr, 0, 2, 0, &array),
            TALOS_RT_OK);
  std::array<uint8_t, 2> value{}, unknown{0xff, 0xff};
  ASSERT_EQ(talos_rt_v1_container_read(array, 1, value.data(), unknown.data()),
            TALOS_RT_OK);
  EXPECT_EQ(value, (std::array<uint8_t, 2>{7, 0xa}));
  EXPECT_EQ(unknown, (std::array<uint8_t, 2>{0, 0}));

  // A conflicting default, or one declared after its type is in use, could
  // not apply to elements that already exist.
  const uint8_t other[] = {1, 0, 0, 0};
  EXPECT_EQ(talos_rt_v1_element_type_define_default(context, 779, other,
                                                    sizeof(other), nullptr, 0),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(talos_rt_v1_element_type_define_default(context, 779, image,
                                                    sizeof(image), nullptr, 0),
            TALOS_RT_INVALID_DESIGN);
}

TEST_F(ManagedValueTest, StoresStringDefaults) {
  // IEEE 1800-2023 7.2.2: string member defaults. The table holds "a long
  // default" (14 bytes) and "ab", placed at bits 0, 68 and 136.
  const uint64_t table[] = {2,
                            14,
                            0x6420676e6f6c2061ull,
                            0x746c75616665ull,
                            2,
                            0x6261ull,
                            3,
                            0,
                            0,
                            68,
                            1,
                            136,
                            0};
  auto view = [](talos_rt_string_v1 string) {
    char scratch[8];
    const char *bytes = nullptr;
    uint64_t size = 0;
    EXPECT_EQ(talos_rt_v1_string_view(string, scratch, &bytes, &size),
              TALOS_RT_OK);
    return std::string(bytes, size);
  };
  auto wordAt = [](const uint8_t *value, uint64_t offset) {
    uint64_t word = 0;
    for (unsigned bit = 0; bit != 64; ++bit)
      word |= uint64_t{(value[(offset + bit) / 8] >> ((offset + bit) % 8)) & 1u}
              << bit;
    return word;
  };
  // The bits around an unaligned string keep their values.
  std::array<uint8_t, 26> value;
  value.fill(0xff);
  ASSERT_EQ(talos_rt_v1_strings_create_at(lane, value.data(), value.size(),
                                          table, std::size(table)),
            TALOS_RT_OK);
  EXPECT_EQ(wordAt(value.data(), 0), wordAt(value.data(), 136));
  EXPECT_EQ(view(wordAt(value.data(), 0)), "a long default");
  EXPECT_EQ(view(wordAt(value.data(), 68)), "ab");
  EXPECT_EQ(value[8] & 0x0f, 0x0f);
  EXPECT_EQ(value[16] & 0xf0, 0xf0);
  EXPECT_EQ(value[25], 0xff);

  // A table that does not match its own counts, or that places a string
  // outside the value, is rejected.
  const uint64_t emptyLiteral[] = {1, 0, 1, 0, 0};
  const uint64_t shortLiteral[] = {1, 14, 0};
  const uint64_t badIndex[] = {1, 2, 0x6261ull, 1, 0, 1};
  const uint64_t trailing[] = {1, 2, 0x6261ull, 1, 0, 0, 7};
  for (const auto &bad :
       {std::vector<uint64_t>(std::begin(emptyLiteral), std::end(emptyLiteral)),
        std::vector<uint64_t>(std::begin(shortLiteral), std::end(shortLiteral)),
        std::vector<uint64_t>(std::begin(badIndex), std::end(badIndex)),
        std::vector<uint64_t>(std::begin(trailing), std::end(trailing))})
    EXPECT_EQ(talos_rt_v1_strings_create_at(lane, value.data(), value.size(),
                                            bad.data(), bad.size()),
              TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_strings_create_at(lane, value.data(), 22, table,
                                          std::size(table)),
            TALOS_RT_INVALID_ARGUMENT);

  // An element default holds the strings for as long as the context lives,
  // through collections, and every element created from it shares them. A
  // type without a declared default has nothing to store them into.
  EXPECT_EQ(talos_rt_v1_element_type_define_string_defaults(context, 782, table,
                                                            std::size(table)),
            TALOS_RT_INVALID_DESIGN);
  const std::array<uint8_t, 26> image{};
  ASSERT_EQ(talos_rt_v1_element_type_define_default(context, 782, image.data(),
                                                    image.size(), nullptr, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_element_type_define_string_defaults(context, 782, table,
                                                            std::size(table)),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(
      talos_rt_v1_container_create_typed(lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY,
                                         782, TALOS_RT_ELEMENT_AGGREGATE, 0, 26,
                                         1, 208, nullptr, 0, 2, 0, &array),
      TALOS_RT_OK);
  std::array<uint8_t, 26> element{};
  ASSERT_EQ(talos_rt_v1_container_read(array, 1, element.data(), nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(view(wordAt(element.data(), 0)), "a long default");
  EXPECT_EQ(view(wordAt(element.data(), 68)), "ab");
  EXPECT_EQ(view(wordAt(element.data(), 136)), "a long default");
}

TEST_F(ManagedValueTest, ElementsCreatedThroughReferencesHaveNewEvents) {
  // struct { int k; event e; }: k in bits 0..31, e in bits 32..95. The
  // default holds a null event.
  std::array<uint8_t, 12> image;
  image.fill(0xff);
  std::fill_n(image.begin(), 4, uint8_t{0});
  const uint64_t events[] = {32}, unordered[] = {32, 32}, outside[] = {33};
  EXPECT_EQ(talos_rt_v1_element_type_define_default(context, 780, image.data(),
                                                    image.size(), unordered, 2),
            TALOS_RT_INVALID_ARGUMENT);
  ASSERT_EQ(talos_rt_v1_element_type_define_default(context, 780, image.data(),
                                                    image.size(), events, 1),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_element_type_define_default(context, 781, image.data(),
                                                    image.size(), outside, 1),
            TALOS_RT_OK);
  talos_rt_object_v1 *array = nullptr;
  EXPECT_EQ(talos_rt_v1_assoc_create_typed(
                lane, 781, TALOS_RT_ELEMENT_AGGREGATE, 0, 12, 1, 96, nullptr, 0,
                TALOS_RT_ASSOC_KEY_UNSIGNED, 32, &array),
            TALOS_RT_INVALID_DESIGN);
  ASSERT_EQ(talos_rt_v1_assoc_create_typed(
                lane, 780, TALOS_RT_ELEMENT_AGGREGATE, 0, 12, 1, 96, nullptr, 0,
                TALOS_RT_ASSOC_KEY_UNSIGNED, 32, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 arrayRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  auto eventAfterWrite = [&](uint64_t index) {
    talos_rt_assoc_key_v1 key{};
    key.kind = TALOS_RT_ASSOC_KEY_UNSIGNED;
    key.width = 32;
    key.value = index;
    talos_rt_object_v1 *entry = nullptr, *member = nullptr;
    EXPECT_EQ(talos_rt_v1_reference_path_assoc_create(lane, array, &key,
                                                      nullptr, 0, 0, nullptr,
                                                      nullptr, 0, &entry),
              TALOS_RT_OK);
    talos_rt_gc_root_v1 entryRoot{}, memberRoot{};
    EXPECT_EQ(talos_rt_v1_gc_root_push(lane, &entryRoot, &entry), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_reference_path_aggregate_element_create(
                  lane, entry, 0, 2, nullptr, nullptr, 0, 0, 0, 0, 32, 96, 12,
                  0, 9302, TALOS_RT_ELEMENT_BITS, 0, 4, 1, 32, nullptr, 0,
                  &member),
              TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_gc_root_push(lane, &memberRoot, &member),
              TALOS_RT_OK);
    uint32_t k = 5;
    EXPECT_EQ(talos_rt_v1_reference_path_store(lane, member, &k, nullptr),
              TALOS_RT_OK);
    std::array<uint8_t, 12> value{};
    uint32_t present = 0;
    EXPECT_EQ(
        talos_rt_v1_assoc_read(array, &key, value.data(), nullptr, &present),
        TALOS_RT_OK);
    EXPECT_EQ(present, 1u);
    uint32_t stored = 0;
    std::memcpy(&stored, value.data(), sizeof(stored));
    EXPECT_EQ(stored, k);
    uint64_t event = 0;
    std::memcpy(&event, value.data() + 4, sizeof(event));
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &memberRoot), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &entryRoot), TALOS_RT_OK);
    return event;
  };
  uint64_t first = eventAfterWrite(1), second = eventAfterWrite(2);
  EXPECT_NE(first, UINT64_MAX);
  EXPECT_NE(second, UINT64_MAX);
  EXPECT_NE(first, second);

  // A user-specified default supplies the events of a new entry, null ones
  // included.
  EXPECT_EQ(talos_rt_v1_assoc_has_default(nullptr), 0u);
  EXPECT_EQ(talos_rt_v1_assoc_has_default(array), 0u);
  ASSERT_EQ(talos_rt_v1_assoc_set_default(lane, array, image.data(), nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_assoc_has_default(array), 1u);
  EXPECT_EQ(eventAfterWrite(3), UINT64_MAX);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, FormatsFixedArrayElementsAsNestedPatterns) {
  constexpr std::array<uint64_t, 8> words{
      TALOS_RT_CONTAINER_PATTERN_PLAN_VERSION,
      1,
      TALOS_RT_ELEMENT_BITS,
      0,
      sizeof(uint32_t),
      32,
      2,
      sizeof(uint32_t),
  };
  auto writeWord = [](uint8_t *bytes, size_t index, uint64_t word) {
    for (size_t byte = 0; byte != sizeof(word); ++byte)
      bytes[index * sizeof(word) + byte] =
          static_cast<uint8_t>(word >> (byte * 8));
  };
  // Offset the plan by one byte to exercise the byte-oriented ABI's explicit
  // support for metadata globals that do not have native integer alignment.
  std::array<uint8_t, sizeof(words) + 1> patternStorage{};
  uint8_t *pattern = patternStorage.data() + 1;
  for (size_t index = 0; index != words.size(); ++index)
    writeWord(pattern, index, words[index]);
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_container_create_typed_pattern(
                lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, 779,
                TALOS_RT_ELEMENT_AGGREGATE, 0, 2 * sizeof(uint32_t), 1, 64,
                nullptr, 0, pattern, sizeof(words), 1, 0, &array),
            TALOS_RT_OK);
  std::array<uint32_t, 2> value{1, 2};
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, nullptr, value.data(), nullptr, 0, 0),
            TALOS_RT_OK);

  talos_rt_arg_v1 argument{TALOS_RT_ARG_MANAGED_CONTAINER, 0, 0, &array,
                           nullptr};
  talos_rt_format_env_v1 environment{};
  environment.time_multiplier = 1;
  talos_rt_buffer_v1 output{};
  ASSERT_EQ(
      talos_rt_v1_format(context, "%p", 2, &argument, 1, &environment, &output),
      TALOS_RT_OK);
  EXPECT_EQ(
      std::string(reinterpret_cast<const char *>(output.data), output.size),
      "'{'{1, 2}}");
  talos_rt_v1_buffer_release(&output);

  std::array<uint8_t, sizeof(words) + 1> invalidStorage = patternStorage;
  uint8_t *invalid = invalidStorage.data() + 1;
  writeWord(invalid, 7, 1);
  talos_rt_object_v1 *rejected = nullptr;
  EXPECT_EQ(talos_rt_v1_container_create_typed_pattern(
                lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, 780,
                TALOS_RT_ELEMENT_AGGREGATE, 0, 2 * sizeof(uint32_t), 1, 64,
                nullptr, 0, invalid, sizeof(words), 1, 0, &rejected),
            TALOS_RT_INVALID_ARGUMENT);
}

// IEEE 1800-2023 21.2.1.6: the elements of a container that are fixed arrays
// print value by value, whatever the values are, and strings are string
// literals. That holds for associative arrays and their element keys too.
TEST_F(ManagedValueTest, FormatsFixedArrayLeavesOfEveryKind) {
  auto plan = [](uint64_t kind, uint64_t size, uint64_t width) {
    std::vector<uint64_t> words{TALOS_RT_CONTAINER_PATTERN_PLAN_VERSION,
                                1,
                                kind,
                                0,
                                size,
                                width,
                                2,
                                size};
    std::vector<uint8_t> bytes;
    for (uint64_t word : words)
      for (unsigned byte = 0; byte != sizeof(word); ++byte)
        bytes.push_back(static_cast<uint8_t>(word >> (byte * 8)));
    return bytes;
  };
  auto text = [&](talos_rt_object_v1 *container) {
    talos_rt_arg_v1 argument{TALOS_RT_ARG_MANAGED_CONTAINER, 0, 0, &container,
                             nullptr};
    talos_rt_format_env_v1 environment{};
    environment.time_multiplier = 1;
    talos_rt_buffer_v1 output{};
    EXPECT_EQ(talos_rt_v1_format(context, "%p", 2, &argument, 1, &environment,
                                 &output),
              TALOS_RT_OK);
    std::string result(reinterpret_cast<const char *>(output.data),
                       output.size);
    talos_rt_v1_buffer_release(&output);
    return result;
  };
  auto printed = [&](uint64_t typeID, uint32_t kind, uint64_t width,
                     uint32_t slotKind, std::array<uint64_t, 2> value) {
    std::vector<uint8_t> pattern = plan(kind, 8, width);
    const talos_rt_element_trace_slot_v1 slots[] = {{0, slotKind, 0},
                                                    {8, slotKind, 0}};
    talos_rt_object_v1 *array = nullptr;
    EXPECT_EQ(talos_rt_v1_container_create_typed_pattern(
                  lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, typeID,
                  TALOS_RT_ELEMENT_AGGREGATE, 0, 16, 8, 128,
                  slotKind ? slots : nullptr, slotKind ? 2 : 0, pattern.data(),
                  pattern.size(), 1, 0, &array),
              TALOS_RT_OK);
    if (!array)
      return std::string();
    EXPECT_EQ(talos_rt_v1_container_write_element(lane, array, 0, nullptr, value.data(), nullptr, 0, 0),
              TALOS_RT_OK);
    return text(array);
  };
  talos_rt_string_v1 quoted = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "a\"b", 3, &quoted), TALOS_RT_OK);
  EXPECT_EQ(printed(1801, TALOS_RT_ELEMENT_STRING, 0,
                    TALOS_RT_MANAGED_SLOT_STRING, {quoted, 0}),
            "'{'{\"a\\\"b\", \"\"}}");
  std::array<uint64_t, 2> reals{};
  // All digits of the default %f count, or close values look the same.
  const double numbers[] = {1234567.0, -1234568.5};
  std::memcpy(reals.data(), numbers, sizeof(numbers));
  EXPECT_EQ(printed(1802, TALOS_RT_ELEMENT_REAL, 64, 0, reals),
            "'{'{1234567.000000, -1234568.500000}}");
  EXPECT_EQ(printed(1803, TALOS_RT_ELEMENT_CLASS_HANDLE, 0,
                    TALOS_RT_MANAGED_SLOT_CLASS, {0, 0}),
            "'{'{null, null}}");
  EXPECT_EQ(printed(1804, TALOS_RT_ELEMENT_CONTAINER_HANDLE, 0,
                    TALOS_RT_MANAGED_SLOT_CONTAINER, {0, 0}),
            "'{'{'{}, '{}}}");
  EXPECT_EQ(printed(1805, TALOS_RT_ELEMENT_EVENT, 0, 0, {UINT64_MAX, 3}),
            "'{'{null, <event:3>}}");

  talos_rt_object_v1 *keyed = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create_typed(
                lane, 1806, TALOS_RT_ELEMENT_AGGREGATE, 0, 8, 1, 64, nullptr, 0,
                TALOS_RT_ASSOC_KEY_UNSIGNED, 32, &keyed),
            TALOS_RT_OK);
  std::vector<uint8_t> pattern = plan(TALOS_RT_ELEMENT_BITS, 4, 32);
  EXPECT_EQ(talos_rt_v1_element_type_attach_pattern(lane, 1807, pattern.data(),
                                                    pattern.size()),
            TALOS_RT_INVALID_DESIGN);
  std::vector<uint8_t> wide = plan(TALOS_RT_ELEMENT_BITS, 8, 64);
  EXPECT_EQ(talos_rt_v1_element_type_attach_pattern(lane, 1806, wide.data(),
                                                    wide.size()),
            TALOS_RT_INVALID_ARGUMENT);
  for (unsigned repeat = 0; repeat != 2; ++repeat)
    EXPECT_EQ(talos_rt_v1_element_type_attach_pattern(
                  lane, 1806, pattern.data(), pattern.size()),
              TALOS_RT_OK);
  talos_rt_assoc_key_v1 key{};
  key.kind = TALOS_RT_ASSOC_KEY_UNSIGNED;
  key.width = 32;
  key.value = 7;
  const uint32_t value[] = {3, 4};
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, keyed, 0, &key, value, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(text(keyed), "'{7:'{3, 4}}");
}

// The nesting of containers has no limit but the type of the outermost one
// (IEEE 1800-2023 7.4, 21.2.1.6).
TEST_F(ManagedValueTest, FormatsDeeplyNestedContainers) {
  constexpr unsigned depth = 40;
  talos_rt_object_v1 *nested = nullptr;
  for (unsigned level = 0; level != depth; ++level) {
    talos_rt_gc_root_v1 root{};
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &nested), TALOS_RT_OK);
    talos_rt_object_v1 *outer = nullptr;
    ASSERT_EQ(talos_rt_v1_container_create_typed(
                  lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, 1810,
                  TALOS_RT_ELEMENT_CONTAINER_HANDLE, 0, 8, 8, 0, nullptr, 0, 1,
                  0, &outer),
              TALOS_RT_OK);
    talos_rt_managed_word_v1 word = talos_rt_managed_word_from_object(nested);
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, outer, 0, nullptr, &word, nullptr, 0, 0),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
    nested = outer;
  }
  std::string expected;
  for (unsigned level = 0; level != depth + 1; ++level)
    expected += "'{";
  expected.append(depth + 1, '}');
  talos_rt_arg_v1 argument{TALOS_RT_ARG_MANAGED_CONTAINER, 0, 0, &nested,
                           nullptr};
  talos_rt_format_env_v1 environment{};
  environment.time_multiplier = 1;
  talos_rt_buffer_v1 output{};
  ASSERT_EQ(
      talos_rt_v1_format(context, "%p", 2, &argument, 1, &environment, &output),
      TALOS_RT_OK);
  EXPECT_EQ(
      std::string(reinterpret_cast<const char *>(output.data), output.size),
      expected);
  talos_rt_v1_buffer_release(&output);
}

TEST_F(ManagedValueTest, SeededBoundedRandomIsRepeatableAndBounded) {
  std::vector<uint64_t> first;
  std::vector<uint64_t> second;
  ASSERT_EQ(talos_rt_v1_context_seed(context, 12345), TALOS_RT_OK);
  for (unsigned index = 0; index != 32; ++index) {
    uint64_t value = UINT64_MAX;
    ASSERT_EQ(talos_rt_v1_random_bounded(context, 7, &value), TALOS_RT_OK);
    EXPECT_LT(value, 7u);
    first.push_back(value);
  }
  ASSERT_EQ(talos_rt_v1_context_seed(context, 12345), TALOS_RT_OK);
  for (unsigned index = 0; index != first.size(); ++index) {
    uint64_t value = UINT64_MAX;
    ASSERT_EQ(talos_rt_v1_random_bounded(context, 7, &value), TALOS_RT_OK);
    second.push_back(value);
  }
  EXPECT_EQ(first, second);
  uint64_t value = 0;
  EXPECT_EQ(talos_rt_v1_random_bounded(context, 0, &value),
            TALOS_RT_INVALID_ARGUMENT);
  const char *valid[] = {"sim", "--seed=18446744073709551615"};
  EXPECT_EQ(talos_rt_v1_context_configure_argv(context, 2, valid), TALOS_RT_OK);
  const char *invalid[] = {"sim", "--seed=18446744073709551616"};
  EXPECT_EQ(talos_rt_v1_context_configure_argv(context, 2, invalid),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST(RandomStateTest, MatchesPublishedPcgXshRrVector) {
  talos_rt_random_state_v1 state{};
  talos_rt_v1_random_state_seed(&state, 42, 54);
  constexpr uint32_t expected[] = {UINT32_C(0xa15c02b7), UINT32_C(0x7b47f409),
                                   UINT32_C(0xba1d3330), UINT32_C(0x83d2f293),
                                   UINT32_C(0xbfa4784b)};
  for (uint32_t value : expected)
    EXPECT_EQ(talos_rt_v1_random_state_next32(&state), value);
  EXPECT_EQ(state.increment, UINT64_C(109));
}

TEST(RandomStateTest, Next64CombinesConsecutivePublishedOutputs) {
  talos_rt_random_state_v1 state{};
  talos_rt_v1_random_state_seed(&state, 42, 54);
  EXPECT_EQ(talos_rt_v1_random_state_next64(&state),
            UINT64_C(0xa15c02b77b47f409));
  EXPECT_EQ(talos_rt_v1_random_state_next64(nullptr), 0u);
}

TEST(RandomStateTest, RandCCyclesAreBijectiveThroughWidth16) {
  for (uint32_t width = 1; width <= 16; ++width) {
    uint64_t cardinality = uint64_t{1} << width;
    std::vector<bool> seen(cardinality, false);
    uint64_t position = 0;
    for (uint64_t index = 0; index != cardinality; ++index) {
      uint64_t nextPosition = 0;
      uint64_t value = 0;
      ASSERT_EQ(talos_rt_v1_random_cycle_next(UINT64_C(0x0123456789abcdef),
                                              position, width, &nextPosition,
                                              &value),
                TALOS_RT_OK)
          << "width " << width << " position " << position;
      ASSERT_LT(value, cardinality);
      ASSERT_FALSE(seen[value]) << "width " << width << " value " << value;
      seen[value] = true;
      position = nextPosition;
    }
    EXPECT_EQ(position, 0u);
  }
}

TEST(RandomStateTest, RandCKeySelectsTheCyclePermutation) {
  bool differs = false;
  for (uint64_t position = 0; position != 256; ++position) {
    uint64_t nextA = 0, nextB = 0, valueA = 0, valueB = 0;
    ASSERT_EQ(talos_rt_v1_random_cycle_next(1, position, 8, &nextA, &valueA),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_random_cycle_next(2, position, 8, &nextB, &valueB),
              TALOS_RT_OK);
    EXPECT_EQ(nextA, nextB);
    differs |= valueA != valueB;
  }
  EXPECT_TRUE(differs);
}

TEST(RandomStateTest, RandCRejectsMalformedState) {
  uint64_t next = 0;
  uint64_t value = 0;
  EXPECT_EQ(talos_rt_v1_random_cycle_next(0, UINT32_MAX, 32, &next, &value),
            TALOS_RT_OK);
  EXPECT_EQ(next, 0u);
  EXPECT_EQ(talos_rt_v1_random_cycle_next(0, 0, 0, &next, &value),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_random_cycle_next(0, 0, 33, &next, &value),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_random_cycle_next(0, 16, 4, &next, &value),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_random_cycle_next(0, 0, 4, nullptr, &value),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(ManagedValueTest, RandomSeedRestartsTheActiveStream) {
  EXPECT_EQ(talos_rt_v1_random_seed(nullptr, 123), TALOS_RT_INVALID_ARGUMENT);
  ASSERT_EQ(talos_rt_v1_random_seed(context, 123), TALOS_RT_OK);
  uint64_t first = 0;
  ASSERT_EQ(talos_rt_v1_random_next(context, &first), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_random_seed(context, 123), TALOS_RT_OK);
  uint64_t second = 0;
  ASSERT_EQ(talos_rt_v1_random_next(context, &second), TALOS_RT_OK);
  EXPECT_EQ(first, second);
}

TEST_F(ManagedValueTest, RandomStateSnapshotRestoresExactly) {
  ASSERT_EQ(talos_rt_v1_context_seed(context, 987654321), TALOS_RT_OK);
  talos_rt_random_state_v1 snapshot{};
  ASSERT_EQ(talos_rt_v1_random_get_state(context, &snapshot), TALOS_RT_OK);
  EXPECT_NE(snapshot.increment & 1, 0u);
  uint64_t first = 0;
  uint64_t second = 0;
  ASSERT_EQ(talos_rt_v1_random_next(context, &first), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_random_set_state(context, &snapshot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_random_next(context, &second), TALOS_RT_OK);
  EXPECT_EQ(first, second);
  snapshot.increment &= ~uint64_t{1};
  EXPECT_EQ(talos_rt_v1_random_set_state(context, &snapshot),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST(RandomStateTest, BoundedDrawCoversRangeDeterministically) {
  talos_rt_random_state_v1 left{};
  talos_rt_random_state_v1 right{};
  talos_rt_v1_random_state_seed(&left, 1234, 99);
  right = left;
  std::array<uint64_t, 7> counts{};
  for (unsigned index = 0; index != 7000; ++index) {
    uint64_t lhs = UINT64_MAX;
    uint64_t rhs = UINT64_MAX;
    ASSERT_EQ(talos_rt_v1_random_state_bounded(&left, counts.size(), &lhs),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_random_state_bounded(&right, counts.size(), &rhs),
              TALOS_RT_OK);
    ASSERT_EQ(lhs, rhs);
    ASSERT_LT(lhs, counts.size());
    ++counts[lhs];
  }
  for (uint64_t count : counts)
    EXPECT_GT(count, 850u);
}

TEST_F(ManagedValueTest, StringOperationsSurviveCollectionAtEveryAllocation) {
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1), TALOS_RT_OK);
  talos_rt_string_v1 left = 0;
  talos_rt_string_v1 right = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "hello", 5, &left), TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 leftRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &leftRoot, &left),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_create(lane, " WORLD", 6, &right), TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 rightRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &rightRoot, &right),
            TALOS_RT_OK);

  talos_rt_string_v1 joined = 0;
  ASSERT_EQ(talos_rt_v1_string_concat(lane, left, right, &joined), TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 joinedRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &joinedRoot, &joined),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_string_compare_insensitive(joined, 0), 1);

  talos_rt_string_v1 lower = 0;
  ASSERT_EQ(talos_rt_v1_string_case_convert(lane, joined, 0, &lower),
            TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 lowerRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &lowerRoot, &lower),
            TALOS_RT_OK);
  const char *bytes = nullptr;
  uint64_t size = 0;
  char scratch[8];
  ASSERT_EQ(talos_rt_v1_string_view(lower, scratch, &bytes, &size),
            TALOS_RT_OK);
  EXPECT_EQ(std::string(bytes, size), "hello world");

  talos_rt_string_v1 substring = 0;
  ASSERT_EQ(talos_rt_v1_string_substr(lane, lower, 6, 10, &substring),
            TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 substringRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &substringRoot, &substring),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_view(substring, scratch, &bytes, &size),
            TALOS_RT_OK);
  EXPECT_EQ(std::string(bytes, size), "world");

  talos_rt_string_v1 modified = 0;
  ASSERT_EQ(talos_rt_v1_string_putc(lane, substring, 0, 'W', &modified),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_view(modified, scratch, &bytes, &size),
            TALOS_RT_OK);
  EXPECT_EQ(std::string(bytes, size), "World");
  EXPECT_EQ(talos_rt_v1_string_getc(substring, 0), 'w');

  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &substringRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &lowerRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &joinedRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &rightRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &leftRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, AccountsActualSmallAndLargeStringExtents) {
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, UINT64_MAX), TALOS_RT_OK);
  talos_rt_string_v1 small = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "abc", 3, &small), TALOS_RT_OK);
  std::string largeBytes(40'000, 'x');
  talos_rt_string_v1 large = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, largeBytes.data(),
                                      largeBytes.size(), &large),
            TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 roots[2]{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &roots[0], &small),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &roots[1], &large),
            TALOS_RT_OK);
  talos_rt_gc_statistics_v1 statistics{};
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &statistics), TALOS_RT_OK);
  EXPECT_EQ(statistics.live_objects, 1u);
  EXPECT_EQ(statistics.live_bytes, 40'048u);
  EXPECT_EQ(statistics.large_allocation_count, 1u);

  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &roots[1]), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &roots[0]), TALOS_RT_OK);
  small = 0;
  large = 0;
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &statistics), TALOS_RT_OK);
  EXPECT_EQ(statistics.live_objects, 0u);
  EXPECT_EQ(statistics.live_bytes, 0u);
  EXPECT_EQ(statistics.reclaimed_objects, 1u);
}

TEST_F(ManagedValueTest, RegistersEquivalentElementDescriptorsByStableID) {
  const talos_rt_trace_entry_v1 traceEntry{
      0, 0, 1, TALOS_RT_TRACE_STRONG, TALOS_RT_MANAGED_SLOT_STRING, nullptr};
  const talos_rt_trace_layout_v1 traceLayout{TALOS_RT_VERSION,
                                             0,
                                             sizeof(talos_rt_string_v1),
                                             alignof(talos_rt_string_v1),
                                             &traceEntry,
                                             1};
  const talos_rt_element_type_v1 first{TALOS_RT_VERSION,
                                       TALOS_RT_ELEMENT_STRING,
                                       42,
                                       0,
                                       0,
                                       sizeof(talos_rt_string_v1),
                                       alignof(talos_rt_string_v1),
                                       0,
                                       &traceLayout,
                                       nullptr};
  talos_rt_trace_entry_v1 equivalentEntry = traceEntry;
  talos_rt_trace_layout_v1 equivalentLayout = traceLayout;
  equivalentLayout.entries = &equivalentEntry;
  talos_rt_element_type_v1 equivalent = first;
  equivalent.trace = &equivalentLayout;
  EXPECT_EQ(talos_rt_v1_element_type_validate(&first), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_element_type_register(context, &first), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_element_type_register(context, &equivalent),
            TALOS_RT_OK);

  // Reusing the ID for a different kind must be rejected as a conflict, so the
  // descriptor has to be valid on its own first.
  talos_rt_element_type_v1 conflicting = first;
  conflicting.kind = TALOS_RT_ELEMENT_CLASS_HANDLE;
  conflicting.value_size = sizeof(talos_rt_managed_word_v1);
  conflicting.alignment = alignof(talos_rt_managed_word_v1);
  talos_rt_trace_layout_v1 conflictingLayout = traceLayout;
  conflictingLayout.size = conflicting.value_size;
  conflictingLayout.alignment = conflicting.alignment;
  talos_rt_trace_entry_v1 conflictingEntry = traceEntry;
  conflictingEntry.kind = TALOS_RT_TRACE_STRONG;
  conflictingEntry.slot_kind = TALOS_RT_MANAGED_SLOT_CLASS;
  conflictingLayout.entries = &conflictingEntry;
  conflicting.trace = &conflictingLayout;
  ASSERT_EQ(talos_rt_v1_element_type_validate(&conflicting), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_element_type_register(context, &conflicting),
            TALOS_RT_INVALID_DESIGN);
  conflicting = first;
  conflicting.type_id = 0;
  EXPECT_EQ(talos_rt_v1_element_type_validate(&conflicting),
            TALOS_RT_INVALID_DESIGN);
}

TEST_F(ManagedValueTest, ContainerConstructionUsesRegisteredDescriptorIDs) {
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &wordElement, 1, &array),
            TALOS_RT_OK);

  talos_rt_element_type_v1 equivalent = wordElement;
  talos_rt_object_v1 *equivalentArray = nullptr;
  EXPECT_EQ(
      talos_rt_v1_dynamic_array_create(lane, &equivalent, 1, &equivalentArray),
      TALOS_RT_OK);

  talos_rt_element_type_v1 conflicting = wordElement;
  conflicting.kind = TALOS_RT_ELEMENT_REAL;
  talos_rt_object_v1 *conflictingArray = nullptr;
  EXPECT_EQ(talos_rt_v1_dynamic_array_create(lane, &conflicting, 1,
                                             &conflictingArray),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(conflictingArray, nullptr);
}

TEST_F(ManagedValueTest, FourStateDefaultsKeepPaddingClear) {
  // Native code loads a packed element as an iN value, so the X default sets
  // only the element's own unknown bits.
  talos_rt_element_type_v1 tenBits = logicElement;
  tenBits.type_id = 92;
  tenBits.value_size = 2;
  tenBits.bit_width = 10;
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &tenBits, 1, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &array), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_dynamic_array_resize(lane, array, 2), TALOS_RT_OK);
  for (int64_t index : {0, 1}) {
    std::array<uint8_t, 2> value{0xaa, 0xaa}, unknown{};
    ASSERT_EQ(
        talos_rt_v1_container_read(array, index, value.data(), unknown.data()),
        TALOS_RT_OK);
    EXPECT_EQ(value, (std::array<uint8_t, 2>{0, 0})) << index;
    EXPECT_EQ(unknown, (std::array<uint8_t, 2>{0xff, 0x03})) << index;
  }
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, StoredSemaphoresKeepTheirIdentity) {
  // A semaphore is a built-in class (IEEE 1800-2023 15.3): storing its handle
  // in a container and copying that container share the one object.
  talos_rt_object_v1 *semaphore = nullptr, *array = nullptr, *copy = nullptr;
  ASSERT_EQ(talos_rt_v1_semaphore_create(lane, 1, &semaphore), TALOS_RT_OK);
  talos_rt_gc_root_v1 semaphoreRoot{}, arrayRoot{}, copyRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &semaphoreRoot, &semaphore),
            TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_dynamic_array_create(lane, &containerElement, 1, &array),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  talos_rt_managed_word_v1 word = talos_rt_managed_word_from_object(semaphore);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, nullptr, &word, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_clone(lane, array, &copy), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &copyRoot, &copy), TALOS_RT_OK);
  for (talos_rt_object_v1 *container : {array, copy}) {
    talos_rt_managed_word_v1 stored = 0;
    ASSERT_EQ(talos_rt_v1_container_read(container, 0, &stored, nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(stored, word);
  }
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &copyRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &semaphoreRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, ElementDescriptorsRejectWeakManagedSlots) {
  talos_rt_trace_entry_v1 weakEntry = managedWordTraceEntry;
  weakEntry.kind = TALOS_RT_TRACE_WEAK;
  talos_rt_trace_layout_v1 weakLayout = managedWordTraceLayout;
  weakLayout.entries = &weakEntry;
  talos_rt_element_type_v1 weakElement = stringElement;
  weakElement.type_id = 91;
  weakElement.trace = &weakLayout;
  EXPECT_EQ(talos_rt_v1_element_type_validate(&weakElement),
            TALOS_RT_INVALID_DESIGN);
}

TEST_F(ManagedValueTest, DynamicArraysResizeAndCloneWithValueSemantics) {
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &wordElement, 2, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 arrayRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  uint64_t first = 11;
  uint64_t second = 22;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, nullptr, &first, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 1, nullptr, &second, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_dynamic_array_resize(lane, array, 5), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(array), 5u);
  uint64_t value = 0;
  ASSERT_EQ(talos_rt_v1_container_read(array, 0, &value, nullptr), TALOS_RT_OK);
  EXPECT_EQ(value, first);
  ASSERT_EQ(talos_rt_v1_container_read(array, 1, &value, nullptr), TALOS_RT_OK);
  EXPECT_EQ(value, second);
  value = 99;
  ASSERT_EQ(talos_rt_v1_container_read(array, 4, &value, nullptr), TALOS_RT_OK);
  EXPECT_EQ(value, 0u);

  talos_rt_object_v1 *copy = nullptr;
  ASSERT_EQ(talos_rt_v1_container_clone(lane, array, &copy), TALOS_RT_OK);
  talos_rt_gc_root_v1 copyRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &copyRoot, &copy), TALOS_RT_OK);
  uint64_t replacement = 77;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, copy, 0, nullptr, &replacement, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_read(array, 0, &value, nullptr), TALOS_RT_OK);
  EXPECT_EQ(value, first);
  ASSERT_EQ(talos_rt_v1_container_read(copy, 0, &value, nullptr), TALOS_RT_OK);
  EXPECT_EQ(value, replacement);

  EXPECT_EQ(talos_rt_v1_container_delete(copy), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(copy), 0u);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &copyRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, FourStateElementsPreserveBothPlanes) {
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &logicElement, 1, &array),
            TALOS_RT_OK);
  uint8_t value = 0xa;
  uint8_t unknown = 0x4;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, nullptr, &value, &unknown, 0, 0),
            TALOS_RT_OK);
  value = 0;
  unknown = 0;
  ASSERT_EQ(talos_rt_v1_container_read(array, 0, &value, &unknown),
            TALOS_RT_OK);
  EXPECT_EQ(value, 0xa);
  EXPECT_EQ(unknown, 0x4);

  talos_rt_object_v1 *assoc = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_UNSIGNED, 8, &assoc),
            TALOS_RT_OK);
  talos_rt_assoc_key_v1 xKey{TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 8, {3}, {1}, 0};
  uint64_t stored = 12;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, assoc, 0, &xKey, &stored, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(assoc), 0u);
}

// IEEE 1800-2023 11.4.5: a known difference decides a logical equality, and
// otherwise an x or z bit leaves it open.
TEST_F(ManagedValueTest, EqualityOfFourStateContainers) {
  talos_rt_object_v1 *arrays[2] = {};
  talos_rt_gc_root_v1 roots[2] = {};
  for (int side = 0; side != 2; ++side) {
    ASSERT_EQ(
        talos_rt_v1_dynamic_array_create(lane, &logicElement, 2, &arrays[side]),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[side], &arrays[side]),
              TALOS_RT_OK);
  }
  auto write = [&](int side, int64_t index, uint8_t value, uint8_t unknown) {
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, arrays[side], index, nullptr, &value, &unknown, 0, 0),
              TALOS_RT_OK);
  };
  auto equal = [&](uint32_t caseEquality) {
    return talos_rt_v1_container_equal(arrays[0], arrays[1], caseEquality);
  };
  for (int side = 0; side != 2; ++side) {
    write(side, 0, 0xa, 0);
    write(side, 1, 0x5, 0);
  }
  EXPECT_EQ(equal(0), 1u);
  EXPECT_EQ(equal(1), 1u);
  for (int side = 0; side != 2; ++side)
    write(side, 0, 0xa, 0x2);
  EXPECT_EQ(equal(0), 2u);
  EXPECT_EQ(equal(1), 1u);
  // The other bits of the byte are not part of the four-bit value.
  write(1, 0, 0xfa, 0xf2);
  EXPECT_EQ(equal(0), 2u);
  EXPECT_EQ(equal(1), 1u);
  write(1, 1, 0x4, 0);
  EXPECT_EQ(equal(0), 0u);
  EXPECT_EQ(equal(1), 0u);
  EXPECT_EQ(talos_rt_v1_container_equal(nullptr, nullptr, 0), 1u);
  EXPECT_EQ(talos_rt_v1_container_equal(arrays[0], nullptr, 0), 0u);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[1]), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[0]), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, CheckedContainerAccessRejectsMismatchedPlanes) {
  talos_rt_object_v1 *words = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &wordElement, 1, &words),
            TALOS_RT_OK);
  uint8_t undersized[2] = {0xa5, 0x5a};
  EXPECT_EQ(talos_rt_v1_container_read_checked(words, 0, undersized,
                                               sizeof(undersized), nullptr, 0),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(undersized[0], 0xa5);
  EXPECT_EQ(undersized[1], 0x5a);
  EXPECT_EQ(talos_rt_v1_container_write_element(
                lane, words, 0, nullptr, undersized, nullptr,
                sizeof(undersized), TALOS_RT_CONTAINER_WRITE_CHECKED),
            TALOS_RT_INVALID_ARGUMENT);

  uint64_t word = 42;
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, words, 0, nullptr, &word, nullptr, sizeof(word),
                TALOS_RT_CONTAINER_WRITE_CHECKED),
            TALOS_RT_OK);
  word = 0;
  ASSERT_EQ(talos_rt_v1_container_read_checked(words, 0, &word, sizeof(word),
                                               nullptr, 0),
            TALOS_RT_OK);
  EXPECT_EQ(word, 42u);
  uint64_t paddedWord[2] = {84, UINT64_C(0xfeedfacecafebeef)};
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, words, 0, nullptr, paddedWord, nullptr,
                sizeof(paddedWord), TALOS_RT_CONTAINER_WRITE_CHECKED),
            TALOS_RT_OK);
  paddedWord[0] = 0;
  ASSERT_EQ(talos_rt_v1_container_read_checked(words, 0, paddedWord,
                                               sizeof(paddedWord), nullptr, 0),
            TALOS_RT_OK);
  EXPECT_EQ(paddedWord[0], 84u);
  EXPECT_EQ(paddedWord[1], UINT64_C(0xfeedfacecafebeef));

  talos_rt_object_v1 *logic = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &logicElement, 1, &logic),
            TALOS_RT_OK);
  uint8_t value = 0xa;
  uint8_t unknown = 0x4;
  EXPECT_EQ(talos_rt_v1_container_write_element(
                lane, logic, 0, nullptr, &value, nullptr, sizeof(value),
                TALOS_RT_CONTAINER_WRITE_CHECKED),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_container_read_checked(logic, 0, &value, sizeof(value),
                                               &unknown, 0),
            TALOS_RT_INVALID_ARGUMENT);
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, logic, 0, nullptr, &value, &unknown, sizeof(value),
                TALOS_RT_CONTAINER_WRITE_CHECKED),
            TALOS_RT_OK);
}

TEST(AggregateBitstreamTest, ValidatesPlansBeforeWriting) {
  constexpr std::array<uint64_t, 16> words{
      uint64_t(TALOS_RT_AGGREGATE_BITSTREAM_PLAN_MAGIC) |
          (uint64_t(TALOS_RT_AGGREGATE_BITSTREAM_PLAN_VERSION) << 32),
      2,
      16,
      16,
      uint64_t(TALOS_RT_AGGREGATE_BITSTREAM_REPEAT) | (uint64_t(1) << 32),
      0,
      2,
      8,
      8,
      8,
      TALOS_RT_AGGREGATE_BITSTREAM_COPY,
      0,
      8,
      0,
      0,
      8};
  std::array<uint8_t, words.size() * sizeof(uint64_t)> plan{};
  for (size_t index = 0; index != words.size(); ++index)
    for (unsigned byte = 0; byte != sizeof(uint64_t); ++byte)
      plan[index * sizeof(uint64_t) + byte] =
          static_cast<uint8_t>(words[index] >> (byte * 8));
  std::array<uint8_t, 2> input{0x12, 0x34};
  std::array<uint8_t, 2> output{0xa5, 0x5a};
  ASSERT_EQ(talos_rt_v1_aggregate_export_bitstream(
                input.data(), nullptr, input.size(), 16, 0, output.data(),
                nullptr, output.size(), 16, 0, plan.data(), plan.size()),
            TALOS_RT_OK);
  EXPECT_EQ(output, (std::array<uint8_t, 2>{0x34, 0x12}));

  auto corrupt = plan;
  corrupt[7 * sizeof(uint64_t)] = 7; // REPEAT stride must be eight bits.
  output = {0xa5, 0x5a};
  EXPECT_EQ(talos_rt_v1_aggregate_export_bitstream(
                input.data(), nullptr, input.size(), 16, 0, output.data(),
                nullptr, output.size(), 16, 0, corrupt.data(), corrupt.size()),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(output, (std::array<uint8_t, 2>{0xa5, 0x5a}));

  input = {0x12, 0x34};
  EXPECT_EQ(talos_rt_v1_aggregate_export_bitstream(
                input.data(), nullptr, input.size(), 16, 0, input.data(),
                nullptr, input.size(), 16, 0, plan.data(), plan.size()),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(input, (std::array<uint8_t, 2>{0x12, 0x34}));
}

TEST_F(ManagedValueTest, CreateLikePreservesSequentialContainerMetadata) {
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &wordElement, 1, &array),
            TALOS_RT_OK);
  talos_rt_object_v1 *created = nullptr;
  ASSERT_EQ(
      talos_rt_v1_container_create_like(lane, array, nullptr, 3, &created),
      TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(created), 3u);
  uint64_t value = 17;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, created, 2, nullptr, &value, nullptr, 0, 0),
            TALOS_RT_OK);
  value = 0;
  ASSERT_EQ(talos_rt_v1_container_read(created, 2, &value, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(value, 17u);

  talos_rt_object_v1 *nullResult =
      reinterpret_cast<talos_rt_object_v1 *>(UINTPTR_MAX);
  EXPECT_EQ(
      talos_rt_v1_container_create_like(lane, nullptr, nullptr, 0, &nullResult),
      TALOS_RT_OK);
  EXPECT_EQ(nullResult, nullptr);
}

TEST_F(ManagedValueTest, ContainersTraceStringsAndRecursivelyCloneContainers) {
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1), TALOS_RT_OK);
  talos_rt_string_v1 text = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "kept", 4, &text), TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 textRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &textRoot, &text),
            TALOS_RT_OK);
  talos_rt_object_v1 *strings = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &stringElement, 1, &strings),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 stringsRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &stringsRoot, &strings),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, strings, 0, nullptr, &text, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &stringsRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &textRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &stringsRoot, &strings),
            TALOS_RT_OK);
  text = 0;
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_read(strings, 0, &text, nullptr),
            TALOS_RT_OK);
  const char *bytes = nullptr;
  uint64_t size = 0;
  char scratch[8];
  ASSERT_EQ(talos_rt_v1_string_view(text, scratch, &bytes, &size), TALOS_RT_OK);
  EXPECT_EQ(std::string(bytes, size), "kept");

  talos_rt_object_v1 *inner = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &wordElement, 1, &inner),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 innerRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &innerRoot, &inner), TALOS_RT_OK);
  uint64_t original = 12;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, inner, 0, nullptr, &original, nullptr, 0, 0),
            TALOS_RT_OK);
  talos_rt_object_v1 *outer = nullptr;
  ASSERT_EQ(
      talos_rt_v1_dynamic_array_create(lane, &containerElement, 1, &outer),
      TALOS_RT_OK);
  talos_rt_gc_root_v1 outerRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &outerRoot, &outer), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, outer, 0, nullptr, &inner, nullptr, 0, 0),
            TALOS_RT_OK);
  uint64_t changed = 34;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, inner, 0, nullptr, &changed, nullptr, 0, 0),
            TALOS_RT_OK);
  talos_rt_object_v1 *stored = nullptr;
  ASSERT_EQ(talos_rt_v1_container_read(outer, 0, &stored, nullptr),
            TALOS_RT_OK);
  EXPECT_NE(stored, inner);
  uint64_t storedValue = 0;
  ASSERT_EQ(talos_rt_v1_container_read(stored, 0, &storedValue, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(storedValue, original);

  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &outerRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &innerRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &stringsRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, DPIAggregateRootsTraceMultipleStringsWithScalarRoot) {
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  talos_rt_gc_lane_v1 *executionLane = nullptr;
  bool executionEntered = false;
  ASSERT_EQ(talos_rt_managed_execution_enter(context, &executionLane,
                                             &executionEntered),
            TALOS_RT_OK);
  ASSERT_NE(executionLane, nullptr);
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1), TALOS_RT_OK);
  constexpr int64_t stringPlan[] = {0, 0, 0, 8, 64, 0, 0, 0};

  talos_rt_string_v1 aggregateStrings[2] = {};
  void *aggregateRoots[2] = {};
  ASSERT_EQ(talos_rt_v1_string_create(executionLane, "first-aggregate", 15,
                                      &aggregateStrings[0]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_dpi_aggregate_roots_push(
                context, &aggregateStrings[0], sizeof(aggregateStrings[0]), 64,
                stringPlan, std::size(stringPlan), &aggregateRoots[0]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_string_create(executionLane, "second-aggregate", 16,
                                      &aggregateStrings[1]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_dpi_aggregate_roots_push(
                context, &aggregateStrings[1], sizeof(aggregateStrings[1]), 64,
                stringPlan, std::size(stringPlan), &aggregateRoots[1]),
            TALOS_RT_OK);

  talos_rt_string_v1 scalarString = 0;
  ASSERT_EQ(talos_rt_v1_string_create(executionLane, "scalar-string", 13,
                                      &scalarString),
            TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 scalarRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(executionLane, &scalarRoot,
                                             &scalarString),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(executionLane), TALOS_RT_OK);

  auto expectString = [](talos_rt_string_v1 value, std::string expected) {
    char scratch[8];
    const char *bytes = nullptr;
    uint64_t size = 0;
    ASSERT_EQ(talos_rt_v1_string_view(value, scratch, &bytes, &size),
              TALOS_RT_OK);
    EXPECT_EQ(std::string(bytes, size), expected);
  };
  expectString(aggregateStrings[0], "first-aggregate");
  expectString(aggregateStrings[1], "second-aggregate");
  expectString(scalarString, "scalar-string");

  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(executionLane, &scalarRoot),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_dpi_aggregate_roots_pop(context, aggregateRoots[1]),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_dpi_aggregate_roots_pop(context, aggregateRoots[0]),
            TALOS_RT_OK);
  talos_rt_managed_execution_leave(executionLane, executionEntered);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
}

TEST_F(ManagedValueTest,
       RegisteredAggregateContainersTraceAndCloneManagedMembers) {
  struct Aggregate {
    talos_rt_string_v1 text;
    talos_rt_object_v1 *nested;
    uint64_t number;
  };
  const talos_rt_element_trace_slot_v1 traceSlots[] = {
      {offsetof(Aggregate, text), TALOS_RT_MANAGED_SLOT_STRING, 0},
      {offsetof(Aggregate, nested), TALOS_RT_MANAGED_SLOT_CONTAINER, 0},
  };

  talos_rt_object_v1 *outer = nullptr;
  ASSERT_EQ(talos_rt_v1_container_create_typed(
                lane, TALOS_RT_CONTAINER_DYNAMIC_ARRAY, 778,
                TALOS_RT_ELEMENT_AGGREGATE, 0, sizeof(Aggregate),
                alignof(Aggregate), 0, traceSlots, std::size(traceSlots), 1, 0,
                &outer),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 outerRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &outerRoot, &outer), TALOS_RT_OK);

  talos_rt_object_v1 *inner = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &wordElement, 1, &inner),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 innerRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &innerRoot, &inner), TALOS_RT_OK);
  uint64_t original = 12;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, inner, 0, nullptr, &original, nullptr, 0, 0),
            TALOS_RT_OK);

  talos_rt_string_v1 text = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "kept", 4, &text), TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 textRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &textRoot, &text),
            TALOS_RT_OK);
  Aggregate input{text, inner, 7};
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, outer, 0, nullptr, &input, nullptr, 0, 0),
            TALOS_RT_OK);

  uint64_t changed = 34;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, inner, 0, nullptr, &changed, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &textRoot), TALOS_RT_OK);
  text = 0;
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);

  Aggregate stored{};
  ASSERT_EQ(talos_rt_v1_container_read(outer, 0, &stored, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(stored.number, 7u);
  char scratch[8];
  const char *bytes = nullptr;
  uint64_t size = 0;
  ASSERT_EQ(talos_rt_v1_string_view(stored.text, scratch, &bytes, &size),
            TALOS_RT_OK);
  EXPECT_EQ(std::string(bytes, size), "kept");
  EXPECT_NE(stored.nested, inner);
  uint64_t storedValue = 0;
  ASSERT_EQ(talos_rt_v1_container_read(stored.nested, 0, &storedValue, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(storedValue, original);

  talos_rt_object_v1 *copy = nullptr;
  ASSERT_EQ(talos_rt_v1_container_clone(lane, outer, &copy), TALOS_RT_OK);
  talos_rt_gc_root_v1 copyRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &copyRoot, &copy), TALOS_RT_OK);
  Aggregate copied{};
  ASSERT_EQ(talos_rt_v1_container_read(copy, 0, &copied, nullptr), TALOS_RT_OK);
  EXPECT_NE(copied.nested, stored.nested);
  ASSERT_EQ(
      talos_rt_v1_container_write_element(lane, copied.nested, 0, nullptr, &changed, nullptr, 0, 0),
      TALOS_RT_OK);
  storedValue = 0;
  ASSERT_EQ(talos_rt_v1_container_read(stored.nested, 0, &storedValue, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(storedValue, original);

  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &copyRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &innerRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &outerRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, QueueGrowsAcrossCapacitiesOnEveryInsertPath) {
  // Two-tier B5: appends, front and back pushes and inserts grow the queue
  // only when the snapshot shows no spare slot; the element order matches a
  // reference deque across several capacity doublings. (Bounded queues:
  // QueueBoundsAreMaximumLegalIndices.)
  talos_rt_object_v1 *queue = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 queueRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &queueRoot, &queue), TALOS_RT_OK);
  std::vector<uint64_t> reference;
  // Growth happens at sizes 4, 8, 16, 32 and 64 (size == value here); the
  // selector puts append, front push, insert, back push and append there.
  for (uint64_t value = 0; value != 70; ++value) {
    switch ((value / 5) % 4) {
    case 0:
      ASSERT_EQ(talos_rt_v1_container_write_element(lane, queue, reference.size(), nullptr, &value, nullptr, 0, 0),
                TALOS_RT_OK);
      reference.push_back(value);
      break;
    case 1:
      ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 1, &value, nullptr),
                TALOS_RT_OK);
      reference.insert(reference.begin(), value);
      break;
    case 2:
      ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &value, nullptr),
                TALOS_RT_OK);
      reference.push_back(value);
      break;
    default: {
      int64_t index = static_cast<int64_t>(reference.size() / 2);
      ASSERT_EQ(talos_rt_v1_queue_insert(lane, queue, index, &value, nullptr),
                TALOS_RT_OK);
      reference.insert(reference.begin() + index, value);
      break;
    }
    }
    ASSERT_EQ(talos_rt_v1_container_size(queue), reference.size());
  }
  for (uint64_t index = 0; index != reference.size(); ++index) {
    uint64_t value = UINT64_MAX;
    ASSERT_EQ(talos_rt_v1_container_read(queue, index, &value, nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(value, reference[index]) << index;
  }
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &queueRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, ShortQueuePreservesAllocationOrderAcrossGrowth) {
  talos_rt_object_v1 *queue = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &byteElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &queue), TALOS_RT_OK);
  talos_rt_gc_statistics_v1 before{}, after{};
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &before), TALOS_RT_OK);
  for (uint8_t i = 0; i < 4; ++i)
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, queue, i, nullptr, &i, nullptr, 0, 0),
              TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &after), TALOS_RT_OK);
  EXPECT_EQ(after.allocated_objects, before.allocated_objects);

  talos_rt_object_v1 *marker = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &byteElement, UINT64_MAX, &marker),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_object_id(marker), talos_rt_v1_object_id(queue) + 2);
  uint8_t fifth = 4;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &fifth, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &after), TALOS_RT_OK);
  EXPECT_EQ(after.allocated_objects, before.allocated_objects + 2);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  for (uint8_t i = 0; i <= fifth; ++i) {
    uint8_t output = UINT8_MAX;
    ASSERT_EQ(talos_rt_v1_container_read(queue, i, &output, nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(output, i);
  }
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, QueueRingOperationsPreserveLogicalOrder) {
  talos_rt_object_v1 *queue = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 queueRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &queueRoot, &queue), TALOS_RT_OK);
  for (uint64_t value = 1; value <= 5; ++value)
    ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &value, nullptr),
              TALOS_RT_OK);
  uint64_t value = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_queue_pop(queue, 1, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, 1u);
  uint64_t zero = 0;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 1, &zero, nullptr),
            TALOS_RT_OK);
  uint64_t inserted = 99;
  ASSERT_EQ(talos_rt_v1_queue_insert(lane, queue, 3, &inserted, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_delete_index(queue, 1), TALOS_RT_OK);
  const uint64_t expected[] = {0, 3, 99, 4, 5};
  ASSERT_EQ(talos_rt_v1_container_size(queue), std::size(expected));
  for (uint64_t index = 0; index != std::size(expected); ++index) {
    value = UINT64_MAX;
    ASSERT_EQ(talos_rt_v1_container_read(queue, index, &value, nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(value, expected[index]);
  }
  uint64_t appended = 6;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, queue, talos_rt_v1_container_size(queue), nullptr, &appended, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_pop(queue, 0, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(value, appended);
  ASSERT_EQ(talos_rt_v1_container_delete(queue), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(queue), 0u);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &queueRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, CheckedQueueEraseKeepsPlanesAndValidatesBeforeRemoval) {
  talos_rt_object_v1 *queue = nullptr;
  // A null handle represents an empty queue. The typed caller supplies the
  // element default, including the X plane (IEEE 1800-2023 7.10.2.4-5).
  uint64_t value = 0, unknown = 15;
  for (int64_t index : {0, -1}) {
    ASSERT_EQ(talos_rt_v1_queue_read_delete_checked(
                  queue, index, &value, sizeof(value), &unknown, sizeof(unknown)),
              TALOS_RT_OK);
    EXPECT_EQ(value, 0u);
    EXPECT_EQ(unknown, 15u);
    EXPECT_EQ(talos_rt_v1_queue_delete_index(queue, index), TALOS_RT_OK);
  }
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &logicElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &queue), TALOS_RT_OK);
  for (uint64_t i = 0; i < 9; ++i) {
    uint64_t unknown = 1ULL << (i % 4);
    ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &i, &unknown),
              TALOS_RT_OK);
  }
  EXPECT_EQ(talos_rt_v1_queue_read_delete_checked(queue, 1, &value, 0, &unknown,
                                                  sizeof(unknown)),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_container_size(queue), 9u);
  std::vector<uint64_t> expected{0, 1, 2, 3, 4, 5, 6, 7, 8};
  for (size_t i : {1, 5, 0, 5, 2, 2, 1, 0, 0}) {
    value = unknown = 0;
    ASSERT_EQ(talos_rt_v1_queue_read_delete_checked(
                  queue, i, &value, sizeof(value), &unknown, sizeof(unknown)),
              TALOS_RT_OK);
    EXPECT_EQ(value, expected[i]);
    EXPECT_EQ(unknown, 1u << (expected[i] % 4));
    expected.erase(expected.begin() + i);
  }
  ASSERT_EQ(talos_rt_v1_queue_read_delete_checked(
                queue, 0, &value, sizeof(value), &unknown, sizeof(unknown)),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(queue), 0u);
  EXPECT_EQ(value, 0u);
  EXPECT_EQ(unknown, 15u);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, CoverageSetSnapshotUsesLogicalContainerOrder) {
  talos_rt_object_v1 *queue = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &queue), TALOS_RT_OK);
  for (uint64_t value = 1; value <= 5; ++value)
    ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &value, nullptr),
              TALOS_RT_OK);
  uint64_t discarded = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_queue_pop(queue, 1, &discarded, nullptr, &present),
            TALOS_RT_OK);
  ASSERT_EQ(present, 1u);
  uint64_t six = 6;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &six, nullptr), TALOS_RT_OK);

  CoverageSetSnapshot snapshot;
  ASSERT_EQ(talos_rt_coverage_set_snapshot(
                context, queue, 64, TALOS_RT_ELEMENT_BITS, false, 5, snapshot),
            TALOS_RT_OK);
  ASSERT_EQ(snapshot.count, 5u);
  ASSERT_EQ(snapshot.valueSize, sizeof(uint64_t));
  ASSERT_EQ(snapshot.value.size(), 5 * sizeof(uint64_t));
  const uint64_t expected[] = {2, 3, 4, 5, 6};
  for (size_t index = 0; index != std::size(expected); ++index) {
    uint64_t observed = 0;
    std::memcpy(&observed, snapshot.value.data() + index * sizeof(uint64_t),
                sizeof(observed));
    EXPECT_EQ(observed, expected[index]);
  }
  EXPECT_TRUE(snapshot.unknown.empty());
  EXPECT_EQ(talos_rt_coverage_set_snapshot(
                context, queue, 64, TALOS_RT_ELEMENT_BITS, false, 4, snapshot),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, CoverageSetSnapshotPreservesLogicAndRealValues) {
  talos_rt_object_v1 *logic = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &logicElement, 2, &logic),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 logicRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &logicRoot, &logic), TALOS_RT_OK);
  const uint8_t logicValues[] = {0x5, 0xa};
  const uint8_t logicUnknown[] = {0x2, 0x4};
  for (int64_t index = 0; index != 2; ++index)
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, logic, index, nullptr, &logicValues[index], &logicUnknown[index], 0, 0),
              TALOS_RT_OK);

  CoverageSetSnapshot snapshot;
  ASSERT_EQ(talos_rt_coverage_set_snapshot(
                context, logic, 4, TALOS_RT_ELEMENT_LOGIC, true, 2, snapshot),
            TALOS_RT_OK);
  EXPECT_EQ(snapshot.value, std::vector<uint8_t>(std::begin(logicValues),
                                                 std::end(logicValues)));
  EXPECT_EQ(snapshot.unknown, std::vector<uint8_t>(std::begin(logicUnknown),
                                                   std::end(logicUnknown)));

  const talos_rt_element_type_v1 realElement{
      TALOS_RT_VERSION, TALOS_RT_ELEMENT_REAL, 901, 0,       0,
      sizeof(double),   alignof(double),       64,  nullptr, nullptr};
  talos_rt_object_v1 *reals = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &realElement, 2, &reals),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 realRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &realRoot, &reals), TALOS_RT_OK);
  const double realValues[] = {1.25, -2.5};
  for (int64_t index = 0; index != 2; ++index)
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, reals, index, nullptr, &realValues[index], nullptr, 0, 0),
              TALOS_RT_OK);
  ASSERT_EQ(talos_rt_coverage_set_snapshot(
                context, reals, 64, TALOS_RT_ELEMENT_REAL, false, 2, snapshot),
            TALOS_RT_OK);
  ASSERT_EQ(snapshot.value.size(), sizeof(realValues));
  EXPECT_EQ(std::memcmp(snapshot.value.data(), realValues, sizeof(realValues)),
            0);

  const talos_rt_element_type_v1 shortRealElement{
      TALOS_RT_VERSION, TALOS_RT_ELEMENT_REAL, 902, 0,       0,
      sizeof(float),    alignof(float),        32,  nullptr, nullptr};
  talos_rt_object_v1 *shortReals = nullptr;
  ASSERT_EQ(
      talos_rt_v1_dynamic_array_create(lane, &shortRealElement, 2, &shortReals),
      TALOS_RT_OK);
  talos_rt_gc_root_v1 shortRealRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &shortRealRoot, &shortReals),
            TALOS_RT_OK);
  const float shortRealValues[] = {3.5f, -4.5f};
  for (int64_t index = 0; index != 2; ++index)
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, shortReals, index, nullptr, &shortRealValues[index], nullptr, 0, 0),
              TALOS_RT_OK);
  ASSERT_EQ(talos_rt_coverage_set_snapshot(context, shortReals, 32,
                                           TALOS_RT_ELEMENT_REAL, false, 2,
                                           snapshot),
            TALOS_RT_OK);
  ASSERT_EQ(snapshot.value.size(), sizeof(shortRealValues));
  EXPECT_EQ(std::memcmp(snapshot.value.data(), shortRealValues,
                        sizeof(shortRealValues)),
            0);

  CoverageSetSnapshot empty;
  EXPECT_EQ(talos_rt_coverage_set_snapshot(
                context, nullptr, 9, TALOS_RT_ELEMENT_BITS, false, 2, empty),
            TALOS_RT_OK);
  EXPECT_EQ(empty.count, 0u);
  EXPECT_EQ(empty.valueSize, 2u);
  EXPECT_EQ(talos_rt_coverage_set_snapshot(
                context, logic, 4, TALOS_RT_ELEMENT_BITS, false, 2, snapshot),
            TALOS_RT_INVALID_DESIGN);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &shortRealRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &realRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &logicRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, QueueBoundsAreMaximumLegalIndices) {
  for (uint64_t bound : {UINT64_C(0), UINT64_C(2)}) {
    talos_rt_object_v1 *queue = nullptr;
    ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, bound, &queue),
              TALOS_RT_OK);
    talos_rt_gc_root_v1 root{};
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &queue), TALOS_RT_OK);
    for (uint64_t value = 0; value != bound + 3; ++value)
      ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &value, nullptr),
                TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_container_size(queue), bound + 1);
    uint64_t front = 97;
    ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 1, &front, nullptr),
              TALOS_RT_OK);
    uint64_t inserted = 98;
    ASSERT_EQ(talos_rt_v1_queue_insert(lane, queue, 0, &inserted, nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_container_size(queue), bound + 1);
    for (uint64_t index = 0; index <= bound; ++index) {
      uint64_t value = UINT64_MAX;
      ASSERT_EQ(talos_rt_v1_container_read(queue, index, &value, nullptr),
                TALOS_RT_OK);
      EXPECT_EQ(value, index);
    }
    uint64_t replacement = 99;
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, queue, static_cast<int64_t>(bound + 1), nullptr, &replacement, nullptr, 0, 0),
              TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_container_size(queue), bound + 1);
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
  }
}

TEST_F(ManagedValueTest, MissingKeysWarnOncePerSourceRead) {
  talos_rt_object_v1 *first = nullptr, *second = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_SIGNED, 16, &first),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &first), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_SIGNED, 16, &second),
            TALOS_RT_OK);
  talos_rt_assoc_key_v1 key{TALOS_RT_ASSOC_KEY_SIGNED, 0, 16, {3}, {0}, 0};
  testing::internal::CaptureStderr();
  for (auto *array : {first, second})
    for (uint32_t site : {1u, 65u, 4097u, 1u}) {
      uint64_t value = UINT64_MAX;
      EXPECT_EQ(talos_rt_v1_assoc_read_at(array, &key, &value, sizeof(value),
                                          nullptr, 0, "map.sv:7:1", site),
                TALOS_RT_OK);
      EXPECT_EQ(value, 0u);
    }
  std::string warning =
      "warning: map.sv:7: reading nonexistent associative array entry\n";
  EXPECT_EQ(testing::internal::GetCapturedStderr(),
            warning + warning + warning);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

TEST_F(ManagedValueTest,
       AssociativeArraysGrowDeleteCloneAndTraverseInKeyOrder) {
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_SIGNED, 16, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 arrayRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  const int16_t keys[] = {7, -3, 40, 2, -9, 18, 99, 1, -1, 63};
  for (int16_t sourceKey : keys) {
    talos_rt_assoc_key_v1 key{TALOS_RT_ASSOC_KEY_SIGNED,          0,   16,
                              {static_cast<uint16_t>(sourceKey)}, {0}, 0};
    uint64_t value = static_cast<uint64_t>(sourceKey + 1000);
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &key, &value, nullptr, 0, 0),
              TALOS_RT_OK);
  }
  EXPECT_EQ(talos_rt_v1_container_size(array), std::size(keys));

  talos_rt_assoc_key_v1 missing{TALOS_RT_ASSOC_KEY_SIGNED, 0, 16, {88}, {0}, 0};
  uint64_t value = UINT64_MAX;
  uint32_t present = 1;
  testing::internal::CaptureStderr();
  ASSERT_EQ(talos_rt_v1_assoc_read(array, &missing, &value, nullptr, &present),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_read(array, &missing, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(
      testing::internal::GetCapturedStderr(),
      "warning: <unknown>:0: reading nonexistent associative array entry\n");
  EXPECT_EQ(present, 0u);
  EXPECT_EQ(value, 0u);

  // A write that allocates the entry reads it without a warning (7.8.7).
  value = UINT64_MAX;
  testing::internal::CaptureStderr();
  ASSERT_EQ(talos_rt_v1_assoc_read_quiet(array, &missing, &value, sizeof(value),
                                         nullptr, 0, &present),
            TALOS_RT_OK);
  EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
  EXPECT_EQ(present, 0u);
  EXPECT_EQ(value, 0u);

  talos_rt_assoc_key_v1 existing{TALOS_RT_ASSOC_KEY_SIGNED, 0, 16, {7}, {0}, 0};
  testing::internal::CaptureStderr();
  ASSERT_EQ(
      talos_rt_v1_assoc_read(array, &existing, &value, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, 1007u);

  std::vector<int16_t> ordered;
  talos_rt_assoc_key_v1 cursor{};
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_assoc_first(lane, array, &cursor, &success),
            TALOS_RT_OK);
  while (success) {
    ordered.push_back(static_cast<int16_t>(cursor.value));
    ASSERT_EQ(talos_rt_v1_assoc_next(lane, array, &cursor, &success),
              TALOS_RT_OK);
  }
  EXPECT_EQ(ordered,
            (std::vector<int16_t>{-9, -3, -1, 1, 2, 7, 18, 40, 63, 99}));

  talos_rt_assoc_key_v1 removed{TALOS_RT_ASSOC_KEY_SIGNED,   0,   16,
                                {static_cast<uint16_t>(-3)}, {0}, 0};
  ASSERT_EQ(talos_rt_v1_assoc_delete(array, &removed), TALOS_RT_OK);
  uint32_t exists = 1;
  ASSERT_EQ(talos_rt_v1_assoc_exists(array, &removed, &exists), TALOS_RT_OK);
  EXPECT_EQ(exists, 0u);
  cursor = removed;
  ASSERT_EQ(talos_rt_v1_assoc_next(lane, array, &cursor, &success),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ(static_cast<int16_t>(cursor.value), -1);
  cursor = removed;
  ASSERT_EQ(talos_rt_v1_assoc_prev(lane, array, &cursor, &success),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ(static_cast<int16_t>(cursor.value), -9);

  talos_rt_object_v1 *copy = nullptr;
  ASSERT_EQ(talos_rt_v1_container_clone(lane, array, &copy), TALOS_RT_OK);
  talos_rt_gc_root_v1 copyRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &copyRoot, &copy), TALOS_RT_OK);
  talos_rt_assoc_key_v1 changed{TALOS_RT_ASSOC_KEY_SIGNED, 0, 16, {7}, {0}, 0};
  uint64_t replacement = 12345;
  ASSERT_EQ(
      talos_rt_v1_container_write_element(lane, copy, 0, &changed, &replacement, nullptr, 0, 0),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_read(array, &changed, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(value, 1007u);
  ASSERT_EQ(talos_rt_v1_assoc_read(copy, &changed, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(value, replacement);

  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &copyRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
}

// IEEE 1800-2023 7.9.4–7.9.5 (LRM lines 10380–10381 and 10396–10397)
// require the extrema. Once known, these queries can follow insertions
// without materializing an ordered index for all keys.
TEST_F(ManagedValueTest, AssociativeExtremaSurviveInsertionsWithoutSorting) {
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, UINT64_MAX), TALOS_RT_OK);
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_SIGNED, 16, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &array), TALOS_RT_OK);

  auto insert = [&](int16_t index) {
    talos_rt_assoc_key_v1 key{TALOS_RT_ASSOC_KEY_SIGNED,      0,   16,
                              {static_cast<uint16_t>(index)}, {0}, 0};
    uint64_t value = 0;
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &key, &value, nullptr, 0, 0),
              TALOS_RT_OK);
  };
  auto expectEnds = [&](int16_t first, int16_t last) {
    talos_rt_assoc_key_v1 cursor{};
    uint32_t success = 0;
    ASSERT_EQ(talos_rt_v1_assoc_first(lane, array, &cursor, &success),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_EQ(static_cast<int16_t>(cursor.value), first);
    ASSERT_EQ(talos_rt_v1_assoc_last(lane, array, &cursor, &success),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_EQ(static_cast<int16_t>(cursor.value), last);
  };
  insert(-2);
  insert(9);
  expectEnds(-2, 9);

  for (int16_t i = 10; i < 100; ++i)
    insert(i);
  insert(-400);
  insert(32767);

  auto expectNoAllocation = [&](int16_t first, int16_t last) {
    talos_rt_gc_statistics_v1 before{};
    ASSERT_EQ(talos_rt_v1_gc_statistics(context, &before), TALOS_RT_OK);
    expectEnds(first, last);
    talos_rt_gc_statistics_v1 after{};
    ASSERT_EQ(talos_rt_v1_gc_statistics(context, &after), TALOS_RT_OK);
    EXPECT_EQ(after.live_objects, before.live_objects);
  };
  expectNoAllocation(-400, 32767);

  talos_rt_assoc_key_v1 cursor{TALOS_RT_ASSOC_KEY_SIGNED,     0,   16,
                               {static_cast<uint16_t>(-400)}, {0}, 0};
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_assoc_next(lane, array, &cursor, &success),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ(static_cast<int16_t>(cursor.value), -2);

  cursor.value = static_cast<uint16_t>(-400);
  ASSERT_EQ(talos_rt_v1_assoc_delete(array, &cursor), TALOS_RT_OK);
  expectNoAllocation(-2, 32767);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

TEST_F(ManagedValueTest,
       WideIntegralAssociativeKeysPreserveBitsAndSignedOrder) {
  constexpr uint64_t width = 129;
  constexpr size_t bytes = 17;
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_SIGNED, width, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &array), TALOS_RT_OK);

  std::array<std::array<uint8_t, bytes>, 5> keys{};
  keys[0][16] = 1; // -2**128
  keys[1].fill(0xff);
  keys[1][16] = 1; // -1
  keys[3][8] = 1;  // 2**64
  keys[4].fill(0xff);
  keys[4][16] = 0; // 2**128 - 1
  for (size_t index = 0; index != keys.size(); ++index) {
    SCOPED_TRACE(index);
    talos_rt_assoc_key_v1 key{TALOS_RT_ASSOC_KEY_SIGNED, 0, width, {}, {}, 0};
    key.value_data = keys[index].data();
    uint64_t value = index + 100;
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &key, &value, nullptr, 0, 0),
              TALOS_RT_OK);
  }

  std::array<uint8_t, bytes> highKey{};
  highKey[8] = 1;
  talos_rt_assoc_key_v1 lookup{TALOS_RT_ASSOC_KEY_SIGNED, 0, width, {}, {}, 0};
  lookup.value_data = highKey.data();
  uint64_t value = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_assoc_read(array, &lookup, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, 103u);

  talos_rt_object_v1 *copy = nullptr;
  ASSERT_EQ(talos_rt_v1_container_clone(lane, array, &copy), TALOS_RT_OK);
  talos_rt_gc_root_v1 copyRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &copyRoot, &copy), TALOS_RT_OK);
  value = 0;
  ASSERT_EQ(talos_rt_v1_assoc_read(copy, &lookup, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, 103u);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &copyRoot), TALOS_RT_OK);

  talos_rt_object_v1 *path = nullptr;
  ASSERT_EQ(talos_rt_v1_reference_path_assoc_create(lane, array, &lookup,
                                                    nullptr, 0, 0, nullptr,
                                                    nullptr, 0, &path),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 pathRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &pathRoot, &path), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  uint64_t replacement = 909;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, path, &replacement, nullptr),
            TALOS_RT_OK);
  value = 0;
  ASSERT_EQ(talos_rt_v1_reference_path_load(path, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, replacement);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &pathRoot), TALOS_RT_OK);

  std::array<uint8_t, bytes> cursorBytes{};
  talos_rt_assoc_key_v1 cursor{TALOS_RT_ASSOC_KEY_SIGNED, 0, width, {}, {}, 0};
  cursor.value_data = cursorBytes.data();
  uint32_t success = 0;
  for (const auto &expected : keys) {
    ASSERT_EQ(talos_rt_v1_assoc_first(lane, array, &cursor, &success),
              TALOS_RT_OK);
    ASSERT_EQ(success, 1u);
    EXPECT_EQ(cursorBytes, expected);
    ASSERT_EQ(talos_rt_v1_assoc_delete(array, &cursor), TALOS_RT_OK);
  }
  EXPECT_EQ(talos_rt_v1_container_size(array), 0u);

  std::array<uint8_t, bytes> unknown{};
  unknown[16] = 0x80; // Padding above bit 128 is not part of the index.
  lookup.unknown_data = unknown.data();
  value = 77;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &lookup, &value, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(array), 1u);
  unknown[16] = 1; // Bit 128 is X/Z and therefore invalid.
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &lookup, &value, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(array), 1u);

  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

TEST_F(ManagedValueTest,
       AssociativeDefaultsTypedCreationCloneDeleteAndPatternFormatting) {
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create_typed(
                lane, wordElement.type_id, wordElement.kind, wordElement.flags,
                wordElement.value_size, wordElement.alignment,
                wordElement.bit_width, nullptr, 0, TALOS_RT_ASSOC_KEY_SIGNED,
                12, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &array), TALOS_RT_OK);

  uint64_t fallback = 77;
  ASSERT_EQ(talos_rt_v1_assoc_set_default_checked(lane, array, &fallback,
                                                  sizeof(fallback), nullptr, 0),
            TALOS_RT_OK);
  talos_rt_assoc_key_v1 missing{TALOS_RT_ASSOC_KEY_SIGNED, 0, 12, {3}, {0}, 0};
  uint64_t value = 0;
  uint32_t present = 1;
  ASSERT_EQ(talos_rt_v1_assoc_read_checked(array, &missing, &value,
                                           sizeof(value), nullptr, 0, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 0u);
  EXPECT_EQ(value, fallback);

  // IEEE 1800-2023 7.8.6: an X or Z key reads the user-specified default
  // without a warning.
  talos_rt_assoc_key_v1 unknownKey{
      TALOS_RT_ASSOC_KEY_SIGNED, 0, 12, {3}, {1}, 0};
  value = 0;
  present = 1;
  testing::internal::CaptureStderr();
  ASSERT_EQ(talos_rt_v1_assoc_read_checked(array, &unknownKey, &value,
                                           sizeof(value), nullptr, 0, &present),
            TALOS_RT_OK);
  EXPECT_EQ(testing::internal::GetCapturedStderr(), "");
  EXPECT_EQ(present, 0u);
  EXPECT_EQ(value, fallback);

  for (auto [keyValue, stored] : {std::pair<int16_t, uint64_t>{4, 9},
                                  std::pair<int16_t, uint64_t>{-2, 5}}) {
    talos_rt_assoc_key_v1 key{TALOS_RT_ASSOC_KEY_SIGNED,         0,   12,
                              {static_cast<uint16_t>(keyValue)}, {0}, 0};
    ASSERT_EQ(talos_rt_v1_container_write_element(
                  lane, array, 0, &key, &stored, nullptr, sizeof(stored),
                  TALOS_RT_CONTAINER_WRITE_CHECKED),
              TALOS_RT_OK);
  }
  talos_rt_arg_v1 argument{TALOS_RT_ARG_MANAGED_CONTAINER, 0, 0, &array,
                           nullptr};
  talos_rt_format_env_v1 environment{};
  environment.time_multiplier = 1;
  talos_rt_buffer_v1 output{};
  ASSERT_EQ(
      talos_rt_v1_format(context, "%p", 2, &argument, 1, &environment, &output),
      TALOS_RT_OK);
  EXPECT_EQ(
      std::string(reinterpret_cast<const char *>(output.data), output.size),
      "'{-2:5, 4:9}");
  talos_rt_v1_buffer_release(&output);

  talos_rt_object_v1 *copy = nullptr;
  ASSERT_EQ(talos_rt_v1_container_clone(lane, array, &copy), TALOS_RT_OK);
  talos_rt_gc_root_v1 copyRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &copyRoot, &copy), TALOS_RT_OK);
  value = 0;
  ASSERT_EQ(talos_rt_v1_assoc_read(copy, &missing, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(value, fallback);

  talos_rt_assoc_key_v1 explicitKey{
      TALOS_RT_ASSOC_KEY_SIGNED, 0, 12, {4}, {0}, 0};
  ASSERT_EQ(talos_rt_v1_assoc_delete(copy, &explicitKey), TALOS_RT_OK);
  value = 0;
  ASSERT_EQ(talos_rt_v1_assoc_read(copy, &missing, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(value, fallback);
  // IEEE 1800-2023 7.9.2 and 7.9.11: delete() removes the elements but not
  // the default.
  ASSERT_EQ(talos_rt_v1_container_delete(copy), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(copy), 0u);
  value = UINT64_MAX;
  ASSERT_EQ(
      talos_rt_v1_assoc_read(copy, &explicitKey, &value, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(present, 0u);
  EXPECT_EQ(value, fallback);

  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &copyRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

TEST_F(ManagedValueTest,
       AssociativeManagedDefaultRemainsRootedDuringPublication) {
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1), TALOS_RT_OK);
  talos_rt_object_v1 *inner = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &wordElement, 1, &inner),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 innerRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &innerRoot, &inner), TALOS_RT_OK);
  uint64_t stored = 91;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, inner, 0, nullptr, &stored, nullptr, 0, 0),
            TALOS_RT_OK);

  talos_rt_object_v1 *outer = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &containerElement,
                                     TALOS_RT_ASSOC_KEY_UNSIGNED, 32, &outer),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 outerRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &outerRoot, &outer), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_set_default(lane, outer, &inner, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &outerRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &innerRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &outerRoot, &outer), TALOS_RT_OK);
  inner = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);

  talos_rt_assoc_key_v1 missing{
      TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 32, {17}, {0}, 0};
  talos_rt_object_v1 *fallback = nullptr;
  uint32_t present = 1;
  ASSERT_EQ(
      talos_rt_v1_assoc_read(outer, &missing, &fallback, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(present, 0u);
  ASSERT_NE(fallback, nullptr);
  uint64_t value = 0;
  ASSERT_EQ(talos_rt_v1_container_read(fallback, 0, &value, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(value, stored);

  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &outerRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, AssociativeSlotsPreserveAlignmentForByteElements) {
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &byteElement,
                                     TALOS_RT_ASSOC_KEY_UNSIGNED, 32, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &array), TALOS_RT_OK);
  for (uint64_t index = 0; index != 40; ++index) {
    talos_rt_assoc_key_v1 key{
        TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 32, {index * 17}, {0}, 0};
    uint8_t value = static_cast<uint8_t>(index + 1);
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &key, &value, nullptr, 0, 0),
              TALOS_RT_OK);
  }
  for (uint64_t index = 0; index != 40; ++index) {
    talos_rt_assoc_key_v1 key{
        TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 32, {index * 17}, {0}, 0};
    uint8_t value = 0;
    uint32_t present = 0;
    ASSERT_EQ(talos_rt_v1_assoc_read(array, &key, &value, nullptr, &present),
              TALOS_RT_OK);
    EXPECT_EQ(present, 1u);
    EXPECT_EQ(value, static_cast<uint8_t>(index + 1));
  }
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, AssociativeStringKeysRemainTracedByValue) {
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1), TALOS_RT_OK);
  talos_rt_string_v1 keyText = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "alpha", 5, &keyText), TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 keyRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &keyRoot, &keyText),
            TALOS_RT_OK);
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_STRING, 0, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 arrayRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  talos_rt_assoc_key_v1 key{TALOS_RT_ASSOC_KEY_STRING, 0, 0, {0}, {0}, keyText};
  uint64_t stored = 55;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &key, &stored, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &keyRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  keyText = 0;
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);

  talos_rt_string_v1 equivalent = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "alpha", 5, &equivalent),
            TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 equivalentRoot{};
  ASSERT_EQ(
      talos_rt_v1_gc_managed_root_push(lane, &equivalentRoot, &equivalent),
      TALOS_RT_OK);
  key.string = equivalent;
  uint64_t value = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_assoc_read(array, &key, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, stored);

  talos_rt_assoc_key_v1 cursor{};
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_assoc_first(lane, array, &cursor, &success),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ(talos_rt_v1_string_compare(cursor.string, equivalent), 0);
  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &equivalentRoot),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, AssociativeTraversalRootsStringCursorDuringRebuild) {
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1), TALOS_RT_OK);
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_STRING, 0, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 arrayRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);

  for (const char *text : {"alpha", "charlie"}) {
    talos_rt_string_v1 keyString = 0;
    ASSERT_EQ(
        talos_rt_v1_string_create(lane, text, std::strlen(text), &keyString),
        TALOS_RT_OK);
    talos_rt_gc_managed_root_v1 keyRoot{};
    ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &keyRoot, &keyString),
              TALOS_RT_OK);
    talos_rt_assoc_key_v1 key{
        TALOS_RT_ASSOC_KEY_STRING, 0, 0, {0}, {0}, keyString};
    uint64_t value = std::strlen(text);
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &key, &value, nullptr, 0, 0),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &keyRoot), TALOS_RT_OK);
  }

  talos_rt_string_v1 cursorString = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "bravo", 5, &cursorString),
            TALOS_RT_OK);
  talos_rt_assoc_key_v1 cursor{
      TALOS_RT_ASSOC_KEY_STRING, 0, 0, {0}, {0}, cursorString};
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_assoc_next(lane, array, &cursor, &success),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  const char *bytes = nullptr;
  uint64_t size = 0;
  char scratch[8];
  ASSERT_EQ(talos_rt_v1_string_view(cursor.string, scratch, &bytes, &size),
            TALOS_RT_OK);
  EXPECT_EQ(std::string(bytes, size), "charlie");
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, ManagedWritesRejectCrossContextHandles) {
  talos_rt_object_v1 *values = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &stringElement, 1, &values),
            TALOS_RT_OK);
  talos_rt_object_v1 *keys = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_STRING, 0, &keys),
            TALOS_RT_OK);

  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  talos_rt_context *foreignContext = nullptr;
  talos_rt_gc_lane_v1 *foreignLane = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create(&foreignContext), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_create(foreignContext, &foreignLane),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(foreignLane), TALOS_RT_OK);
  talos_rt_string_v1 foreignString = 0;
  ASSERT_EQ(
      talos_rt_v1_string_create(foreignLane, "foreign!", 8, &foreignString),
      TALOS_RT_OK);
  talos_rt_object_v1 *foreignArray = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(foreignLane, &wordElement, 1,
                                             &foreignArray),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(foreignLane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);

  EXPECT_EQ(
      talos_rt_v1_container_write_element(lane, values, 0, nullptr, &foreignString, nullptr, 0, 0),
      TALOS_RT_INVALID_HANDLE);
  talos_rt_assoc_key_v1 key{
      TALOS_RT_ASSOC_KEY_STRING, 0, 0, {0}, {0}, foreignString};
  uint64_t value = 1;
  EXPECT_EQ(talos_rt_v1_container_write_element(lane, keys, 0, &key, &value, nullptr, 0, 0),
            TALOS_RT_INVALID_HANDLE);
  talos_rt_object_v1 *clone = nullptr;
  EXPECT_EQ(talos_rt_v1_container_clone(lane, foreignArray, &clone),
            TALOS_RT_INVALID_HANDLE);
  EXPECT_EQ(talos_rt_v1_dynamic_array_resize(lane, foreignArray, 2),
            TALOS_RT_INVALID_HANDLE);

  EXPECT_EQ(talos_rt_v1_gc_lane_destroy(foreignLane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(foreignContext);
}

TEST_F(ManagedValueTest, RealReferencePathsPreservePrecisionAndPayloads) {
  for (uint64_t size : {sizeof(float), sizeof(double)}) {
    const uint64_t width = size * 8;
    const talos_rt_element_type_v1 element{TALOS_RT_VERSION,
                                           TALOS_RT_ELEMENT_REAL,
                                           910 + size,
                                           0,
                                           0,
                                           size,
                                           size,
                                           width,
                                           nullptr,
                                           nullptr};
    talos_rt_object_v1 *array = nullptr;
    ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &element, 1, &array),
              TALOS_RT_OK);
    talos_rt_gc_root_v1 arrayRoot{};
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
    std::array<uint8_t, sizeof(double)> bits{};
    bits[size - 1] = 0x80;
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, nullptr, bits.data(), nullptr, 0, 0),
              TALOS_RT_OK);
    talos_rt_object_v1 *path = nullptr;
    ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                  lane, array, 0, nullptr, 0, 0, nullptr, nullptr, 0, &path),
              TALOS_RT_OK);
    talos_rt_gc_root_v1 pathRoot{};
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &pathRoot, &path), TALOS_RT_OK);
    std::array<uint8_t, 16> loaded;
    loaded.fill(0x5a);
    ASSERT_EQ(talos_rt_v1_argument_ref_load(context, nullptr, nullptr, 0, path,
                                            0, 2, width, size, 0, 0,
                                            loaded.data(), nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(std::memcmp(loaded.data(), bits.data(), size), 0);
    for (size_t index = size; index != loaded.size(); ++index)
      EXPECT_EQ(loaded[index], 0x5a);
    loaded.fill(0x5a);
    EXPECT_EQ(talos_rt_v1_argument_ref_load(context, nullptr, nullptr, 0, path,
                                            0, 2, width == 32 ? 64 : 32, size,
                                            0, 0, loaded.data(), nullptr),
              TALOS_RT_ARGUMENT_MISMATCH);
    for (size_t index = 0; index != loaded.size(); ++index)
      EXPECT_EQ(loaded[index], index < size ? 0 : 0x5a);
    const uint32_t shortNaN = 0x7fc12345;
    const uint64_t realNaN = UINT64_C(0x7ff81234deadbeef);
    if (size == sizeof(float))
      std::memcpy(bits.data(), &shortNaN, size);
    else
      std::memcpy(bits.data(), &realNaN, size);
    ASSERT_EQ(
        talos_rt_v1_reference_path_store(lane, path, bits.data(), nullptr),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_argument_ref_load(context, nullptr, nullptr, 0, path,
                                            0, 2, width, size, 0, 0,
                                            loaded.data(), nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(std::memcmp(loaded.data(), bits.data(), size), 0);
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &pathRoot), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
  }
}

TEST_F(ManagedValueTest, ReferencePathsResolveAgainAfterContainerMutation) {
  talos_rt_object_v1 *queue = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 queueRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &queueRoot, &queue), TALOS_RT_OK);
  talos_rt_object_v1 *path = nullptr;
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, queue, 0, nullptr, 0, 0, nullptr, nullptr, 0, &path),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 pathRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &pathRoot, &path), TALOS_RT_OK);
  uint64_t value = 41;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, path, &value, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(queue), 1u);
  uint32_t present = 0;
  value = 0;
  ASSERT_EQ(talos_rt_v1_reference_path_load(path, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, 41u);
  uint8_t stateValue[8]{};
  uint8_t stateUnknown[8]{};
  EXPECT_EQ(talos_rt_v1_argument_ref_load(context, stateValue, stateUnknown, 64,
                                          path, 0, 2, 32, sizeof(value), 0, 0,
                                          &value, nullptr),
            TALOS_RT_ARGUMENT_MISMATCH);
  EXPECT_EQ(talos_rt_v1_argument_ref_load(context, stateValue, stateUnknown, 64,
                                          path, 0, 2, 64, sizeof(value), 0, 1,
                                          &value, nullptr),
            TALOS_RT_ARGUMENT_MISMATCH);

  for (uint64_t next = 0; next != 20; ++next)
    ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &next, nullptr),
              TALOS_RT_OK);
  value = 77;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, path, &value, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_read(queue, 0, &value, nullptr), TALOS_RT_OK);
  EXPECT_EQ(value, 77u);

  // IEEE 1800-2017 7.10.3 preserves the identity of every queue element that
  // survives a method update, including insertions and ordering-method swaps.
  uint64_t front = 100;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 1, &front, nullptr),
            TALOS_RT_OK);
  value = 78;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, path, &value, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_read(queue, 1, &value, nullptr), TALOS_RT_OK);
  EXPECT_EQ(value, 78u);

  ASSERT_EQ(talos_rt_v1_container_swap(queue, 1, 5), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  value = 79;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, path, &value, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_read(queue, 5, &value, nullptr), TALOS_RT_OK);
  EXPECT_EQ(value, 79u);

  ASSERT_EQ(talos_rt_v1_queue_delete_index(queue, 5), TALOS_RT_OK);
  value = 80;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, path, &value, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_reference_path_load(path, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, 80u);
  for (uint64_t index = 0; index != talos_rt_v1_container_size(queue);
       ++index) {
    value = 0;
    ASSERT_EQ(talos_rt_v1_container_read(queue, index, &value, nullptr),
              TALOS_RT_OK);
    EXPECT_NE(value, 80u);
  }

  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &pathRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &queueRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, RepeatedCapturesShareStorageAfterQueueRemoval) {
  talos_rt_object_v1 *queue = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 queueRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &queueRoot, &queue), TALOS_RT_OK);
  uint64_t value = 41;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &value, nullptr),
            TALOS_RT_OK);
  talos_rt_object_v1 *path = nullptr;
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, queue, 0, nullptr, 0, 0, nullptr, nullptr, 0, &path),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 pathRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &pathRoot, &path), TALOS_RT_OK);
  talos_rt_object_v1 *alias = nullptr;
  for (unsigned capture = 0; capture != 32; ++capture) {
    ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                  lane, queue, 0, nullptr, 0, 0, nullptr, nullptr, 0, &alias),
              TALOS_RT_OK);
    EXPECT_EQ(alias, path); // Repeated captures allocate one element snapshot.
  }
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 1, &value, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, queue, 1, nullptr, 0, 0, nullptr, nullptr, 0, &alias),
            TALOS_RT_OK);
  EXPECT_EQ(alias, path);
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_queue_pop(queue, 0, &value, nullptr, &present),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  value = 99;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, alias, &value, nullptr),
            TALOS_RT_OK);
  value = 0;
  ASSERT_EQ(talos_rt_v1_reference_path_load(path, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(value, 99u);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &pathRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &queueRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, EqualAssociativeKeysShareOnlyTheLiveCapture) {
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_STRING, 0, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 arrayRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  constexpr char text[] = "equal keys with distinct non-interned storage";
  talos_rt_string_v1 keys[2] = {};
  talos_rt_object_v1 *paths[2] = {};
  for (unsigned index = 0; index != 2; ++index) {
    ASSERT_EQ(
        talos_rt_v1_string_create(lane, text, sizeof(text) - 1, &keys[index]),
        TALOS_RT_OK);
    talos_rt_assoc_key_v1 key{};
    key.kind = TALOS_RT_ASSOC_KEY_STRING;
    key.string = keys[index];
    ASSERT_EQ(talos_rt_v1_reference_path_assoc_create(
                  lane, array, &key, nullptr, 0, 0, nullptr, nullptr, 0,
                  &paths[index]),
              TALOS_RT_OK);
  }
  EXPECT_EQ(paths[0], paths[1]);
  talos_rt_gc_root_v1 pathRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &pathRoot, &paths[0]), TALOS_RT_OK);
  uint64_t value = 41;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, paths[0], &value, nullptr),
            TALOS_RT_OK);
  talos_rt_assoc_key_v1 key{};
  key.kind = TALOS_RT_ASSOC_KEY_STRING;
  key.string = keys[0];
  ASSERT_EQ(talos_rt_v1_assoc_delete(array, &key), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  value = 99;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, paths[1], &value, nullptr),
            TALOS_RT_OK);
  uint32_t present = 0;
  value = 0;
  ASSERT_EQ(
      talos_rt_v1_reference_path_load(paths[0], &value, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(value, 99u);
  talos_rt_object_v1 *fresh = nullptr;
  ASSERT_EQ(talos_rt_v1_reference_path_assoc_create(
                lane, array, &key, nullptr, 0, 0, nullptr, nullptr, 0, &fresh),
            TALOS_RT_OK);
  EXPECT_NE(fresh, paths[0]);
  value = 1;
  ASSERT_EQ(talos_rt_v1_reference_path_load(fresh, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(value, 0u);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &pathRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, AggregateReferencesAcceptPartialFinalBytes) {
  const talos_rt_element_type_v1 element{TALOS_RT_VERSION,
                                         TALOS_RT_ELEMENT_AGGREGATE,
                                         9400,
                                         TALOS_RT_ELEMENT_FOUR_STATE,
                                         0,
                                         6,
                                         1,
                                         48,
                                         nullptr,
                                         nullptr};
  talos_rt_object_v1 *array = nullptr, *path = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &element, 1, &array),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, array, 0, nullptr, 0, 0, nullptr, nullptr, 0, &path),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_reference_path_shape(path, 6, 42, 1, 0), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_reference_path_shape(path, 6, 40, 1, 0),
            TALOS_RT_ARGUMENT_MISMATCH);
  EXPECT_EQ(talos_rt_reference_path_shape(path, 6, 49, 1, 0),
            TALOS_RT_ARGUMENT_MISMATCH);
  EXPECT_EQ(talos_rt_reference_path_shape(path, 6, 42, 0, 0),
            TALOS_RT_ARGUMENT_MISMATCH);
}

TEST_F(ManagedValueTest, PackedWindowStopsAtEachElementBoundary) {
  talos_rt_object_v1 *array = nullptr, *element = nullptr, *part = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &logicElement, 1, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 arrayRoot{}, elementRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, array, 0, nullptr, 0, 0, nullptr, nullptr, 0, &element),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &elementRoot, &element),
            TALOS_RT_OK);

  // Write two 3-bit windows at [-1 +: 3] and [3 +: 3] of a 4-bit value.
  // Bit 2 stays unknown. The source bit below the low end is discarded.
  uint8_t bits = 0, unknown = 15;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, nullptr, &bits,
                                                &unknown, 0, 0),
            TALOS_RT_OK);
  for (int low : {-1, 3}) {
    ASSERT_EQ(talos_rt_v1_reference_path_aggregate_element_create(
                  lane, element, 0, 2, nullptr, nullptr, 0, low, 0, 3, 1, 4, 1,
                  1, 9303, TALOS_RT_ELEMENT_LOGIC, TALOS_RT_ELEMENT_FOUR_STATE,
                  1, 1, 3, nullptr, 0, &part),
              TALOS_RT_OK);
    bits = 5;
    unknown = 2;
    uint64_t epoch = talos_rt_v1_container_epoch(array);
    for (unsigned repeat = 0; repeat < 2; ++repeat) {
      ASSERT_EQ(talos_rt_v1_reference_path_store(lane, part, &bits, &unknown),
                TALOS_RT_OK);
      EXPECT_EQ(talos_rt_v1_container_epoch(array), epoch + 1);
    }
  }
  ASSERT_EQ(talos_rt_v1_container_read(array, 0, &bits, &unknown), TALOS_RT_OK);
  EXPECT_EQ(bits, 10u);
  EXPECT_EQ(unknown, 5u);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &elementRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, PostponedStoreReachesAnElementOfALocalArray) {
  // What $strobe calls can write an element of its own array through a ref
  // argument (IEEE 1800-2023 4.4.2.9, 13.5.2). A variable stays refused.
  ManagedExecutionScope scope(context);
  talos_rt_gc_lane_v1 *lane = scope.getLane();
  ASSERT_NE(lane, nullptr);
  talos_rt_object_v1 *array = nullptr, *element = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &logicElement, 1, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 arrayRoot{}, elementRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  // The automatic variable that holds the array.
  uint8_t word[8];
  const talos_rt_managed_word_v1 held =
      talos_rt_managed_word_from_object(array);
  std::memcpy(word, &held, sizeof(held));
  uint64_t variable = UINT64_MAX;
  ASSERT_EQ(
      talos_rt_v1_native_state_alloc(context, 64, word, nullptr, &variable),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, array, 0, nullptr, variable, 0, word, word, 64, &element),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &elementRoot, &element),
            TALOS_RT_OK);
  const uint32_t region = context->activeExecRegion;
  context->activeExecRegion = TALOS_RT_REGION_POSTPONED;
  uint8_t bits = 5, unknown = 2;
  EXPECT_EQ(talos_rt_v1_argument_ref_store(
                context, nullptr, nullptr, 0, element, 0, 2, 4, 1, 1,
                TALOS_RT_ARGUMENT_VALUE_BITS, &bits, &unknown),
            TALOS_RT_OK);
  EXPECT_EQ(context->schedulerStatus, TALOS_RT_OK);
  uint8_t state = 0, stateUnknown = 0;
  EXPECT_EQ(talos_rt_v1_argument_ref_store(
                context, &state, &stateUnknown, 8, nullptr, 0, 0, 4, 1, 1,
                TALOS_RT_ARGUMENT_VALUE_BITS, &bits, &unknown),
            TALOS_RT_INVALID_LIFECYCLE);
  context->schedulerStatus = TALOS_RT_OK;
  context->activeExecRegion = region;
  bits = unknown = 0;
  ASSERT_EQ(talos_rt_v1_container_read(array, 0, &bits, &unknown), TALOS_RT_OK);
  EXPECT_EQ(bits, 5u);
  EXPECT_EQ(unknown, 2u);
  EXPECT_EQ(talos_rt_v1_native_state_release(context, variable, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &elementRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, PostponedStoreReachesAPropertyOfAnOwnObject) {
  // An evaluation of $strobe can write the properties of the class objects
  // that it makes, but not those of others (IEEE 1800-2023 4.4.2.9, 8.12).
  ManagedExecutionScope scope(context);
  talos_rt_gc_lane_v1 *lane = scope.getLane();
  ASSERT_NE(lane, nullptr);
  talos_rt_class_descriptor_v1 descriptor{};
  descriptor.version = TALOS_RT_VERSION;
  descriptor.class_id = 9101;
  descriptor.instance_size = 2 * sizeof(void *);
  descriptor.instance_alignment = alignof(void *);
  talos_rt_object_v1 *objects[3] = {};
  talos_rt_gc_root_v1 roots[3] = {};
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descriptor, &objects[0]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[0], &objects[0]),
            TALOS_RT_OK);
  const uint32_t region = context->activeExecRegion;
  context->activeExecRegion = TALOS_RT_REGION_POSTPONED;
  ManagedReadFrame report(context);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &descriptor, &objects[1]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[1], &objects[1]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_shallow_copy(lane, &descriptor, objects[0],
                                            &objects[2]),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[2], &objects[2]),
            TALOS_RT_OK);
  constexpr const char *message = "function 'f' changes object property 'x' "
                                  "of the design during $strobe";
  auto check = [&](unsigned i) {
    return talos_rt_v1_check_postponed(context, objects[i], 8, 1, message);
  };
  // A null reference marks an unselected owner at a join.
  EXPECT_EQ(
      talos_rt_v1_check_postponed(context, nullptr, UINT64_MAX, 0, message),
      TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_check_postponed(context, nullptr, 0, 0, message),
            TALOS_RT_INVALID_LIFECYCLE);
  context->schedulerStatus = TALOS_RT_OK;
  EXPECT_EQ(check(1), TALOS_RT_OK);
  EXPECT_EQ(check(2), TALOS_RT_OK);
  {
    ManagedReadFrame nested(context);
    EXPECT_EQ(check(1), TALOS_RT_INVALID_LIFECYCLE);
    context->schedulerStatus = TALOS_RT_OK;
    EXPECT_TRUE(talos_rt_refers_to_design(context, objects[2], 8, 1));
  }
  EXPECT_EQ(check(1), TALOS_RT_OK);
  EXPECT_EQ(check(0), TALOS_RT_INVALID_LIFECYCLE);
  talos_rt_buffer_v1 error{};
  ASSERT_EQ(talos_rt_v1_last_error(context, &error), TALOS_RT_OK);
  EXPECT_EQ(std::string(reinterpret_cast<const char *>(error.data), error.size),
            message);
  talos_rt_v1_buffer_release(&error);
  context->schedulerStatus = TALOS_RT_OK;
  context->activeExecRegion = region;
  EXPECT_EQ(check(0), TALOS_RT_OK);
  for (int index = 2; index >= 0; --index)
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[index]), TALOS_RT_OK);
}

TEST(PostponedChangeTest, PathStoreLeavesAStaticArray) {
  // The array belongs to a variable of the design, so $strobe can't change an
  // element of it (IEEE 1800-2023 4.4.2.9).
  talos_rt_execution_descriptor_v1 execution{};
  execution.version = TALOS_RT_VERSION;
  execution.state_bit_count = 64;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  {
    ManagedExecutionScope scope(context);
    talos_rt_gc_lane_v1 *lane = scope.getLane();
    ASSERT_NE(lane, nullptr);
    const talos_rt_element_type_v1 byte{
        TALOS_RT_VERSION, TALOS_RT_ELEMENT_BITS, 4, 0, 0, 1, 1, 8, nullptr,
        nullptr};
    talos_rt_object_v1 *array = nullptr, *element = nullptr;
    ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &byte, 1, &array),
              TALOS_RT_OK);
    talos_rt_gc_root_v1 arrayRoot{}, elementRoot{};
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
    uint8_t value[8]{}, unknown[8]{};
    const talos_rt_managed_word_v1 held =
        talos_rt_managed_word_from_object(array);
    std::memcpy(value, &held, sizeof(held));
    ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 64),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_native_state_sync(context, value, unknown, 64),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                  lane, array, 0, nullptr,
                  talos_rt_v1_native_state_static_handle(1), 0, value, unknown,
                  64, &element),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &elementRoot, &element),
              TALOS_RT_OK);
    const uint32_t region = context->activeExecRegion;
    context->activeExecRegion = TALOS_RT_REGION_POSTPONED;
    uint8_t bits = 37;
    EXPECT_EQ(talos_rt_v1_argument_ref_store(
                  context, nullptr, nullptr, 0, element, 0, 2, 8, 1, 0,
                  TALOS_RT_ARGUMENT_VALUE_BITS, &bits, nullptr),
              TALOS_RT_INVALID_LIFECYCLE);
    talos_rt_buffer_v1 message{};
    ASSERT_EQ(talos_rt_v1_last_error(context, &message), TALOS_RT_OK);
    EXPECT_EQ(
        std::string(reinterpret_cast<const char *>(message.data), message.size),
        "Postponed evaluation changes an array of the design");
    talos_rt_v1_buffer_release(&message);
    context->schedulerStatus = TALOS_RT_OK;
    context->activeExecRegion = region;
    ASSERT_EQ(talos_rt_v1_container_read(array, 0, &bits, nullptr),
              TALOS_RT_OK);
    EXPECT_EQ(bits, 0u);
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &elementRoot), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
  }
  talos_rt_v1_context_destroy(context);
}

TEST_F(ManagedValueTest, MemberStoresAdvanceOnlyOnChangedBits) {
  // A window that ends at a traced word is plain. A window extending into
  // that word needs the full store's validation.
  const talos_rt_trace_entry_v1 slot{
      8, 0, 1, TALOS_RT_TRACE_STRONG, TALOS_RT_MANAGED_SLOT_STRING, nullptr};
  const talos_rt_trace_layout_v1 trace{TALOS_RT_VERSION, 0, 16, 8, &slot, 1};
  using talos::runtime_detail::layoutOverlapsHandle;
  EXPECT_FALSE(layoutOverlapsHandle(&trace, 0, 0, 8));
  EXPECT_TRUE(layoutOverlapsHandle(&trace, 0, 7, 2));
  const talos_rt_element_type_v1 record{TALOS_RT_VERSION,
                                        TALOS_RT_ELEMENT_AGGREGATE,
                                        9350,
                                        0,
                                        0,
                                        16,
                                        8,
                                        128,
                                        &trace,
                                        nullptr};
  talos_rt_assoc_key_v1 key{};
  key.kind = TALOS_RT_ASSOC_KEY_UNSIGNED;
  key.width = 32;
  key.value = 5;
  for (int kind = 0; kind != 3; ++kind) {
    talos_rt_object_v1 *array = nullptr, *entry = nullptr, *member = nullptr;
    talos_rt_gc_root_v1 roots[3]{};
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[0], &array), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[1], &entry), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[2], &member), TALOS_RT_OK);
    if (kind == 0)
      ASSERT_EQ(talos_rt_v1_queue_create(lane, &record, UINT64_MAX, &array),
                TALOS_RT_OK);
    else if (kind == 1)
      ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &record, 1, &array),
                TALOS_RT_OK);
    else
      ASSERT_EQ(talos_rt_v1_assoc_create(lane, &record, key.kind, 32, &array),
                TALOS_RT_OK);
    uint64_t words[2]{};
    ASSERT_EQ(talos_rt_v1_string_create(lane, "s", 1, &words[1]), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0,
                                                  kind == 2 ? &key : nullptr,
                                                  words, nullptr, 0, 0),
              TALOS_RT_OK);
    if (kind == 2)
      ASSERT_EQ(talos_rt_v1_reference_path_assoc_create(lane, array, &key,
                                                        nullptr, 0, 0, nullptr,
                                                        nullptr, 0, &entry),
                TALOS_RT_OK);
    else
      ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                    lane, array, 0, nullptr, 0, 0, nullptr, nullptr, 0, &entry),
                TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_reference_path_aggregate_element_create(
                  lane, entry, 0, 2, nullptr, nullptr, 0, 0, 0, 1, 64, 128, 16,
                  0, 9351, TALOS_RT_ELEMENT_REAL, 0, 8, 8, 64, nullptr, 0,
                  &member),
              TALOS_RT_OK);
    uint64_t epoch = talos_rt_v1_container_epoch(array);
    uint64_t nan = UINT64_C(0x7ff8000000000005);
    uint64_t sign = UINT64_C(1) << 63;
    for (uint64_t value : {sign, sign, nan, nan, nan + 1, uint64_t{0}}) {
      ASSERT_EQ(talos_rt_v1_reference_path_store(lane, member, &value, nullptr),
                TALOS_RT_OK);
      epoch += words[0] != value;
      words[0] = value;
      EXPECT_EQ(talos_rt_v1_container_epoch(array), epoch);
      uint64_t actual[2]{};
      uint32_t present = 0;
      ASSERT_EQ(
          talos_rt_v1_reference_path_load(entry, actual, nullptr, &present),
          TALOS_RT_OK);
      EXPECT_EQ(present, 1u);
      EXPECT_EQ(actual[0], value);
      EXPECT_EQ(actual[1], words[1]);
    }
    for (int i = 2; i >= 0; --i)
      ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
  }
}

TEST_F(ManagedValueTest, AggregateWindowsPreservePlanesAndDetachedAliases) {
  const talos_rt_element_type_v1 recordElement{TALOS_RT_VERSION,
                                               TALOS_RT_ELEMENT_AGGREGATE,
                                               9300,
                                               TALOS_RT_ELEMENT_FOUR_STATE,
                                               0,
                                               8,
                                               1,
                                               64,
                                               nullptr,
                                               nullptr};
  talos_rt_object_v1 *queue = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &recordElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 queueRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &queueRoot, &queue), TALOS_RT_OK);
  uint64_t original = UINT64_C(0x12345678abcd9876);
  uint64_t unknown = UINT64_C(0x5555555555555555);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &original, &unknown),
            TALOS_RT_OK);
  talos_rt_object_v1 *parent = nullptr;
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, queue, 0, nullptr, 0, 0, nullptr, nullptr, 0, &parent),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 parentRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &parentRoot, &parent), TALOS_RT_OK);
  talos_rt_object_v1 *views[2] = {};
  talos_rt_gc_root_v1 viewRoots[2] = {};
  for (unsigned index = 0; index != 2; ++index) {
    ASSERT_EQ(talos_rt_v1_reference_path_aggregate_element_create(
                  lane, parent, 0, 2, nullptr, nullptr, 0, 5, 0, 63, 1, 64, 8,
                  1, 9301, TALOS_RT_ELEMENT_BITS, 0, 1, 1, 7, nullptr, 0,
                  &views[index]),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &viewRoots[index], &views[index]),
              TALOS_RT_OK);
  }
  uint8_t selected = 0x65;
  ASSERT_EQ(
      talos_rt_v1_reference_path_store(lane, views[0], &selected, nullptr),
      TALOS_RT_OK);
  uint64_t actual = 0, actualUnknown = 0;
  ASSERT_EQ(talos_rt_v1_container_read(queue, 0, &actual, &actualUnknown),
            TALOS_RT_OK);
  uint64_t mask = UINT64_C(0x7f) << 5;
  EXPECT_EQ(actual, (original & ~mask) | (uint64_t{selected} << 5));
  EXPECT_EQ(actualUnknown, unknown & ~mask);
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_queue_pop(queue, 0, &actual, &actualUnknown, &present),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  selected = 0x36;
  ASSERT_EQ(
      talos_rt_v1_reference_path_store(lane, views[0], &selected, nullptr),
      TALOS_RT_OK);
  selected = 0;
  ASSERT_EQ(
      talos_rt_v1_reference_path_load(views[1], &selected, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(selected, 0x36);
  for (unsigned index = 2; index != 0; --index)
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &viewRoots[index - 1]),
              TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &parentRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &queueRoot), TALOS_RT_OK);
}

// Equality-plan records for element-keyed associative arrays.
std::array<uint64_t, 4> keyPlanRecord(uint32_t opcode, uint64_t offset,
                                      uint64_t operand0 = 0,
                                      uint64_t operand1 = 0,
                                      uint64_t body = 0) {
  return {uint64_t{opcode} | (body << 32), offset, operand0, operand1};
}

std::vector<uint8_t>
keyPlanBytes(std::initializer_list<std::array<uint64_t, 4>> records) {
  std::vector<uint64_t> words{
      uint64_t{TALOS_RT_ASSOC_KEY_PLAN_MAGIC} |
          (uint64_t{TALOS_RT_ASSOC_KEY_PLAN_VERSION} << 32),
      records.size()};
  for (const auto &record : records)
    words.insert(words.end(), record.begin(), record.end());
  std::vector<uint8_t> bytes(words.size() * sizeof(uint64_t));
  for (size_t word = 0; word != words.size(); ++word)
    for (unsigned byte = 0; byte != 8; ++byte)
      bytes[word * 8 + byte] = static_cast<uint8_t>(words[word] >> (byte * 8));
  return bytes;
}

// struct { logic [3:0] l; string s; }: l in bits 0..3, s in the word at
// byte 8. Bits 4..63 are padding.
constexpr uint64_t structKeyTypeID = 900;
const talos_rt_element_trace_slot_v1 structKeyTrace{
    8, TALOS_RT_MANAGED_SLOT_STRING, 0};

talos_rt_status createStructKeyed(talos_rt_gc_lane_v1 *lane,
                                  const std::vector<uint8_t> &plan,
                                  talos_rt_object_v1 **array) {
  return talos_rt_v1_assoc_create_element_keyed(
      lane, wordElement.type_id, wordElement.kind, wordElement.flags,
      wordElement.value_size, wordElement.alignment, wordElement.bit_width,
      nullptr, 0, structKeyTypeID, TALOS_RT_ELEMENT_AGGREGATE,
      TALOS_RT_ELEMENT_FOUR_STATE, 16, 1, 128, &structKeyTrace, 1, plan.data(),
      plan.size(), array);
}

const std::vector<uint8_t> structKeyPlan =
    keyPlanBytes({keyPlanRecord(TALOS_RT_ASSOC_KEY_PLAN_BITS, 0, 4, 1),
                  keyPlanRecord(TALOS_RT_ASSOC_KEY_PLAN_STRING, 64)});

struct StructKey {
  std::array<uint8_t, 16> value{};
  std::array<uint8_t, 16> unknown{};
  talos_rt_assoc_key_v1 key{};

  StructKey(uint8_t bits, talos_rt_string_v1 string) {
    value[0] = bits;
    std::memcpy(value.data() + 8, &string, sizeof(string));
    key.kind = TALOS_RT_ASSOC_KEY_ELEMENT;
    key.width = 128;
    key.value_data = value.data();
    key.unknown_data = unknown.data();
  }
};

TEST_F(ManagedValueTest, AssociativeElementKeysCompareThroughTheirPlan) {
  ASSERT_EQ(talos_rt_v1_gc_set_threshold(context, 1), TALOS_RT_OK);
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(createStructKeyed(lane, structKeyPlan, &array), TALOS_RT_OK);
  talos_rt_gc_root_v1 arrayRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  talos_rt_assoc_key_kind_v1 kind = 0;
  uint64_t width = 0;
  ASSERT_EQ(talos_rt_v1_assoc_key_info(array, &kind, &width), TALOS_RT_OK);
  EXPECT_EQ(kind, uint32_t{TALOS_RT_ASSOC_KEY_ELEMENT});
  EXPECT_EQ(width, 128u);

  talos_rt_string_v1 text = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "a long key", 10, &text),
            TALOS_RT_OK);
  talos_rt_gc_managed_root_v1 textRoot{};
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &textRoot, &text),
            TALOS_RT_OK);
  StructKey inserted(5, text);
  uint64_t stored = 10;
  ASSERT_EQ(
      talos_rt_v1_container_write_element(lane, array, 0, &inserted.key, &stored, nullptr, 0, 0),
      TALOS_RT_OK);
  // The array keeps its own key: the caller's string may be collected.
  ASSERT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &textRoot), TALOS_RT_OK);
  text = 0;
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);

  // An equal key compares its string by value and ignores padding bits and
  // their unknown plane.
  talos_rt_string_v1 equal = 0;
  ASSERT_EQ(talos_rt_v1_string_create(lane, "a long key", 10, &equal),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_managed_root_push(lane, &textRoot, &equal),
            TALOS_RT_OK);
  StructKey lookup(0xf5, equal);
  lookup.value[1] = 0xab;
  lookup.unknown[0] = 0xf0;
  lookup.unknown[2] = 0xff;
  uint64_t value = 0;
  uint32_t present = 0;
  ASSERT_EQ(
      talos_rt_v1_assoc_read(array, &lookup.key, &value, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, stored);
  StructKey other(6, equal);
  ASSERT_EQ(
      talos_rt_v1_assoc_read(array, &other.key, &value, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(present, 0u);

  // IEEE 1800-2023 7.8.5: an X or Z bit in any compared part makes the index
  // invalid.
  StructKey unknownKey(5, equal);
  unknownKey.unknown[0] = 0x01;
  testing::internal::CaptureStderr();
  ASSERT_EQ(
      talos_rt_v1_container_write_element(lane, array, 0, &unknownKey.key, &stored, nullptr, 0, 0),
      TALOS_RT_OK);
  EXPECT_NE(testing::internal::GetCapturedStderr().find("X or Z"),
            std::string::npos);
  EXPECT_EQ(talos_rt_v1_container_size(array), 1u);

  // Traversal returns the stored key's planes.
  StructKey cursor(0, 0);
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_assoc_first(lane, array, &cursor.key, &success),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ(cursor.value[0] & 0xf, 5);
  talos_rt_string_v1 cursorText = 0;
  std::memcpy(&cursorText, cursor.value.data() + 8, sizeof(cursorText));
  EXPECT_EQ(talos_rt_v1_string_compare(cursorText, equal), 0);
  ASSERT_EQ(talos_rt_v1_assoc_next(lane, array, &cursor.key, &success),
            TALOS_RT_OK);
  EXPECT_EQ(success, 0u);

  talos_rt_object_v1 *copy = nullptr;
  ASSERT_EQ(talos_rt_v1_container_clone(lane, array, &copy), TALOS_RT_OK);
  talos_rt_gc_root_v1 copyRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &copyRoot, &copy), TALOS_RT_OK);
  value = 0;
  ASSERT_EQ(
      talos_rt_v1_assoc_read(copy, &lookup.key, &value, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, stored);
  ASSERT_EQ(talos_rt_v1_assoc_delete(copy, &lookup.key), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(copy), 0u);
  EXPECT_EQ(talos_rt_v1_container_size(array), 1u);

  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &copyRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_managed_root_pop(lane, &textRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, AssociativeElementKeysOwnTheirDynamicMembers) {
  // int k[] indexing int a[k]: the key is a dynamic array compared by size and
  // then element by element; a null array is the empty array.
  std::vector<uint8_t> plan =
      keyPlanBytes({keyPlanRecord(TALOS_RT_ASSOC_KEY_PLAN_SEQUENCE, 0, 8, 0, 1),
                    keyPlanRecord(TALOS_RT_ASSOC_KEY_PLAN_BITS, 0, 64, 0)});
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create_element_keyed(
                lane, wordElement.type_id, wordElement.kind, wordElement.flags,
                wordElement.value_size, wordElement.alignment,
                wordElement.bit_width, nullptr, 0, 901,
                TALOS_RT_ELEMENT_CONTAINER_HANDLE, 0, 8, 1, 0, nullptr, 0,
                plan.data(), plan.size(), &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 arrayRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  talos_rt_object_v1 *keyArray = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &wordElement, 2, &keyArray),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 keyRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &keyRoot, &keyArray), TALOS_RT_OK);
  auto setElement = [&](int64_t index, uint64_t element) {
    ASSERT_EQ(
        talos_rt_v1_container_write_element(lane, keyArray, index, nullptr, &element, nullptr, 0, 0),
        TALOS_RT_OK);
  };
  auto keyFor = [](talos_rt_object_v1 *const &handle) {
    talos_rt_assoc_key_v1 key{};
    key.kind = TALOS_RT_ASSOC_KEY_ELEMENT;
    key.width = 64;
    key.value_data = const_cast<talos_rt_object_v1 **>(&handle);
    return key;
  };
  setElement(0, 1);
  setElement(1, 2);
  talos_rt_assoc_key_v1 key = keyFor(keyArray);
  uint64_t stored = 12;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &key, &stored, nullptr, 0, 0),
            TALOS_RT_OK);
  talos_rt_object_v1 *none = nullptr;
  talos_rt_assoc_key_v1 nullKey = keyFor(none);
  uint64_t empty = 3;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &nullKey, &empty, nullptr, 0, 0),
            TALOS_RT_OK);

  // Changing the caller's array leaves the stored key '{1, 2} intact.
  setElement(0, 9);
  uint64_t value = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_assoc_read(array, &key, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 0u);
  setElement(0, 1);
  ASSERT_EQ(talos_rt_v1_assoc_read(array, &key, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, stored);

  talos_rt_object_v1 *emptyArray = nullptr;
  ASSERT_EQ(
      talos_rt_v1_dynamic_array_create(lane, &wordElement, 0, &emptyArray),
      TALOS_RT_OK);
  talos_rt_gc_root_v1 emptyRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &emptyRoot, &emptyArray),
            TALOS_RT_OK);
  talos_rt_assoc_key_v1 emptyKey = keyFor(emptyArray);
  ASSERT_EQ(talos_rt_v1_assoc_read(array, &emptyKey, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(value, empty);

  // The order is fixed by the canonical bytes: the empty array, then '{1, 2}.
  // The returned key's array is the stored key's own.
  talos_rt_object_v1 *cursorArray = nullptr;
  talos_rt_assoc_key_v1 cursor = keyFor(cursorArray);
  uint32_t success = 0;
  ASSERT_EQ(talos_rt_v1_assoc_first(lane, array, &cursor, &success),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ(talos_rt_v1_container_size(cursorArray), 0u);
  ASSERT_EQ(talos_rt_v1_assoc_next(lane, array, &cursor, &success),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  ASSERT_NE(cursorArray, keyArray);
  EXPECT_EQ(talos_rt_v1_container_size(cursorArray), 2u);
  ASSERT_EQ(talos_rt_v1_assoc_prev(lane, array, &cursor, &success),
            TALOS_RT_OK);
  ASSERT_EQ(success, 1u);
  EXPECT_EQ(talos_rt_v1_container_size(cursorArray), 0u);

  talos_rt_arg_v1 argument{TALOS_RT_ARG_MANAGED_CONTAINER, 0, 0, &array,
                           nullptr};
  talos_rt_format_env_v1 environment{};
  environment.time_multiplier = 1;
  talos_rt_buffer_v1 output{};
  ASSERT_EQ(
      talos_rt_v1_format(context, "%p", 2, &argument, 1, &environment, &output),
      TALOS_RT_OK);
  EXPECT_EQ(
      std::string(reinterpret_cast<const char *>(output.data), output.size),
      "'{'{}:3, '{1, 2}:12}");
  talos_rt_v1_buffer_release(&output);

  // Paths through equal keys share one capture, and deleting the entry
  // detaches it.
  talos_rt_object_v1 *paths[2] = {};
  ASSERT_EQ(talos_rt_v1_reference_path_assoc_create(lane, array, &key, nullptr,
                                                    0, 0, nullptr, nullptr, 0,
                                                    &paths[0]),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 pathRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &pathRoot, &paths[0]), TALOS_RT_OK);
  talos_rt_object_v1 *equalArray = nullptr;
  ASSERT_EQ(talos_rt_v1_container_clone(lane, keyArray, &equalArray),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 equalRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &equalRoot, &equalArray),
            TALOS_RT_OK);
  talos_rt_assoc_key_v1 equalKey = keyFor(equalArray);
  ASSERT_EQ(talos_rt_v1_reference_path_assoc_create(lane, array, &equalKey,
                                                    nullptr, 0, 0, nullptr,
                                                    nullptr, 0, &paths[1]),
            TALOS_RT_OK);
  EXPECT_EQ(paths[0], paths[1]);
  value = 0;
  ASSERT_EQ(
      talos_rt_v1_reference_path_load(paths[0], &value, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(value, stored);
  uint64_t replaced = 21;
  ASSERT_EQ(
      talos_rt_v1_reference_path_store(lane, paths[0], &replaced, nullptr),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_read(array, &key, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(value, replaced);
  ASSERT_EQ(talos_rt_v1_assoc_delete(array, &equalKey), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_size(array), 1u);
  value = 0;
  ASSERT_EQ(
      talos_rt_v1_reference_path_load(paths[0], &value, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(value, replaced);
  ASSERT_EQ(talos_rt_v1_assoc_read(array, &key, &value, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 0u);

  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &equalRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &pathRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &emptyRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &keyRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, AssociativeElementKeysCompareActiveTaggedMembers) {
  // union tagged { int a; int b; }: a in bits 0..31, b in bits 32..63, and a
  // two-bit tag at bit 64 that is one for a and two for b.
  std::vector<uint8_t> plan = keyPlanBytes(
      {keyPlanRecord(TALOS_RT_ASSOC_KEY_PLAN_TAGGED, 0, 64, 2, 4),
       keyPlanRecord(TALOS_RT_ASSOC_KEY_PLAN_ALTERNATIVE, 0, 1, 0, 1),
       keyPlanRecord(TALOS_RT_ASSOC_KEY_PLAN_BITS, 0, 32, 0),
       keyPlanRecord(TALOS_RT_ASSOC_KEY_PLAN_ALTERNATIVE, 32, 2, 0, 1),
       keyPlanRecord(TALOS_RT_ASSOC_KEY_PLAN_BITS, 0, 32, 0)});
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create_element_keyed(
                lane, wordElement.type_id, wordElement.kind, wordElement.flags,
                wordElement.value_size, wordElement.alignment,
                wordElement.bit_width, nullptr, 0, 902,
                TALOS_RT_ELEMENT_AGGREGATE, 0, 9, 1, 72, nullptr, 0,
                plan.data(), plan.size(), &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 arrayRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &arrayRoot, &array), TALOS_RT_OK);
  auto keyed = [&](uint8_t tag, uint32_t a, uint32_t b, uint64_t stored) {
    std::array<uint8_t, 9> value{};
    std::memcpy(value.data(), &a, sizeof(a));
    std::memcpy(value.data() + 4, &b, sizeof(b));
    value[8] = tag;
    talos_rt_assoc_key_v1 key{};
    key.kind = TALOS_RT_ASSOC_KEY_ELEMENT;
    key.width = 72;
    key.value_data = value.data();
    EXPECT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &key, &stored, nullptr, 0, 0),
              TALOS_RT_OK);
  };
  // The inactive member's stale bits are not part of the value.
  keyed(1, 7, 100, 1);
  keyed(1, 7, 200, 2);
  EXPECT_EQ(talos_rt_v1_container_size(array), 1u);
  keyed(2, 7, 7, 3);
  keyed(2, 8, 7, 4);
  EXPECT_EQ(talos_rt_v1_container_size(array), 2u);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &arrayRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, AssociativeElementKeyPlansAreValidatedAndInterned) {
  auto create = [&](const std::vector<uint8_t> &plan) {
    talos_rt_object_v1 *array = nullptr;
    return createStructKeyed(lane, plan, &array);
  };
  // Bits beyond the 128-bit key, an alternative outside a tagged union, and a
  // bad header are all rejected.
  EXPECT_EQ(create(keyPlanBytes(
                {keyPlanRecord(TALOS_RT_ASSOC_KEY_PLAN_BITS, 120, 9, 0)})),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(create(keyPlanBytes({keyPlanRecord(
                TALOS_RT_ASSOC_KEY_PLAN_ALTERNATIVE, 0, 1, 0, 0)})),
            TALOS_RT_INVALID_ARGUMENT);
  std::vector<uint8_t> truncated = structKeyPlan;
  truncated.resize(truncated.size() - 8);
  EXPECT_EQ(create(truncated), TALOS_RT_INVALID_ARGUMENT);
  // One key type has one plan.
  EXPECT_EQ(create(structKeyPlan), TALOS_RT_OK);
  EXPECT_EQ(create(keyPlanBytes(
                {keyPlanRecord(TALOS_RT_ASSOC_KEY_PLAN_BITS, 0, 4, 1)})),
            TALOS_RT_INVALID_DESIGN);
}

TEST_F(ManagedValueTest, BuiltinClassQueriesDistinguishMailboxFromQueue) {
  talos_rt_object_v1 *mailbox = nullptr, *queue = nullptr, *semaphore = nullptr;
  ASSERT_EQ(talos_rt_v1_mailbox_create_typed(
                lane, wordElement.type_id, wordElement.kind, wordElement.flags,
                wordElement.value_size, wordElement.alignment,
                wordElement.bit_width, nullptr, 0, 0, &mailbox),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 mailboxRoot{}, queueRoot{}, semaphoreRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &mailboxRoot, &mailbox),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &queueRoot, &queue), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_semaphore_create(lane, 2, &semaphore), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &semaphoreRoot, &semaphore),
            TALOS_RT_OK);
  for (auto [object, expected] :
       {std::pair{mailbox, BuiltinClassKind::Mailbox},
        std::pair{semaphore, BuiltinClassKind::Semaphore},
        std::pair{queue, BuiltinClassKind::None}}) {
    ManagedObjectLease lease;
    ASSERT_EQ(talos_rt_managed_object_acquire(lane, object,
                                              TALOS_RT_MANAGED_INVALID, &lease),
              TALOS_RT_OK);
    EXPECT_EQ(talos_rt_builtin_class_kind(lease), expected);
  }
  ManagedObjectLease emptyLease;
  EXPECT_EQ(talos_rt_builtin_class_kind(emptyLease), BuiltinClassKind::None);
  const talos_rt_element_type_v1 *element = &wordElement;
  std::vector<uint8_t> values{42};
  EXPECT_EQ(talos_rt_mailbox_snapshot(queue, &element, values),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(element, nullptr);
  EXPECT_TRUE(values.empty());
  EXPECT_EQ(talos_rt_mailbox_snapshot(mailbox, nullptr, values),
            TALOS_RT_INVALID_ARGUMENT);
  ASSERT_EQ(talos_rt_mailbox_snapshot(mailbox, &element, values), TALOS_RT_OK);
  ASSERT_NE(element, nullptr);
  EXPECT_EQ(element->kind, TALOS_RT_ELEMENT_BITS);
  EXPECT_TRUE(values.empty());
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &semaphoreRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &queueRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &mailboxRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, MailboxSnapshotPreservesFourStateFIFOWithoutMutation) {
  talos_rt_object_v1 *mailbox = nullptr;
  ASSERT_EQ(talos_rt_v1_mailbox_create_typed(
                lane, logicElement.type_id, logicElement.kind,
                logicElement.flags, logicElement.value_size,
                logicElement.alignment, logicElement.bit_width, nullptr, 0, 0,
                &mailbox),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &mailbox), TALOS_RT_OK);
  auto put = [&](uint8_t value) {
    uint8_t unknown = value & 1;
    uint32_t success = 0;
    EXPECT_EQ(
        talos_rt_v1_mailbox_try_put(lane, mailbox, &value, &unknown, &success),
        TALOS_RT_OK);
    EXPECT_EQ(success, 1u);
  };
  auto get = [&](uint8_t expected) {
    uint8_t value = 0, unknown = 0;
    uint32_t present = 0;
    EXPECT_EQ(talos_rt_v1_mailbox_try_get(mailbox, &value, &unknown, &present),
              TALOS_RT_OK);
    EXPECT_EQ(present, 1u);
    EXPECT_EQ(value, expected);
    EXPECT_EQ(unknown, expected & 1);
  };
  for (uint8_t value : {1, 2, 3, 4})
    put(value);
  get(1);
  get(2);
  put(5);
  put(6);
  const talos_rt_element_type_v1 *element = nullptr;
  std::vector<uint8_t> values;
  ASSERT_EQ(talos_rt_mailbox_snapshot(mailbox, &element, values), TALOS_RT_OK);
  ASSERT_NE(element, nullptr);
  EXPECT_EQ(element->kind, TALOS_RT_ELEMENT_LOGIC);
  EXPECT_EQ(element->bit_width, 4u);
  EXPECT_EQ(element->value_size, 1u);
  const std::vector<uint8_t> expected{3, 1, 4, 0, 5, 1, 6, 0};
  EXPECT_EQ(values, expected);
  uint32_t count = 0;
  ASSERT_EQ(talos_rt_v1_mailbox_num(mailbox, &count), TALOS_RT_OK);
  EXPECT_EQ(count, 4u);
  get(3);
  put(7);
  EXPECT_EQ(values, expected);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

class BuiltinInheritanceTest
    : public ManagedValueTest,
      public ::testing::WithParamInterface<BuiltinClassKind> {
protected:
  static constexpr uint64_t slotOffset = sizeof(talos_rt_managed_word_v1);
  static constexpr uint64_t instanceSize =
      slotOffset + sizeof(talos_rt_managed_word_v1);

  void SetUp() override {
    ManagedValueTest::SetUp();
    if (HasFatalFailure())
      return;
    kind = GetParam();
    slotKind = kind == BuiltinClassKind::Mailbox
                   ? TALOS_RT_MANAGED_SLOT_MAILBOX
                   : TALOS_RT_MANAGED_SLOT_SEMAPHORE;
    payloadTrace = {slotOffset, 0, 1, TALOS_RT_TRACE_STRONG, slotKind, nullptr};
    classLayout = {TALOS_RT_VERSION, 0,
                   instanceSize,     alignof(talos_rt_managed_word_v1),
                   &payloadTrace,    1};
    base.version = TALOS_RT_VERSION;
    base.class_id = 1;
    base.instance_size = instanceSize;
    base.instance_alignment = alignof(talos_rt_managed_word_v1);
    base.layout = &classLayout;
    base.builtin_base_kind = kind == BuiltinClassKind::Mailbox
                                 ? TALOS_RT_BUILTIN_CLASS_MAILBOX
                                 : TALOS_RT_BUILTIN_CLASS_SEMAPHORE;
    base.builtin_base_offset = slotOffset;
    derived = base;
    derived.class_id = 2;
    derived.base = &base;
    derived.builtin_base_kind = TALOS_RT_BUILTIN_CLASS_NONE;
    derived.builtin_base_offset = 0;
    holder = derived;
    holder.class_id = 3;
    holder.base = nullptr;
    ordinary = holder;
    ordinary.class_id = 4;
    ordinary.instance_size = sizeof(void *);
    ordinary.layout = nullptr;
    for (auto *descriptor : {&base, &derived, &holder, &ordinary})
      ASSERT_EQ(talos_rt_v1_class_register(context, descriptor), TALOS_RT_OK);
    elementTrace = {0, 0, 1, TALOS_RT_TRACE_STRONG, slotKind, nullptr};
    elementLayout = {TALOS_RT_VERSION,
                     0,
                     sizeof(talos_rt_managed_word_v1),
                     alignof(talos_rt_managed_word_v1),
                     &elementTrace,
                     1};
    builtinElement = {TALOS_RT_VERSION,
                      TALOS_RT_ELEMENT_CONTAINER_HANDLE,
                      10,
                      0,
                      0,
                      sizeof(talos_rt_managed_word_v1),
                      alignof(talos_rt_managed_word_v1),
                      0,
                      &elementLayout,
                      nullptr};
  }

  talos_rt_status createPayload(talos_rt_object_v1 **out) {
    if (kind == BuiltinClassKind::Semaphore)
      return talos_rt_v1_semaphore_create(lane, 2, out);
    return talos_rt_v1_mailbox_create_typed(
        lane, wordElement.type_id, wordElement.kind, wordElement.flags,
        wordElement.value_size, wordElement.alignment, wordElement.bit_width,
        nullptr, 0, 0, out);
  }

  void expectPayloadOperations(talos_rt_object_v1 *outer,
                               talos_rt_object_v1 *payload) {
    talos_rt_object_v1 *resolved = nullptr;
    ASSERT_EQ(talos_rt_builtin_class_payload(outer, kind, &resolved),
              TALOS_RT_OK);
    EXPECT_EQ(resolved, payload);
    ASSERT_EQ(talos_rt_builtin_class_payload(payload, kind, &resolved),
              TALOS_RT_OK);
    EXPECT_EQ(resolved, payload);
    {
      ManagedObjectLease lease;
      ASSERT_EQ(talos_rt_managed_object_acquire(lane, outer,
                                                TALOS_RT_MANAGED_CLASS, &lease),
                TALOS_RT_OK);
      EXPECT_EQ(talos_rt_builtin_class_kind(lease), kind);
    }
    uint32_t success = 0;
    if (kind == BuiltinClassKind::Semaphore) {
      ASSERT_EQ(talos_rt_v1_semaphore_try_get(outer, 1, &success), TALOS_RT_OK);
      EXPECT_EQ(success, 1u);
      ASSERT_EQ(talos_rt_v1_semaphore_put(outer, 3), TALOS_RT_OK);
      ASSERT_EQ(talos_rt_v1_semaphore_try_get(payload, 4, &success),
                TALOS_RT_OK);
      EXPECT_EQ(success, 1u);
      ASSERT_EQ(talos_rt_v1_semaphore_try_get(outer, 1, &success), TALOS_RT_OK);
      EXPECT_EQ(success, 0u);
    } else {
      uint64_t message = 73;
      ASSERT_EQ(
          talos_rt_v1_mailbox_try_put(lane, outer, &message, nullptr, &success),
          TALOS_RT_OK);
      EXPECT_EQ(success, 1u);
      uint32_t count = 0;
      ASSERT_EQ(talos_rt_v1_mailbox_num(outer, &count), TALOS_RT_OK);
      EXPECT_EQ(count, 1u);
      uint64_t received = 0;
      ASSERT_EQ(
          talos_rt_v1_mailbox_try_get(payload, &received, nullptr, &success),
          TALOS_RT_OK);
      EXPECT_EQ(success, 1u);
      EXPECT_EQ(received, message);
      ASSERT_EQ(talos_rt_v1_mailbox_num(outer, &count), TALOS_RT_OK);
      EXPECT_EQ(count, 0u);
    }
  }

  BuiltinClassKind kind = BuiltinClassKind::None;
  talos_rt_managed_slot_kind_v1 slotKind = TALOS_RT_MANAGED_SLOT_INVALID;
  talos_rt_trace_entry_v1 payloadTrace{}, elementTrace{};
  talos_rt_trace_layout_v1 classLayout{}, elementLayout{};
  talos_rt_class_descriptor_v1 base{}, derived{}, holder{}, ordinary{};
  talos_rt_element_type_v1 builtinElement{};
};

TEST_P(BuiltinInheritanceTest, TypedClassSlotRetainsDerivedObjectAndPayload) {
  talos_rt_object_v1 *owner = nullptr, *payload = nullptr, *outer = nullptr;
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &holder, &owner), TALOS_RT_OK);
  talos_rt_gc_root_v1 ownerRoot{}, payloadRoot{}, outerRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &ownerRoot, &owner), TALOS_RT_OK);
  ASSERT_EQ(createPayload(&payload), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &payloadRoot, &payload),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &derived, &outer), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &outerRoot, &outer), TALOS_RT_OK);
  uint64_t payloadWord = talos_rt_managed_word_from_object(payload);
  uint64_t outerWord = talos_rt_managed_word_from_object(outer);
  ASSERT_EQ(talos_rt_v1_object_write(outer, slotOffset, &payloadWord,
                                     sizeof(payloadWord)),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_write(owner, slotOffset, &outerWord,
                                     sizeof(outerWord)),
            TALOS_RT_OK);
  const uint64_t identity = talos_rt_v1_object_id(outer);
  ASSERT_NE(identity, 0u);
  EXPECT_NE(identity, talos_rt_v1_object_id(payload));
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &outerRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &payloadRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_object_id(outer), identity);
  expectPayloadOperations(outer, payload);
  EXPECT_EQ(talos_rt_v1_object_is_instance(outer, &base), 1u);
  EXPECT_EQ(talos_rt_v1_object_is_instance(outer, &derived), 1u);
  EXPECT_EQ(talos_rt_v1_object_is_instance(outer, &ordinary), 0u);
  talos_rt_object_v1 *cast = nullptr;
  ASSERT_EQ(talos_rt_v1_object_cast(outer, &base, &cast), TALOS_RT_OK);
  EXPECT_EQ(cast, outer);
  ASSERT_EQ(talos_rt_v1_object_cast(payload, &base, &cast), TALOS_RT_OK);
  EXPECT_EQ(cast, nullptr);
  ASSERT_EQ(talos_rt_v1_object_cast(nullptr, &base, &cast), TALOS_RT_OK);
  EXPECT_EQ(cast, nullptr);

  // A typed builtin slot is not a candidate slot accepting arbitrary class
  // or container addresses, even though both heap kinds may implement it.
  talos_rt_object_v1 *wrong = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &wrong),
            TALOS_RT_OK);
  uint64_t wrongWord = talos_rt_managed_word_from_object(wrong);
  EXPECT_EQ(talos_rt_v1_object_write(owner, slotOffset, &wrongWord,
                                     sizeof(wrongWord)),
            TALOS_RT_INVALID_ARGUMENT);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &ordinary, &wrong), TALOS_RT_OK);
  wrongWord = talos_rt_managed_word_from_object(wrong);
  EXPECT_EQ(talos_rt_v1_object_write(owner, slotOffset, &wrongWord,
                                     sizeof(wrongWord)),
            TALOS_RT_INVALID_ARGUMENT);
  if (kind == BuiltinClassKind::Mailbox) {
    ASSERT_EQ(talos_rt_v1_semaphore_create(lane, 0, &wrong), TALOS_RT_OK);
  } else {
    ASSERT_EQ(talos_rt_v1_mailbox_create_typed(
                  lane, wordElement.type_id, wordElement.kind,
                  wordElement.flags, wordElement.value_size,
                  wordElement.alignment, wordElement.bit_width, nullptr, 0, 0,
                  &wrong),
              TALOS_RT_OK);
  }
  wrongWord = talos_rt_managed_word_from_object(wrong);
  EXPECT_EQ(talos_rt_v1_object_write(owner, slotOffset, &wrongWord,
                                     sizeof(wrongWord)),
            TALOS_RT_INVALID_ARGUMENT);
  uint64_t stored = 0;
  ASSERT_EQ(talos_rt_v1_object_read(owner, slotOffset, &stored, sizeof(stored)),
            TALOS_RT_OK);
  EXPECT_EQ(stored, outerWord);
  stored = 0;
  ASSERT_EQ(
      talos_rt_v1_object_write(owner, slotOffset, &stored, sizeof(stored)),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  talos_rt_gc_statistics_v1 statistics{};
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &statistics), TALOS_RT_OK);
  EXPECT_EQ(statistics.live_objects, 1u);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &ownerRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &statistics), TALOS_RT_OK);
  EXPECT_EQ(statistics.live_objects, 0u);
}

TEST_P(BuiltinInheritanceTest, TypedContainerElementRetainsDerivedIdentity) {
  talos_rt_object_v1 *queue = nullptr, *payload = nullptr, *outer = nullptr;
  ASSERT_EQ(talos_rt_v1_element_type_validate(&builtinElement), TALOS_RT_OK);
  const talos_rt_element_trace_slot_v1 traceSlot{0, slotKind, 0};
  ASSERT_EQ(talos_rt_v1_container_create_typed(
                lane, TALOS_RT_CONTAINER_QUEUE, builtinElement.type_id,
                builtinElement.kind, builtinElement.flags,
                builtinElement.value_size, builtinElement.alignment,
                builtinElement.bit_width, &traceSlot, 1, 0, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 queueRoot{}, payloadRoot{}, outerRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &queueRoot, &queue), TALOS_RT_OK);
  ASSERT_EQ(createPayload(&payload), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &payloadRoot, &payload),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_object_allocate(lane, &derived, &outer), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &outerRoot, &outer), TALOS_RT_OK);
  uint64_t payloadWord = talos_rt_managed_word_from_object(payload);
  uint64_t outerWord = talos_rt_managed_word_from_object(outer);
  ASSERT_EQ(talos_rt_v1_object_write(outer, slotOffset, &payloadWord,
                                     sizeof(payloadWord)),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 1, &outerWord, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &outerRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &payloadRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  uint64_t stored = 0;
  ASSERT_EQ(talos_rt_v1_container_read(queue, 0, &stored, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(stored, outerWord);
  expectPayloadOperations(outer, payload);
  // An ordinary container-handle slot keeps its original, stricter meaning.
  talos_rt_object_v1 *untyped = nullptr;
  ASSERT_EQ(
      talos_rt_v1_queue_create(lane, &containerElement, UINT64_MAX, &untyped),
      TALOS_RT_OK);
  talos_rt_gc_root_v1 untypedRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &untypedRoot, &untyped),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_queue_push(lane, untyped, 1, &outerWord, nullptr),
            TALOS_RT_INVALID_HANDLE);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &untypedRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_delete(queue), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &queueRoot), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_collect(lane), TALOS_RT_OK);
  talos_rt_gc_statistics_v1 statistics{};
  ASSERT_EQ(talos_rt_v1_gc_statistics(context, &statistics), TALOS_RT_OK);
  EXPECT_EQ(statistics.live_objects, 0u);
}

TEST_P(BuiltinInheritanceTest, RejectsMalformedBuiltinBaseDescriptors) {
  auto invalid = base;
  invalid.builtin_base_offset = 0;
  EXPECT_EQ(talos_rt_v1_class_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  invalid = base;
  invalid.builtin_base_kind = UINT32_MAX;
  EXPECT_EQ(talos_rt_v1_class_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  invalid = base;
  invalid.builtin_base_reserved = 1;
  EXPECT_EQ(talos_rt_v1_class_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  invalid = base;
  invalid.builtin_base_offset = instanceSize;
  EXPECT_EQ(talos_rt_v1_class_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  invalid = base;
  invalid.layout = nullptr;
  EXPECT_EQ(talos_rt_v1_class_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  auto wrongTrace = payloadTrace;
  wrongTrace.slot_kind = TALOS_RT_MANAGED_SLOT_CONTAINER;
  auto wrongLayout = classLayout;
  wrongLayout.entries = &wrongTrace;
  invalid = base;
  invalid.layout = &wrongLayout;
  EXPECT_EQ(talos_rt_v1_class_validate(&invalid), TALOS_RT_INVALID_DESIGN);
  invalid = derived;
  invalid.builtin_base_kind = base.builtin_base_kind;
  invalid.builtin_base_offset = base.builtin_base_offset;
  EXPECT_EQ(talos_rt_v1_class_validate(&invalid), TALOS_RT_INVALID_DESIGN);
}

INSTANTIATE_TEST_SUITE_P(
    BuiltinClasses, BuiltinInheritanceTest,
    ::testing::Values(BuiltinClassKind::Mailbox, BuiltinClassKind::Semaphore),
    [](const ::testing::TestParamInfo<BuiltinClassKind> &info) {
      return info.param == BuiltinClassKind::Mailbox ? "Mailbox" : "Semaphore";
    });

TEST_F(ManagedValueTest, SequentialElementSnapshotsTrackResizeAndQueueOrder) {
  for (bool queueKind : {false, true}) {
    talos_rt_object_v1 *container = nullptr;
    ASSERT_EQ(queueKind ? talos_rt_v1_queue_create(lane, &logicElement,
                                                   UINT64_MAX, &container)
                        : talos_rt_v1_dynamic_array_create(lane, &logicElement,
                                                           4, &container),
              TALOS_RT_OK);
    talos_rt_gc_root_v1 root{};
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &container), TALOS_RT_OK);
    for (uint8_t i = 0; i != 4; ++i) {
      uint8_t value = i + 1, unknown = i & 1;
      ASSERT_EQ(queueKind ? talos_rt_v1_queue_push(lane, container, 0, &value,
                                                   &unknown)
                          : talos_rt_v1_container_write_element(lane, container, i, nullptr, &value, &unknown, 0, 0),
                TALOS_RT_OK);
    }
    if (queueKind) {
      for (unsigned i = 0; i != 2; ++i) {
        uint8_t value = 0, unknown = 0;
        uint32_t present = 0;
        ASSERT_EQ(
            talos_rt_v1_queue_pop(container, 1, &value, &unknown, &present),
            TALOS_RT_OK);
        ASSERT_EQ(present, 1u);
      }
      for (uint8_t value : {5, 6}) {
        uint8_t unknown = value & 1;
        ASSERT_EQ(talos_rt_v1_queue_push(lane, container, 0, &value, &unknown),
                  TALOS_RT_OK);
      }
    }
    VPIContainerElementSnapshot metadata;
    ASSERT_EQ(
        talos_rt_container_element_snapshot(container, std::nullopt, &metadata),
        TALOS_RT_OK);
    EXPECT_EQ(metadata.kind, queueKind ? TALOS_RT_CONTAINER_QUEUE
                                       : TALOS_RT_CONTAINER_DYNAMIC_ARRAY);
    EXPECT_EQ(metadata.size, 4u);
    ASSERT_NE(metadata.element, nullptr);
    EXPECT_EQ(metadata.element->kind, TALOS_RT_ELEMENT_LOGIC);
    EXPECT_TRUE(metadata.value.empty());
    VPIContainerElementSnapshot selected;
    ASSERT_EQ(talos_rt_container_element_snapshot(container, 2, &selected),
              TALOS_RT_OK);
    EXPECT_EQ(selected.value, queueKind ? (std::vector<uint8_t>{5, 1})
                                        : (std::vector<uint8_t>{3, 0}));
    EXPECT_EQ(talos_rt_v1_container_size(container), 4u);
    auto copied = selected.value;
    ASSERT_EQ(queueKind ? talos_rt_v1_container_delete(container)
                        : talos_rt_v1_dynamic_array_resize(lane, container, 1),
              TALOS_RT_OK);
    EXPECT_EQ(selected.value, copied);
    EXPECT_EQ(talos_rt_container_element_snapshot(container, 2, &selected),
              TALOS_RT_EOF);
    EXPECT_EQ(selected.kind, 0u);
    EXPECT_EQ(selected.element, nullptr);
    EXPECT_TRUE(selected.value.empty());
    ASSERT_EQ(
        talos_rt_container_element_snapshot(container, std::nullopt, &selected),
        TALOS_RT_OK);
    EXPECT_EQ(selected.size, queueKind ? 0u : 1u);
    EXPECT_EQ(talos_rt_container_element_snapshot(container, 0, nullptr),
              TALOS_RT_INVALID_ARGUMENT);
    ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
  }
}

TEST_F(ManagedValueTest, SequentialElementSnapshotsRejectMailboxIdentity) {
  talos_rt_object_v1 *mailbox = nullptr;
  ASSERT_EQ(talos_rt_v1_mailbox_create_typed(
                lane, wordElement.type_id, wordElement.kind, wordElement.flags,
                wordElement.value_size, wordElement.alignment,
                wordElement.bit_width, nullptr, 0, 0, &mailbox),
            TALOS_RT_OK);
  VPIContainerElementSnapshot snapshot;
  snapshot.kind = TALOS_RT_CONTAINER_QUEUE;
  snapshot.value = {42};
  EXPECT_EQ(
      talos_rt_container_element_snapshot(mailbox, std::nullopt, &snapshot),
      TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(snapshot.kind, 0u);
  EXPECT_EQ(snapshot.element, nullptr);
  EXPECT_TRUE(snapshot.value.empty());
}

// IEEE 1800-2023 8.4: access through a null handle has a status of its own. A
// real object with a wrong argument keeps TALOS_RT_INVALID_ARGUMENT.
TEST_F(ManagedValueTest, NullHandleHasItsOwnStatus) {
  EXPECT_STREQ(talos_rt_v1_status_string(TALOS_RT_NULL_HANDLE),
               "null object handle dereferenced");
  uint64_t value = 0, unknown = 0;
  talos_rt_object_v1 *loaded = nullptr;
  EXPECT_EQ(talos_rt_v1_object_read(nullptr, 8, &value, 8),
            TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(talos_rt_v1_object_write(nullptr, 8, &value, 8),
            TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(talos_rt_v1_object_bits_insert(nullptr, 8, 64, 0, 1, 1, 1),
            TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(
      talos_rt_v1_object_write_slice(nullptr, 8, 8, 0, 1, &value, nullptr, 0),
      TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(talos_rt_v1_object_read_planes(nullptr, 8, &value, &unknown, 8),
            TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(talos_rt_v1_object_write_planes(nullptr, 8, &value, &unknown, 8),
            TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(talos_rt_v1_object_field_load(nullptr, 8, &loaded),
            TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(talos_rt_v1_object_field_store(nullptr, 8, nullptr),
            TALOS_RT_NULL_HANDLE);
  const talos_rt_method_descriptor_v1 *method = nullptr;
  EXPECT_EQ(talos_rt_v1_method_resolve(nullptr, 0, 0, &method),
            TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(talos_rt_v1_interface_method_resolve(nullptr, 1, 0, 0, &method),
            TALOS_RT_NULL_HANDLE);
  uint64_t activation = 0;
  EXPECT_EQ(talos_rt_v1_method_task_activate(lane, nullptr, 0, 0, nullptr, 0,
                                             &activation),
            TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(talos_rt_v1_weak_get(nullptr, &loaded), TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(talos_rt_v1_weak_clear(nullptr), TALOS_RT_NULL_HANDLE);
  uint32_t success = 0;
  EXPECT_EQ(talos_rt_v1_semaphore_put(nullptr, 1), TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(talos_rt_v1_semaphore_try_get(nullptr, 1, &success),
            TALOS_RT_NULL_HANDLE);

  talos_rt_random_state_v1 random = {1, 1};
  EXPECT_EQ(talos_rt_v1_process_random_get(context, 0, &random),
            TALOS_RT_NULL_HANDLE);
  EXPECT_EQ(talos_rt_v1_process_random_set(context, 0, &random),
            TALOS_RT_NULL_HANDLE);
  // Also where no covergroup has an instance yet.
  EXPECT_EQ(talos_rt_v1_covergroup_set_enabled(context, 0, 0, 1),
            TALOS_RT_NULL_HANDLE);

  talos_rt_object_v1 *semaphore = nullptr;
  ASSERT_EQ(talos_rt_v1_semaphore_create(lane, 1, &semaphore), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_object_read(semaphore, uint64_t{1} << 40, &value, 8),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_semaphore_try_get(semaphore, -1, &success),
            TALOS_RT_INVALID_ARGUMENT);
}

// IEEE 1800-2023 7.8.6, 7.9.11: one lookup reads an entry or the array's own
// default and tells whether either supplied the value. A miss warns once for
// each place in the source, and never without one.
TEST_F(ManagedValueTest, AssocTryReadTellsWhatSuppliedTheValue) {
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_UNSIGNED, 4, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &array), TALOS_RT_OK);
  talos_rt_assoc_key_v1 stored{TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 4, {5}, {0}, 0};
  talos_rt_assoc_key_v1 missing{TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 4, {6}, {0}, 0};
  talos_rt_assoc_key_v1 unknown{TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 4, {0}, {2}, 0};
  uint64_t entry = 42, fallback = 17;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, 0, &stored, &entry, nullptr, 0, 0),
            TALOS_RT_OK);

  auto read = [&](const talos_rt_assoc_key_v1 &key, const char *location,
                  uint32_t number, uint32_t expectedPresent,
                  uint64_t expectedValue) {
    uint64_t value = 0;
    uint32_t present = !expectedPresent;
    testing::internal::CaptureStderr();
    EXPECT_EQ(talos_rt_v1_assoc_try_read(array, &key, &value, sizeof(value),
                                         nullptr, 0, &present, location,
                                         number),
              TALOS_RT_OK);
    EXPECT_EQ(present, expectedPresent);
    EXPECT_EQ(value, expectedValue);
    return testing::internal::GetCapturedStderr();
  };
  EXPECT_EQ(read(stored, "a.sv:3:7", 1, 1, 42), "");
  EXPECT_EQ(read(missing, nullptr, 1, 0, 0), "");
  EXPECT_EQ(read(missing, "a.sv:3:7", 1, 0, 0),
            "warning: a.sv:3: reading nonexistent associative array entry\n");
  EXPECT_EQ(read(missing, "a.sv:3:7", 1, 0, 0), "");
  // Another read can have the same displayed location.
  EXPECT_EQ(read(missing, "a.sv:3:7", 2, 0, 0),
            "warning: a.sv:3: reading nonexistent associative array entry\n");
  EXPECT_EQ(read(unknown, nullptr, 1, 0, 0), "");
  EXPECT_NE(read(unknown, "a.sv:3:7", 1, 0, 0).find("contains X or Z bits"),
            std::string::npos);

  ASSERT_EQ(talos_rt_v1_assoc_set_default(lane, array, &fallback, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(read(missing, "a.sv:4:7", 3, 1, 17), "");
  EXPECT_EQ(read(unknown, "a.sv:4:7", 3, 1, 17), "");
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

// IEEE 1800-2023 7.8.7, 13.5.2: storing an empty array in an element that has
// none allocated puts it there, so that a reference inside it has an owner.
TEST_F(ManagedValueTest, StoringAnEmptyArrayAllocatesIt) {
  talos_rt_object_v1 *objects[3] = {};
  auto &[empty, map, rows] = objects;
  talos_rt_gc_root_v1 roots[3]{};
  for (unsigned i = 0; i != 3; ++i)
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &objects[i]),
              TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &empty),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &containerElement,
                                     TALOS_RT_ASSOC_KEY_UNSIGNED, 4, &map),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &containerElement, 1, &rows),
            TALOS_RT_OK);
  talos_rt_assoc_key_v1 key{TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 4, {5}, {0}, 0};
  talos_rt_managed_word_v1 none = 0,
                           word = talos_rt_managed_word_from_object(empty);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, map, 0, &key, &none, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, map, 0, &key, &word, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, rows, 0, nullptr, &word, nullptr, 0, 0),
            TALOS_RT_OK);
  talos_rt_managed_word_v1 entry = 0, row = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_assoc_read(map, &key, &entry, nullptr, &present),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_read(rows, 0, &row, nullptr), TALOS_RT_OK);
  EXPECT_NE(entry, 0u);
  EXPECT_NE(row, 0u);
  for (unsigned i = 3; i-- != 0;)
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
}

// IEEE 1800-2023 7.8.7, 7.10.3, 9.4.2, 13.5.2: publishing a newly allocated
// empty container into a null slot of an equal row leaves sibling container
// handles and the outer container epoch unchanged.
TEST_F(ManagedValueTest, PublishingEmptyContainerPreservesSiblingSlot) {
  const talos_rt_trace_entry_v1 pairEntries[2]{
      {0, 0, 1, TALOS_RT_TRACE_STRONG, TALOS_RT_MANAGED_SLOT_CONTAINER,
       nullptr},
      {sizeof(talos_rt_managed_word_v1), 0, 1, TALOS_RT_TRACE_STRONG,
       TALOS_RT_MANAGED_SLOT_CONTAINER, nullptr}};
  const talos_rt_trace_layout_v1 pairLayout{
      TALOS_RT_VERSION,
      0,
      2 * sizeof(talos_rt_managed_word_v1),
      alignof(talos_rt_managed_word_v1),
      pairEntries,
      2};
  const talos_rt_element_type_v1 pairElement{
      TALOS_RT_VERSION,
      TALOS_RT_ELEMENT_AGGREGATE,
      911,
      0,
      0,
      2 * sizeof(talos_rt_managed_word_v1),
      alignof(talos_rt_managed_word_v1),
      0,
      &pairLayout,
      nullptr};
  talos_rt_object_v1 *objects[4] = {};
  auto &[live, empty, rows, map] = objects;
  talos_rt_gc_root_v1 roots[4]{};
  for (unsigned i = 0; i != 4; ++i)
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &objects[i]),
              TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &live),
            TALOS_RT_OK);
  uint64_t item = 7;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, live, 0, &item, nullptr), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &empty),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &pairElement, 1, &rows),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &pairElement,
                                     TALOS_RT_ASSOC_KEY_UNSIGNED, 4, &map),
            TALOS_RT_OK);
  talos_rt_assoc_key_v1 key{TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 4, {1}, {0}, 0};
  talos_rt_managed_word_v1 initial[2]{
      talos_rt_managed_word_from_object(live), 0};
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, rows, 0, nullptr, initial, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, map, 0, &key, initial, nullptr, 0, 0),
            TALOS_RT_OK);
  talos_rt_managed_word_v1 beforeRow[2]{}, beforeEntry[2]{};
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_container_read(rows, 0, beforeRow, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_read(map, &key, beforeEntry, nullptr, &present),
            TALOS_RT_OK);
  ASSERT_EQ(present, 1u);
  ASSERT_NE(beforeRow[0], 0u);
  ASSERT_EQ(beforeRow[1], 0u);
  ASSERT_NE(beforeEntry[0], 0u);
  ASSERT_EQ(beforeEntry[1], 0u);
  uint64_t rowEpoch = talos_rt_v1_container_epoch(rows);
  uint64_t mapEpoch = talos_rt_v1_container_epoch(map);

  talos_rt_managed_word_v1 updated[2]{
      talos_rt_managed_word_from_object(live),
      talos_rt_managed_word_from_object(empty)};
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, rows, 0, nullptr, updated, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, map, 0, &key, updated, nullptr, 0, 0),
            TALOS_RT_OK);

  talos_rt_managed_word_v1 afterRow[2]{}, afterEntry[2]{};
  ASSERT_EQ(talos_rt_v1_container_read(rows, 0, afterRow, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_read(map, &key, afterEntry, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(afterRow[0], beforeRow[0]);
  EXPECT_NE(afterRow[1], 0u);
  EXPECT_EQ(talos_rt_v1_container_epoch(rows), rowEpoch);
  EXPECT_EQ(afterEntry[0], beforeEntry[0]);
  EXPECT_NE(afterEntry[1], 0u);
  EXPECT_EQ(talos_rt_v1_container_epoch(map), mapEpoch);
  for (unsigned i = 4; i-- != 0;)
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
}

// IEEE 1800-2023 9.4.2: the epoch of one container advances only
// on value-changing mutations so owner notifications skip unchanged writes,
// empty pops, empty deletes, and missing associative-array deletes.
TEST_F(ManagedValueTest, ContainerEpochTracksValueChanges) {
  talos_rt_object_v1 *queue = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 queueRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &queueRoot, &queue), TALOS_RT_OK);

  uint64_t epoch = talos_rt_v1_container_epoch(queue);
  // Deleting or popping an empty queue changes nothing.
  ASSERT_EQ(talos_rt_v1_container_delete(queue), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_epoch(queue), epoch);
  uint64_t popped = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_queue_pop(queue, 0, &popped, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 0u);
  EXPECT_EQ(talos_rt_v1_container_epoch(queue), epoch);

  // Pushing and writing a new value advance the epoch; rewriting the same
  // value or swapping equal values leaves it unchanged.
  uint64_t value = 11;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &value, nullptr),
            TALOS_RT_OK);
  uint64_t afterPush = talos_rt_v1_container_epoch(queue);
  EXPECT_GT(afterPush, epoch);

  ASSERT_EQ(talos_rt_v1_container_write_element(lane, queue, 0, nullptr, &value, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_epoch(queue), afterPush);

  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &value, nullptr),
            TALOS_RT_OK);
  uint64_t afterSecondPush = talos_rt_v1_container_epoch(queue);
  EXPECT_GT(afterSecondPush, afterPush);
  ASSERT_EQ(talos_rt_v1_container_swap(queue, 0, 1), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_epoch(queue), afterSecondPush);

  uint64_t other = 22;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, queue, 1, nullptr, &other, nullptr, 0, 0),
            TALOS_RT_OK);
  uint64_t afterWrite = talos_rt_v1_container_epoch(queue);
  EXPECT_GT(afterWrite, afterSecondPush);
  ASSERT_EQ(talos_rt_v1_container_swap(queue, 0, 1), TALOS_RT_OK);
  EXPECT_GT(talos_rt_v1_container_epoch(queue), afterWrite);

  // Deleting a missing key from an associative array changes nothing.
  talos_rt_object_v1 *assoc = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &wordElement,
                                     TALOS_RT_ASSOC_KEY_UNSIGNED, 64, &assoc),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 assocRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &assocRoot, &assoc), TALOS_RT_OK);
  talos_rt_assoc_key_v1 key{};
  key.kind = TALOS_RT_ASSOC_KEY_UNSIGNED;
  key.width = 64;
  key.value = 7;
  uint64_t beforeAssoc = talos_rt_v1_container_epoch(assoc);
  ASSERT_EQ(talos_rt_v1_assoc_delete(assoc, &key), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_epoch(assoc), beforeAssoc);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, assoc, 0, &key, &other, nullptr, 0, 0),
            TALOS_RT_OK);
  uint64_t afterAssocWrite = talos_rt_v1_container_epoch(assoc);
  EXPECT_GT(afterAssocWrite, beforeAssoc);
  EXPECT_EQ(talos_rt_v1_container_epoch(queue), afterWrite + 1);
  ASSERT_EQ(talos_rt_v1_assoc_delete(assoc, &key), TALOS_RT_OK);
  EXPECT_GT(talos_rt_v1_container_epoch(assoc), afterAssocWrite);

  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &assocRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &queueRoot), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, OwnedContainerWritePreservesSiblingAndUpdatesParents) {
  struct Rec {
    talos_rt_managed_word_v1 a;
    talos_rt_managed_word_v1 b;
    uint64_t x;
  };
  static const talos_rt_trace_entry_v1 recEntries[2] = {
      {offsetof(Rec, a), 0, 1, TALOS_RT_TRACE_STRONG,
       TALOS_RT_MANAGED_SLOT_CONTAINER, nullptr},
      {offsetof(Rec, b), 0, 1, TALOS_RT_TRACE_STRONG,
       TALOS_RT_MANAGED_SLOT_CONTAINER, nullptr},
  };
  static const talos_rt_trace_layout_v1 recTrace{
      TALOS_RT_VERSION, 0, sizeof(Rec), alignof(Rec), recEntries, 2};
  static const talos_rt_element_type_v1 recElement{TALOS_RT_VERSION,
                                                   TALOS_RT_ELEMENT_AGGREGATE,
                                                   91001,
                                                   0,
                                                   0,
                                                   sizeof(Rec),
                                                   alignof(Rec),
                                                   sizeof(Rec) * 8,
                                                   &recTrace,
                                                   nullptr};

  talos_rt_object_v1 *outerQueue = nullptr;
  talos_rt_object_v1 *outerAssoc = nullptr;
  talos_rt_object_v1 *qA = nullptr;
  talos_rt_object_v1 *qB = nullptr;
  talos_rt_object_v1 *qA2 = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &recElement, -1, &outerQueue),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &recElement, TALOS_RT_ASSOC_KEY_SIGNED,
                                     32, &outerAssoc),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, -1, &qA), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, -1, &qB), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, -1, &qA2), TALOS_RT_OK);

  talos_rt_gc_root_v1 roots[5]{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[0], &outerQueue), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[1], &outerAssoc), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[2], &qA), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[3], &qB), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[4], &qA2), TALOS_RT_OK);

  uint64_t initialA = 10, initialB = 20, initialA2 = 30;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, qA, 0, &initialA, nullptr), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, qB, 0, &initialB, nullptr), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, qA2, 0, &initialA2, nullptr),
            TALOS_RT_OK);

  Rec initRec{talos_rt_managed_word_from_object(qA),
              talos_rt_managed_word_from_object(qB), 1};
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, outerQueue, 0, nullptr, &initRec, nullptr, 0, 0),
            TALOS_RT_OK);

  // Read back the owned copies held by outerQueue[0].
  Rec stored{};
  ASSERT_EQ(talos_rt_v1_container_read(outerQueue, 0, &stored, nullptr),
            TALOS_RT_OK);
  talos_rt_object_v1 *heldA = talos_rt_object_from_managed_word(stored.a);
  talos_rt_object_v1 *heldB = talos_rt_object_from_managed_word(stored.b);
  ASSERT_NE(heldA, nullptr);
  ASSERT_NE(heldB, nullptr);
  EXPECT_NE(heldA, qA);
  EXPECT_NE(heldB, qB);

  talos_rt_object_v1 *refA = nullptr;
  talos_rt_object_v1 *refB = nullptr;
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, heldA, 0, nullptr, 0, 0, nullptr, nullptr, 0, &refA),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, heldB, 0, nullptr, 0, 0, nullptr, nullptr, 0, &refB),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 refRoots[2]{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &refRoots[0], &refA), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &refRoots[1], &refB), TALOS_RT_OK);

  // Owned write updating only `x` must keep heldA and heldB in place.
  Rec updatedX{stored.a, stored.b, 99};
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, outerQueue, 0, nullptr, &updatedX, nullptr, 0,
                TALOS_RT_CONTAINER_WRITE_OWNED),
            TALOS_RT_OK);
  Rec afterX{};
  ASSERT_EQ(talos_rt_v1_container_read(outerQueue, 0, &afterX, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(afterX.a, stored.a);
  EXPECT_EQ(afterX.b, stored.b);
  EXPECT_EQ(afterX.x, 99u);

  uint64_t nextA = 11;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, heldA, 0, nullptr, &nextA, nullptr, 0, 0),
            TALOS_RT_OK);
  uint64_t loaded = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_reference_path_load(refA, &loaded, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(loaded, 11u);

  // Owned write replacing only `a` with qA2 preserves sibling `b` and updates
  // parent watch propagation from heldA to qA2.
  uint64_t watchToken = talos_rt_v1_managed_watch(
      outerQueue, TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE, 0);
  ASSERT_NE(watchToken, 0u);
  SignalWaitLatch latch{};
  latch.armed = true;
  SignalSubscription sub{};
  sub.latch = &latch;
  sub.waiterToken = 1;
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    context->managedWatchWaiters[watchToken].insert(&sub);
  }

  Rec replaceA{talos_rt_managed_word_from_object(qA2), stored.b, 99};
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, outerQueue, 0, nullptr, &replaceA, nullptr, 0,
                TALOS_RT_CONTAINER_WRITE_OWNED),
            TALOS_RT_OK);
  Rec afterReplace{};
  ASSERT_EQ(talos_rt_v1_container_read(outerQueue, 0, &afterReplace, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(afterReplace.a, talos_rt_managed_word_from_object(qA2));
  EXPECT_EQ(afterReplace.b, stored.b);

  // Old heldA was detached: mutating it must not wake outerQueue's watch.
  latch.triggered = false;
  uint64_t staleWrite = 55;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, heldA, 0, nullptr, &staleWrite, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_FALSE(latch.triggered);

  // New qA2 is now owned by outerQueue: mutating it must wake outerQueue.
  uint64_t liveWrite = 77;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, qA2, 0, nullptr, &liveWrite, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_TRUE(latch.triggered);

  // Check TALOS_RT_CONTAINER_WRITE_OWNED preserves assoc sibling handles as well.
  int32_t assocKeyVal = 5;
  talos_rt_assoc_key_v1 assocKey{};
  assocKey.kind = TALOS_RT_ASSOC_KEY_SIGNED;
  assocKey.width = 32;
  assocKey.value = static_cast<uint64_t>(static_cast<uint32_t>(assocKeyVal));
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, outerAssoc, 0, &assocKey,
                                                &initRec, nullptr, 0, 0),
            TALOS_RT_OK);
  Rec assocStored{};
  ASSERT_EQ(talos_rt_v1_assoc_read(outerAssoc, &assocKey, &assocStored, nullptr,
                                   &present),
            TALOS_RT_OK);
  ASSERT_EQ(present, 1u);
  Rec assocUpdated{assocStored.a, assocStored.b, 123};
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, outerAssoc, 0, &assocKey, &assocUpdated, nullptr, 0,
                TALOS_RT_CONTAINER_WRITE_OWNED),
            TALOS_RT_OK);
  Rec assocAfter{};
  ASSERT_EQ(talos_rt_v1_assoc_read(outerAssoc, &assocKey, &assocAfter, nullptr,
                                   &present),
            TALOS_RT_OK);
  EXPECT_EQ(assocAfter.a, assocStored.a);
  EXPECT_EQ(assocAfter.b, assocStored.b);
  EXPECT_EQ(assocAfter.x, 123u);

  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    context->managedWatchWaiters.erase(watchToken);
  }
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &refRoots[1]), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &refRoots[0]), TALOS_RT_OK);
  for (int i = 4; i >= 0; --i)
    ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, NestedContainerMutationsNotifyParentWatch) {
  talos_rt_object_v1 *outer = nullptr;
  talos_rt_object_v1 *mid = nullptr;
  talos_rt_object_v1 *leaf = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &containerElement, -1, &outer),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &containerElement, -1, &mid),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, -1, &leaf),
            TALOS_RT_OK);

  talos_rt_gc_root_v1 roots[3]{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[0], &outer), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[1], &mid), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[2], &leaf), TALOS_RT_OK);

  uint64_t v1 = 1, v2 = 2;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, leaf, 0, &v1, nullptr), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, leaf, 0, &v2, nullptr), TALOS_RT_OK);
  talos_rt_managed_word_v1 leafWord = talos_rt_managed_word_from_object(leaf);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, mid, 0, &leafWord, nullptr),
            TALOS_RT_OK);
  talos_rt_managed_word_v1 midWord = talos_rt_managed_word_from_object(mid);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, outer, 0, &midWord, nullptr),
            TALOS_RT_OK);

  // Retrieve the cloned inner containers stored inside outer[0][0].
  talos_rt_managed_word_v1 storedMidWord = 0;
  ASSERT_EQ(talos_rt_v1_container_read(outer, 0, &storedMidWord, nullptr),
            TALOS_RT_OK);
  talos_rt_object_v1 *storedMid =
      talos_rt_object_from_managed_word(storedMidWord);
  ASSERT_NE(storedMid, nullptr);
  talos_rt_managed_word_v1 storedLeafWord = 0;
  ASSERT_EQ(talos_rt_v1_container_read(storedMid, 0, &storedLeafWord, nullptr),
            TALOS_RT_OK);
  talos_rt_object_v1 *storedLeaf =
      talos_rt_object_from_managed_word(storedLeafWord);
  ASSERT_NE(storedLeaf, nullptr);

  uint64_t token = talos_rt_v1_managed_watch(
      outer, TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE, 0);
  ASSERT_NE(token, 0u);
  SignalWaitLatch latch{};
  latch.armed = true;
  SignalSubscription sub{};
  sub.latch = &latch;
  sub.waiterToken = 1;
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    context->managedWatchWaiters[token].insert(&sub);
  }

  // Same-value write does not trigger; distinct write, push, swap, pop do.
  latch.triggered = false;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, storedLeaf, 0, nullptr, &v1, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_FALSE(latch.triggered);

  ASSERT_EQ(talos_rt_v1_container_swap(storedLeaf, 0, 0), TALOS_RT_OK);
  EXPECT_FALSE(latch.triggered);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, storedLeaf, 1, nullptr,
                                                &v1, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_TRUE(latch.triggered);
  latch.triggered = false;
  ASSERT_EQ(talos_rt_v1_container_swap(storedLeaf, 0, 1), TALOS_RT_OK);
  EXPECT_FALSE(latch.triggered);

  uint64_t v9 = 9;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, storedLeaf, 0, nullptr, &v9, nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_TRUE(latch.triggered);

  latch.triggered = false;
  uint64_t v3 = 3;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, storedLeaf, 0, &v3, nullptr),
            TALOS_RT_OK);
  EXPECT_TRUE(latch.triggered);

  latch.triggered = false;
  ASSERT_EQ(talos_rt_v1_container_swap(storedLeaf, 0, 1), TALOS_RT_OK);
  EXPECT_TRUE(latch.triggered);

  latch.triggered = false;
  uint64_t popped = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_queue_pop(storedLeaf, 0, &popped, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_TRUE(latch.triggered);

  // Removing outer[0] clears storedMid's parent link so mutations below it no
  // longer wake watches on outer.
  ASSERT_EQ(talos_rt_v1_queue_delete_index(outer, 0), TALOS_RT_OK);
  latch.triggered = false;
  uint64_t v4 = 4;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, storedLeaf, 0, &v4, nullptr),
            TALOS_RT_OK);
  EXPECT_FALSE(latch.triggered);

  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    context->managedWatchWaiters.erase(token);
  }
  for (int i = 2; i >= 0; --i)
    ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
}

// IEEE 1800-2023 7.8.7, 9.2.2.2.1: a newly allocated empty container published
// into a null slot of an equal row links its parentContainer so subsequent
// in-place mutations wake watches on the enclosing container.
TEST_F(ManagedValueTest, PublishedEmptyContainerLinksParentWatch) {
  const talos_rt_trace_entry_v1 pairEntries[2]{
      {0, 0, 1, TALOS_RT_TRACE_STRONG, TALOS_RT_MANAGED_SLOT_CONTAINER,
       nullptr},
      {sizeof(talos_rt_managed_word_v1), 0, 1, TALOS_RT_TRACE_STRONG,
       TALOS_RT_MANAGED_SLOT_CONTAINER, nullptr}};
  const talos_rt_trace_layout_v1 pairLayout{
      TALOS_RT_VERSION,
      0,
      2 * sizeof(talos_rt_managed_word_v1),
      alignof(talos_rt_managed_word_v1),
      pairEntries,
      2};
  const talos_rt_element_type_v1 pairElement{
      TALOS_RT_VERSION,
      TALOS_RT_ELEMENT_AGGREGATE,
      91002,
      0,
      0,
      2 * sizeof(talos_rt_managed_word_v1),
      alignof(talos_rt_managed_word_v1),
      0,
      &pairLayout,
      nullptr};
  talos_rt_object_v1 *objects[4] = {};
  auto &[live, empty, rows, map] = objects;
  talos_rt_gc_root_v1 roots[4]{};
  for (unsigned i = 0; i != 4; ++i)
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &objects[i]),
              TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &live),
            TALOS_RT_OK);
  uint64_t item = 7;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, live, 0, &item, nullptr), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &empty),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &pairElement, 1, &rows),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &pairElement,
                                     TALOS_RT_ASSOC_KEY_UNSIGNED, 4, &map),
            TALOS_RT_OK);
  talos_rt_assoc_key_v1 key{TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 4, {1}, {0}, 0};
  talos_rt_managed_word_v1 initial[2]{talos_rt_managed_word_from_object(live),
                                      0};
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, rows, 0, nullptr, initial, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, map, 0, &key, initial, nullptr, 0, 0),
            TALOS_RT_OK);

  talos_rt_managed_word_v1 updated[2]{talos_rt_managed_word_from_object(live),
                                      talos_rt_managed_word_from_object(empty)};
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, rows, 0, nullptr, updated, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, map, 0, &key, updated, nullptr, 0, 0),
            TALOS_RT_OK);

  talos_rt_managed_word_v1 afterRow[2]{}, afterEntry[2]{};
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_container_read(rows, 0, afterRow, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_read(map, &key, afterEntry, nullptr, &present),
            TALOS_RT_OK);
  ASSERT_NE(afterRow[1], 0u);
  ASSERT_NE(afterEntry[1], 0u);

  uint64_t rowToken = talos_rt_v1_managed_watch(
      rows, TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE, 0);
  uint64_t mapToken = talos_rt_v1_managed_watch(
      map, TALOS_RT_MANAGED_WATCH_CONTAINER_SIZE, 0);
  ASSERT_NE(rowToken, 0u);
  ASSERT_NE(mapToken, 0u);
  SignalWaitLatch rowLatch{}, mapLatch{};
  rowLatch.armed = true;
  mapLatch.armed = true;
  SignalSubscription rowSub{}, mapSub{};
  rowSub.latch = &rowLatch;
  rowSub.waiterToken = 1;
  mapSub.latch = &mapLatch;
  mapSub.waiterToken = 2;
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    context->managedWatchWaiters[rowToken].insert(&rowSub);
    context->managedWatchWaiters[mapToken].insert(&mapSub);
  }

  uint64_t val = 42;
  ASSERT_EQ(talos_rt_v1_queue_push(
                lane, talos_rt_object_from_managed_word(afterRow[1]), 0, &val,
                nullptr),
            TALOS_RT_OK);
  EXPECT_TRUE(rowLatch.triggered);

  ASSERT_EQ(talos_rt_v1_queue_push(
                lane, talos_rt_object_from_managed_word(afterEntry[1]), 0, &val,
                nullptr),
            TALOS_RT_OK);
  EXPECT_TRUE(mapLatch.triggered);

  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    context->managedWatchWaiters.erase(rowToken);
    context->managedWatchWaiters.erase(mapToken);
  }
  for (unsigned i = 4; i-- != 0;)
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
}

// IEEE 1800-2023 7.6, 7.10.3, 9.4.2, 13.5.2: an equal-value store that
// replaces a container holding live element references replaces its handle
// (outdating the reference) without advancing the outer container's epoch,
// while an owned store that keeps the sibling handle preserves the reference.
TEST_F(ManagedValueTest, EqualReplacementOutdatesRefWithoutAdvancingEpoch) {
  const talos_rt_trace_entry_v1 pairEntries[2]{
      {0, 0, 1, TALOS_RT_TRACE_STRONG, TALOS_RT_MANAGED_SLOT_CONTAINER,
       nullptr},
      {sizeof(talos_rt_managed_word_v1), 0, 1, TALOS_RT_TRACE_STRONG,
       TALOS_RT_MANAGED_SLOT_CONTAINER, nullptr}};
  const talos_rt_trace_layout_v1 pairLayout{
      TALOS_RT_VERSION,
      0,
      2 * sizeof(talos_rt_managed_word_v1),
      alignof(talos_rt_managed_word_v1),
      pairEntries,
      2};
  const talos_rt_element_type_v1 pairElement{
      TALOS_RT_VERSION,
      TALOS_RT_ELEMENT_AGGREGATE,
      91003,
      0,
      0,
      2 * sizeof(talos_rt_managed_word_v1),
      alignof(talos_rt_managed_word_v1),
      0,
      &pairLayout,
      nullptr};
  talos_rt_object_v1 *objects[8] = {};
  auto &[live, fresh, empty, rows, map, rowRef, mapRef, dummy] = objects;
  (void)dummy;
  talos_rt_gc_root_v1 roots[8]{};
  for (unsigned i = 0; i != 8; ++i)
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &objects[i]),
              TALOS_RT_OK);

  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &live),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &fresh),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &empty),
            TALOS_RT_OK);
  uint64_t seven = 7;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, live, 0, &seven, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, fresh, 0, &seven, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &pairElement, 1, &rows),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &pairElement,
                                     TALOS_RT_ASSOC_KEY_UNSIGNED, 4, &map),
            TALOS_RT_OK);
  talos_rt_assoc_key_v1 key{TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 4, {1}, {0}, 0};
  talos_rt_managed_word_v1 initial[2]{talos_rt_managed_word_from_object(live),
                                      0};
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, rows, 0, nullptr, initial, nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, map, 0, &key, initial, nullptr, 0, 0),
            TALOS_RT_OK);

  talos_rt_managed_word_v1 beforeRow[2]{}, beforeEntry[2]{};
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_container_read(rows, 0, beforeRow, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_read(map, &key, beforeEntry, nullptr, &present),
            TALOS_RT_OK);
  ASSERT_EQ(present, 1u);

  // Attach live element references to slot 0 of both containers.
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, talos_rt_object_from_managed_word(beforeRow[0]), 0,
                nullptr, 0, 0, nullptr, nullptr, 0, &rowRef),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, talos_rt_object_from_managed_word(beforeEntry[0]), 0,
                nullptr, 0, 0, nullptr, nullptr, 0, &mapRef),
            TALOS_RT_OK);

  uint64_t rowEpoch = talos_rt_v1_container_epoch(rows);
  uint64_t mapEpoch = talos_rt_v1_container_epoch(map);

  // Owned write that preserves slot 0 and publishes empty slot 1 keeps slot 0.
  talos_rt_managed_word_v1 siblingRow[2]{
      beforeRow[0], talos_rt_managed_word_from_object(empty)};
  talos_rt_managed_word_v1 siblingEntry[2]{
      beforeEntry[0], talos_rt_managed_word_from_object(empty)};
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, rows, 0, nullptr, siblingRow, nullptr, 0,
                TALOS_RT_CONTAINER_WRITE_OWNED),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, map, 0, &key, siblingEntry, nullptr, 0,
                TALOS_RT_CONTAINER_WRITE_OWNED),
            TALOS_RT_OK);
  talos_rt_managed_word_v1 midRow[2]{}, midEntry[2]{};
  ASSERT_EQ(talos_rt_v1_container_read(rows, 0, midRow, nullptr), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_read(map, &key, midEntry, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(midRow[0], beforeRow[0]);
  EXPECT_EQ(midEntry[0], beforeEntry[0]);
  EXPECT_EQ(talos_rt_v1_container_epoch(rows), rowEpoch);
  EXPECT_EQ(talos_rt_v1_container_epoch(map), mapEpoch);

  // Equal write that replaces slot 0 outdates its handle without bumping epoch.
  talos_rt_managed_word_v1 replaceOwned[2]{
      talos_rt_managed_word_from_object(fresh), midRow[1]};
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, rows, 0, nullptr, replaceOwned, nullptr, 0,
                TALOS_RT_CONTAINER_WRITE_OWNED),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, map, 0, &key,
                                                replaceOwned, nullptr, 0, 0),
            TALOS_RT_OK);
  talos_rt_managed_word_v1 afterRow[2]{}, afterEntry[2]{};
  ASSERT_EQ(talos_rt_v1_container_read(rows, 0, afterRow, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_read(map, &key, afterEntry, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_NE(afterRow[0], beforeRow[0]);
  EXPECT_NE(afterEntry[0], beforeEntry[0]);
  EXPECT_EQ(talos_rt_v1_container_epoch(rows), rowEpoch);
  EXPECT_EQ(talos_rt_v1_container_epoch(map), mapEpoch);

  for (unsigned i = 8; i-- != 0;)
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
}

// IEEE 1800-2023 7.6, 7.10.3, 9.4.2, 13.5.2: clone_changed keeps an equal
// nested container (waking nobody) while outdating any live inner element
// references onto an isolated copy.
TEST_F(ManagedValueTest, CloneChangedUsesNestedLiveReferenceRule) {
  const talos_rt_trace_entry_v1 handleEntry{
      0, 0, 1, TALOS_RT_TRACE_STRONG, TALOS_RT_MANAGED_SLOT_CONTAINER, nullptr};
  const talos_rt_trace_layout_v1 handleLayout{
      TALOS_RT_VERSION,
      0,
      sizeof(talos_rt_managed_word_v1),
      alignof(talos_rt_managed_word_v1),
      &handleEntry,
      1};
  const talos_rt_element_type_v1 queueHandleElement{
      TALOS_RT_VERSION,
      TALOS_RT_ELEMENT_CONTAINER_HANDLE,
      91004,
      0,
      0,
      sizeof(talos_rt_managed_word_v1),
      alignof(talos_rt_managed_word_v1),
      0,
      &handleLayout,
      nullptr};
  talos_rt_object_v1 *objects[6] = {};
  auto &[inner1, inner2, outer1, outer2, result, innerRef] = objects;
  talos_rt_gc_root_v1 roots[6]{};
  for (unsigned i = 0; i != 6; ++i)
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &objects[i]),
              TALOS_RT_OK);

  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &inner1),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &inner2),
            TALOS_RT_OK);
  uint64_t seven = 7;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, inner1, 0, &seven, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, inner2, 0, &seven, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &queueHandleElement, UINT64_MAX,
                                     &outer1),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &queueHandleElement, UINT64_MAX,
                                     &outer2),
            TALOS_RT_OK);
  talos_rt_managed_word_v1 w1 = talos_rt_managed_word_from_object(inner1);
  talos_rt_managed_word_v1 w2 = talos_rt_managed_word_from_object(inner2);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, outer1, 0, &w1, nullptr), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, outer2, 0, &w2, nullptr), TALOS_RT_OK);

  // Without live references, assigning an equal nested queue keeps outer1.
  ASSERT_EQ(talos_rt_v1_container_clone_changed(lane, outer2, outer1, &result),
            TALOS_RT_OK);
  EXPECT_EQ(result, outer1);

  // With a live reference inside outer1[0], assigning outer2 keeps outer1
  // (waking nobody) while outdating innerRef onto a detached copy.
  talos_rt_managed_word_v1 storedInner = 0;
  ASSERT_EQ(talos_rt_v1_container_read(outer1, 0, &storedInner, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, talos_rt_object_from_managed_word(storedInner), 0,
                nullptr, 0, 0, nullptr, nullptr, 0, &innerRef),
            TALOS_RT_OK);
  result = nullptr;
  ASSERT_EQ(talos_rt_v1_container_clone_changed(lane, outer2, outer1, &result),
            TALOS_RT_OK);
  EXPECT_EQ(result, outer1);
  uint64_t updated = 99, read = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, innerRef, &updated, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_read(
                talos_rt_object_from_managed_word(storedInner), 0, &read,
                nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(read, 7u);
  ASSERT_EQ(talos_rt_v1_reference_path_load(innerRef, &read, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(read, 99u);

  for (unsigned i = 6; i-- != 0;)
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
}

// Owned writes preserve sibling containers (7.10.3, 13.5.2).
TEST_F(ManagedValueTest, CheckedOwnedElementWrites) {
  struct Rec {
    talos_rt_managed_word_v1 q;
    double r;
  };
  const talos_rt_trace_entry_v1 recTrace{
      0, 0, 1, TALOS_RT_TRACE_STRONG, TALOS_RT_MANAGED_SLOT_CONTAINER, nullptr};
  const talos_rt_trace_layout_v1 recLayout{
      TALOS_RT_VERSION, 0, sizeof(Rec), alignof(Rec), &recTrace, 1};
  const talos_rt_element_type_v1 recElement{TALOS_RT_VERSION,
                                            TALOS_RT_ELEMENT_AGGREGATE,
                                            91020,
                                            0,
                                            0,
                                            sizeof(Rec),
                                            alignof(Rec),
                                            sizeof(Rec) * 8,
                                            &recLayout,
                                            nullptr};

  talos_rt_object_v1 *objects[4] = {};
  auto &[inner, rows, map, elemRef] = objects;
  talos_rt_gc_root_v1 roots[4]{};
  for (unsigned i = 0; i != 4; ++i)
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &objects[i]),
              TALOS_RT_OK);

  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &inner),
            TALOS_RT_OK);
  uint64_t five = 5;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, inner, 0, &five, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &recElement, 1, &rows),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &recElement,
                                     TALOS_RT_ASSOC_KEY_UNSIGNED, 32, &map),
            TALOS_RT_OK);

  double nanVal = 0.0;
  uint64_t nanBits = UINT64_C(0x7ff8000000000001);
  std::memcpy(&nanVal, &nanBits, sizeof(nanVal));
  Rec init{talos_rt_managed_word_from_object(inner), nanVal};
  talos_rt_assoc_key_v1 key{TALOS_RT_ASSOC_KEY_UNSIGNED, 0, 32, {1}, {0}, 0};

  EXPECT_EQ(talos_rt_v1_container_write_element(lane, rows, 0, nullptr, &init,
                                                nullptr, sizeof(Rec), 1u << 10),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_container_write_element(
                lane, map, 0, &key, &init, nullptr, sizeof(Rec) - 1,
                TALOS_RT_CONTAINER_WRITE_CHECKED),
            TALOS_RT_INVALID_ARGUMENT);

  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, rows, 0, nullptr, &init, nullptr, sizeof(Rec),
                TALOS_RT_CONTAINER_WRITE_CHECKED),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, map, 0, &key, &init, nullptr, sizeof(Rec),
                TALOS_RT_CONTAINER_WRITE_CHECKED),
            TALOS_RT_OK);

  Rec storedRow{}, storedMap{};
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_container_read(rows, 0, &storedRow, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_read(map, &key, &storedMap, nullptr, &present),
            TALOS_RT_OK);
  ASSERT_EQ(present, 1u);

  // An identical NaN leaves the epoch alone.
  uint64_t rowEpoch = talos_rt_v1_container_epoch(rows);
  uint64_t mapEpoch = talos_rt_v1_container_epoch(map);
  uint32_t partFlags = TALOS_RT_CONTAINER_WRITE_OWNED |
                       TALOS_RT_CONTAINER_WRITE_CHECKED;
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, rows, 0, nullptr, &storedRow, nullptr, sizeof(Rec),
                partFlags),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(
                lane, map, 0, &key, &storedMap, nullptr, sizeof(Rec),
                partFlags),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_epoch(rows), rowEpoch);
  EXPECT_EQ(talos_rt_v1_container_epoch(map), mapEpoch);

  // A different payload advances the epoch and keeps the sibling queue.
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, talos_rt_object_from_managed_word(storedRow.q), 0,
                nullptr, 0, 0, nullptr, nullptr, 0, &elemRef),
            TALOS_RT_OK);
  ++nanBits;
  std::memcpy(&storedRow.r, &nanBits, sizeof(nanBits));
  storedMap.r = storedRow.r;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, rows, 0, nullptr,
                                                &storedRow, nullptr,
                                                sizeof(Rec), partFlags),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, map, 0, &key, &storedMap,
                                                nullptr, sizeof(Rec),
                                                partFlags),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_epoch(rows), rowEpoch + 1);
  EXPECT_EQ(talos_rt_v1_container_epoch(map), mapEpoch + 1);

  Rec afterRow{}, afterMap{};
  ASSERT_EQ(talos_rt_v1_container_read(rows, 0, &afterRow, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_read(map, &key, &afterMap, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(afterRow.q, storedRow.q);
  EXPECT_EQ(afterMap.q, storedMap.q);

  for (unsigned i = 4; i-- != 0;)
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
}

TEST_F(ManagedValueTest, TaggedNBAComparesTheValueAtCommit) {
  ManagedExecutionScope scope(context);
  auto *active = scope.getLane();
  ASSERT_NE(active, nullptr);
  talos_rt_object_v1 *queue = nullptr, *path = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(active, &wordElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(active, &root, &queue), TALOS_RT_OK);
  uint64_t n = 1;
  ASSERT_EQ(talos_rt_v1_queue_push(active, queue, 0, &n, nullptr), TALOS_RT_OK);
  talos_rt_object_v1 *copy = nullptr;
  ASSERT_EQ(talos_rt_v1_container_clone(active, queue, &copy), TALOS_RT_OK);
  talos_rt_gc_root_v1 copyRoot{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(active, &copyRoot, &copy), TALOS_RT_OK);
  const talos_rt_element_trace_slot_v1 slot{0, TALOS_RT_MANAGED_SLOT_CONTAINER,
                                            0};
  uint64_t state[2] = {talos_rt_managed_word_from_object(queue), 1};
  auto *bytes = reinterpret_cast<uint8_t *>(state);
  uint64_t variable;
  ASSERT_EQ(
      talos_rt_v1_native_state_alloc(context, 66, bytes, nullptr, &variable),
      TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_reference_path_aggregate_element_create(
                active, nullptr, variable, 0, bytes, nullptr, 66, 0, 0, 0, 66,
                66, 9, 0, 9343, TALOS_RT_ELEMENT_AGGREGATE, 0, 9, 1, 66, &slot,
                1, &path),
            TALOS_RT_OK);
  uint64_t next[2] = {talos_rt_managed_word_from_object(copy), 1};
  ASSERT_EQ(talos_rt_v1_scheduler_managed_nba(context, path, UINT64_MAX, next,
                                              nullptr, 9, 0),
            TALOS_RT_OK);
  auto update = context->scheduledManagedNBAs.pop(TALOS_RT_REGION_NBA);
  ASSERT_EQ(talos_rt_apply_managed_nba(context, update), TALOS_RT_OK);
  uint64_t loaded[2]{};
  uint32_t present;
  ASSERT_EQ(talos_rt_v1_reference_path_load(path, loaded, nullptr, &present),
            TALOS_RT_OK);
  EXPECT_EQ(present, 1u);
  EXPECT_EQ(loaded[0], state[0]);
  EXPECT_EQ(loaded[1], 1u);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(active, &copyRoot), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_gc_root_pop(active, &root), TALOS_RT_OK);
}

// IEEE 1800-2023 7.4.5 Table 7-1, 7.4.6, 13.5.2: an element reference rooted
// beneath an out-of-bounds AggregateElement ancestor must still construct and
// read its materialized default queue element without returning INVALID_HANDLE.
TEST_F(ManagedValueTest, OutOfBoundsAggregateAncestorReferenceHasValidIdentity) {
  talos_rt_object_v1 *objects[4] = {};
  auto &[queue, oobRow, memberView, elemRef] = objects;
  talos_rt_gc_root_v1 roots[4]{};
  for (unsigned i = 0; i != 4; ++i)
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &objects[i]),
              TALOS_RT_OK);

  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &queue),
            TALOS_RT_OK);
  uint64_t first = 13, second = 23;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &first, nullptr),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_push(lane, queue, 0, &second, nullptr),
            TALOS_RT_OK);

  uint8_t state[16] = {};
  // Out-of-bounds fixed array select: index 3 outside [0:1] of two 64-bit
  // elements.
  ASSERT_EQ(talos_rt_v1_reference_path_aggregate_element_create(
                lane, nullptr, 0, 0, state, nullptr, 128, /*index=*/3,
                /*left=*/0, /*right=*/1, /*elementSpan=*/64,
                /*ownerBitWidth=*/128, /*ownerPlaneSize=*/16,
                /*ownerFourState=*/0, 91010, TALOS_RT_ELEMENT_CONTAINER_HANDLE,
                0, sizeof(talos_rt_managed_word_v1),
                alignof(talos_rt_managed_word_v1), 0, nullptr, 0, &oobRow),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_reference_path_aggregate_element_create(
                lane, oobRow, 0, 2, nullptr, nullptr, 0, /*index=*/0,
                /*left=*/0, /*right=*/0, /*elementSpan=*/64,
                /*ownerBitWidth=*/64, /*ownerPlaneSize=*/8,
                /*ownerFourState=*/0, 91011, TALOS_RT_ELEMENT_CONTAINER_HANDLE,
                0, sizeof(talos_rt_managed_word_v1),
                alignof(talos_rt_managed_word_v1), 0, nullptr, 0, &memberView),
            TALOS_RT_OK);

  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, queue, 1, memberView, 0, 2, nullptr, nullptr, 0,
                &elemRef),
            TALOS_RT_OK);
  ASSERT_NE(elemRef, nullptr);
  uint64_t loaded = 0;
  uint32_t present = 0;
  ASSERT_EQ(talos_rt_v1_reference_path_load(elemRef, &loaded, nullptr,
                                            &present),
            TALOS_RT_OK);
  EXPECT_EQ(loaded, 23u);

  for (unsigned i = 4; i-- != 0;)
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
}

// IEEE 1800-2023 7.8.6, 7.9.11: a reference path to an associative array entry
// with an invalid (X/Z) key must isolate containers from a user default so
// mutating through the reference never mutates the array's default, for both
// 4-state integral keys and wildcard keys.
TEST_F(ManagedValueTest, InvalidAssocKeyReferenceIsolatesDefaultContainer) {
  const talos_rt_trace_entry_v1 handleEntry{
      0, 0, 1, TALOS_RT_TRACE_STRONG, TALOS_RT_MANAGED_SLOT_CONTAINER, nullptr};
  const talos_rt_trace_layout_v1 handleLayout{
      TALOS_RT_VERSION,
      0,
      sizeof(talos_rt_managed_word_v1),
      alignof(talos_rt_managed_word_v1),
      &handleEntry,
      1};
  const talos_rt_element_type_v1 queueHandleElement{
      TALOS_RT_VERSION,
      TALOS_RT_ELEMENT_CONTAINER_HANDLE,
      91012,
      0,
      0,
      sizeof(talos_rt_managed_word_v1),
      alignof(talos_rt_managed_word_v1),
      0,
      &handleLayout,
      nullptr};
  const talos_rt_element_type_v1 logic4Element{TALOS_RT_VERSION,
                                               TALOS_RT_ELEMENT_LOGIC,
                                               91013,
                                               TALOS_RT_ELEMENT_FOUR_STATE,
                                               0,
                                               1,
                                               1,
                                               4,
                                               nullptr,
                                               nullptr};
  talos_rt_object_v1 *objects[6] = {};
  auto &[seed, map4, mapWild, wildBox, ref4, refWild] = objects;
  talos_rt_gc_root_v1 roots[6]{};
  for (unsigned i = 0; i != 6; ++i)
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &objects[i]),
              TALOS_RT_OK);

  ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &seed),
            TALOS_RT_OK);
  uint64_t seven = 7;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, seed, 0, &seven, nullptr),
            TALOS_RT_OK);
  talos_rt_managed_word_v1 seedWord = talos_rt_managed_word_from_object(seed);

  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &queueHandleElement,
                                     TALOS_RT_ASSOC_KEY_UNSIGNED, 4, &map4),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_set_default(lane, map4, &seedWord, nullptr),
            TALOS_RT_OK);

  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &queueHandleElement,
                                     TALOS_RT_ASSOC_KEY_WILDCARD, 0, &mapWild),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_set_default(lane, mapWild, &seedWord, nullptr),
            TALOS_RT_OK);

  // 4-state key with X bit.
  talos_rt_assoc_key_v1 badKey4{};
  badKey4.kind = TALOS_RT_ASSOC_KEY_UNSIGNED;
  badKey4.width = 4;
  badKey4.value = 1;
  badKey4.unknown = 8;
  ASSERT_EQ(talos_rt_v1_reference_path_assoc_create(
                lane, map4, &badKey4, nullptr, 0, 0, nullptr, nullptr, 0,
                &ref4),
            TALOS_RT_OK);
  talos_rt_managed_word_v1 loadedWord = 0;
  uint32_t present = 1;
  ASSERT_EQ(
      talos_rt_v1_reference_path_load(ref4, &loadedWord, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(present, 0u);
  ASSERT_NE(loadedWord, 0u);
  uint64_t eighteen = 18;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, talos_rt_object_from_managed_word(loadedWord), 0, nullptr, &eighteen, nullptr, 0, 0),
            TALOS_RT_OK);

  // Wildcard key boxed as a 1-element 4-state dynamic array with X bit.
  ASSERT_EQ(
      talos_rt_v1_dynamic_array_create(lane, &logic4Element, 1, &wildBox),
      TALOS_RT_OK);
  uint8_t valByte = 1, unkByte = 8;
  ASSERT_EQ(
      talos_rt_v1_container_write_element(lane, wildBox, 0, nullptr, &valByte, &unkByte, 0, 0),
      TALOS_RT_OK);
  talos_rt_assoc_key_v1 badWild{};
  badWild.kind = TALOS_RT_ASSOC_KEY_WILDCARD;
  badWild.object = wildBox;
  ASSERT_EQ(talos_rt_v1_reference_path_assoc_create(
                lane, mapWild, &badWild, nullptr, 0, 0, nullptr, nullptr, 0,
                &refWild),
            TALOS_RT_OK);
  loadedWord = 0;
  present = 1;
  ASSERT_EQ(
      talos_rt_v1_reference_path_load(refWild, &loadedWord, nullptr, &present),
      TALOS_RT_OK);
  EXPECT_EQ(present, 0u);
  ASSERT_NE(loadedWord, 0u);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, talos_rt_object_from_managed_word(loadedWord), 0, nullptr, &eighteen, nullptr, 0, 0),
            TALOS_RT_OK);

  // Both maps' defaults must still hold 7, with 0 entries allocated.
  talos_rt_assoc_key_v1 goodKey4{};
  goodKey4.kind = TALOS_RT_ASSOC_KEY_UNSIGNED;
  goodKey4.width = 4;
  goodKey4.value = 3;
  talos_rt_managed_word_v1 defaultQ4 = 0;
  ASSERT_EQ(talos_rt_v1_assoc_read(map4, &goodKey4, &defaultQ4, nullptr,
                                   &present),
            TALOS_RT_OK);
  uint64_t check = 0;
  ASSERT_EQ(talos_rt_v1_container_read(
                talos_rt_object_from_managed_word(defaultQ4), 0, &check,
                nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(check, 7u);
  EXPECT_EQ(talos_rt_v1_container_size(map4), 0u);

  uint8_t goodValByte = 3, goodUnkByte = 0;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, wildBox, 0, nullptr, &goodValByte, &goodUnkByte, 0, 0),
            TALOS_RT_OK);
  talos_rt_managed_word_v1 defaultQWild = 0;
  ASSERT_EQ(talos_rt_v1_assoc_read(mapWild, &badWild, &defaultQWild, nullptr,
                                   &present),
            TALOS_RT_OK);
  check = 0;
  ASSERT_EQ(talos_rt_v1_container_read(
                talos_rt_object_from_managed_word(defaultQWild), 0, &check,
                nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(check, 7u);
  EXPECT_EQ(talos_rt_v1_container_size(mapWild), 0u);

  for (unsigned i = 6; i-- != 0;)
    EXPECT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
}

// IEEE 1800-2023 9.2.2.2.1, 11.5.3: a wait for some bits of one element ends
// only when these bits differ, also when the variable gets another array.
TEST(ElementWatchTest, WakesOnlyForTheWatchedBits) {
  talos_rt_execution_descriptor_v1 execution{};
  execution.version = TALOS_RT_VERSION;
  execution.state_bit_count = 64;
  talos_rt_context *context = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 64),
            TALOS_RT_OK);
  const uint64_t variable = talos_rt_v1_native_state_static_handle(1);
  talos_rt_gc_lane_v1 *lane = nullptr;
  ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  talos_rt_object_v1 *arrays[2]{};
  talos_rt_gc_root_v1 roots[2]{};
  for (int i = 0; i != 2; ++i) {
    ASSERT_EQ(
        talos_rt_v1_dynamic_array_create(lane, &wordElement, 2, &arrays[i]),
        TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &arrays[i]),
              TALOS_RT_OK);
  }
  auto assign = [&](talos_rt_object_v1 *array) {
    context->stateValue[0] = talos_rt_managed_word_from_object(array);
    talos_rt_v1_scheduler_signal(context, variable, 64, TALOS_RT_SIGNAL_CHANGE);
  };
  // Bits [3:0] of element 0, while the variable holds no array.
  const uint64_t token =
      talos_rt_v1_element_watch(context, variable, 0, 0, 4, 0);
  ASSERT_NE(token, 0u);
  EXPECT_EQ(talos_rt_v1_element_watch(context, variable, 0, 0, 4, 0), token);
  EXPECT_NE(talos_rt_v1_element_watch(context, variable, 1, 0, 4, 0), token);
  SignalWaitLatch latch{};
  latch.armed = true;
  SignalSubscription waiter{};
  waiter.latch = &latch;
  waiter.waiterToken = 1;
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    context->managedWatchWaiters[token].insert(&waiter);
  }
  auto write = [&](talos_rt_object_v1 *array, int64_t index, uint64_t value) {
    EXPECT_EQ(talos_rt_v1_container_write_element(lane, array, index, nullptr,
                                                  &value, nullptr, 0, 0),
              TALOS_RT_OK);
  };
  auto woken = [&] { return std::exchange(latch.triggered, false); };

  assign(arrays[0]);
  EXPECT_FALSE(woken());
  write(arrays[0], 1, 5);
  EXPECT_FALSE(woken());
  write(arrays[0], 0, 1);
  EXPECT_TRUE(woken());
  write(arrays[0], 0, 17);
  EXPECT_FALSE(woken());

  // An equal element of another array wakes nobody, and its writes count.
  write(arrays[1], 0, 1);
  assign(arrays[1]);
  EXPECT_FALSE(woken());
  write(arrays[0], 0, 2);
  EXPECT_FALSE(woken());
  write(arrays[1], 0, 2);
  EXPECT_TRUE(woken());
  write(arrays[0], 0, 3);
  assign(arrays[0]);
  EXPECT_TRUE(woken());

  // A shorter array leaves the default value.
  ASSERT_EQ(talos_rt_v1_dynamic_array_resize(lane, arrays[0], 0), TALOS_RT_OK);
  EXPECT_TRUE(woken());
  EXPECT_EQ(context->schedulerStatus, TALOS_RT_OK);
  {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    context->managedWatchWaiters.erase(token);
  }
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[1]), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[0]), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
  talos_rt_v1_context_destroy(context);
}

class ElementGroupTest : public testing::Test {
protected:
  talos_rt_context *context = nullptr;
  talos_rt_gc_lane_v1 *lane = nullptr;
  uint64_t signal = talos_rt_v1_native_state_static_handle(1);
  SignalWaitLatch latch[2]{};
  SignalSubscription waiter[2]{};
  uint64_t tokens[2]{};

  void SetUp() override {
    talos_rt_execution_descriptor_v1 execution{};
    execution.version = TALOS_RT_VERSION;
    execution.state_bit_count = 64;
    ASSERT_EQ(talos_rt_v1_context_create_for_design(&execution, &context),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_native_state_register_static(context, 1, 0, 64),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_create(context, &lane), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_lane_enter(lane), TALOS_RT_OK);
  }
  void assign(talos_rt_object_v1 *array) {
    context->stateValue[0] = talos_rt_managed_word_from_object(array);
    talos_rt_v1_scheduler_signal(context, signal, 64, TALOS_RT_SIGNAL_CHANGE);
  }
  template <size_t N>
  void arm(unsigned index, const uint64_t (&table)[N], unsigned flags = 0) {
    uint64_t token = talos_rt_v1_element_watch_group(context, signal, table,
                                                     sizeof(table), flags);
    ASSERT_NE(token, 0u);
    std::vector<uint64_t> copy(table, table + N);
    EXPECT_EQ(token, talos_rt_v1_element_watch_group(
                         context, signal, copy.data(), sizeof(table), flags));
    tokens[index] = token;
    latch[index].armed = true;
    waiter[index].latch = &latch[index];
    waiter[index].waiterToken = 1 + index;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    context->managedWatchWaiters[token].insert(&waiter[index]);
  }
  unsigned woken() {
    return unsigned(std::exchange(latch[0].triggered, false)) +
           2 * unsigned(std::exchange(latch[1].triggered, false));
  }
  void TearDown() override {
    for (auto token : tokens)
      if (token)
        context->managedWatchWaiters.erase(token);
    EXPECT_EQ(context->schedulerStatus, TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_gc_lane_leave(lane), TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_gc_lane_destroy(lane), TALOS_RT_OK);
    talos_rt_v1_context_destroy(context);
  }
};

TEST_F(ElementGroupTest, OverlapPulsesShiftsAndEqualReplacement) {
  talos_rt_object_v1 *q[2]{};
  talos_rt_gc_root_v1 roots[2]{};
  for (int i = 0; i != 2; ++i) {
    ASSERT_EQ(talos_rt_v1_queue_create(lane, &wordElement, UINT64_MAX, &q[i]),
              TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[i], &q[i]), TALOS_RT_OK);
    for (uint64_t value : {1, 2, 3})
      ASSERT_EQ(talos_rt_v1_queue_push(lane, q[i], 0, &value, nullptr),
                TALOS_RT_OK);
  }
  assign(q[0]);
  uint64_t left[] = {0, 0, 4, 1, 0, 4};
  uint64_t right[] = {1, 0, 4, 2, 0, 4};
  arm(0, left);
  arm(1, right);
  EXPECT_NE(tokens[0], tokens[1]);
  auto write = [&](int array, int index, uint64_t value) {
    ASSERT_EQ(talos_rt_v1_container_write_element(
                  lane, q[array], index, nullptr, &value, nullptr, 0, 0),
              TALOS_RT_OK);
  };
  write(0, 1, 18);
  assign(q[1]);
  write(0, 1, 5);
  EXPECT_EQ(woken(), 0u);
  write(1, 1, 6);
  write(1, 1, 2);
  EXPECT_EQ(woken(), 3u);
  write(1, 0, 4);
  EXPECT_EQ(woken(), 1u);
  ASSERT_EQ(talos_rt_v1_container_swap(q[1], 0, 2), TALOS_RT_OK);
  EXPECT_EQ(woken(), 3u);
  ASSERT_EQ(talos_rt_v1_container_swap(q[1], 0, 0), TALOS_RT_OK);
  EXPECT_EQ(woken(), 0u);
  uint64_t value = 3;
  ASSERT_EQ(talos_rt_v1_queue_push(lane, q[1], 1, &value, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(woken(), 3u);
  ASSERT_EQ(talos_rt_v1_queue_delete_index(q[1], 2), TALOS_RT_OK);
  EXPECT_EQ(woken(), 2u);
  talos_rt_object_v1 *path = nullptr;
  ASSERT_EQ(talos_rt_v1_reference_path_index_create(
                lane, q[1], 1, nullptr, 0, 0, nullptr, nullptr, 0, &path),
            TALOS_RT_OK);
  value = 7;
  ASSERT_EQ(talos_rt_v1_reference_path_store(lane, path, &value, nullptr),
            TALOS_RT_OK);
  EXPECT_EQ(woken(), 3u);
  for (int i = 2; i--;)
    ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[i]), TALOS_RT_OK);
}

TEST_F(ElementGroupTest, RealBitsIncludeSignedZeroAndNaNPayload) {
  const talos_rt_element_type_v1 element{
      TALOS_RT_VERSION, TALOS_RT_ELEMENT_REAL, 901, 0,       0,
      sizeof(double),   alignof(double),       64,  nullptr, nullptr};
  talos_rt_object_v1 *array = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &element, 3, &array),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &array), TALOS_RT_OK);
  assign(array);
  uint64_t table[] = {0, 0, 64, 2, 0, 64};
  arm(0, table);
  auto store = [&](int index, uint64_t bits) {
    ASSERT_EQ(talos_rt_v1_container_write_element(lane, array, index, nullptr,
                                                  &bits, nullptr, 0, 0),
              TALOS_RT_OK);
  };
  store(0, uint64_t{1} << 63);
  EXPECT_EQ(woken(), 1u);
  store(1, uint64_t{1} << 63);
  EXPECT_EQ(woken(), 0u);
  store(2, 0x7ff8000000000001);
  EXPECT_EQ(woken(), 1u);
  store(2, 0x7ff8000000000001);
  EXPECT_EQ(woken(), 0u);
  store(2, 0x7ff8000000000002);
  EXPECT_EQ(woken(), 1u);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

TEST_F(ElementGroupTest, StringBytesDefaultsAndUnknownBits) {
  talos_rt_object_v1 *map = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &logicElement,
                                     TALOS_RT_ASSOC_KEY_STRING, 0, &map),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 root{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &root, &map), TALOS_RT_OK);
  uint8_t value = 0, unknown = 0;
  ASSERT_EQ(talos_rt_v1_assoc_set_default(lane, map, &value, &unknown),
            TALOS_RT_OK);
  assign(map);
  uint64_t table[] = {0, 0, 1, 9, 1, 2, 0, 0};
  std::memcpy(table + 6, "long name", 9);
  arm(0, table, 3);
  auto key = [&](const char *text) {
    talos_rt_assoc_key_v1 k{};
    k.kind = TALOS_RT_ASSOC_KEY_STRING;
    EXPECT_EQ(
        talos_rt_v1_string_create(lane, text, std::strlen(text), &k.string),
        TALOS_RT_OK);
    return k;
  };
  auto write = [&](const char *text) {
    auto k = key(text);
    EXPECT_EQ(talos_rt_v1_container_write_element(lane, map, 0, &k, &value,
                                                  &unknown, 0, 0),
              TALOS_RT_OK);
  };
  write("long name");
  value = 8;
  write("long name");
  value = 2;
  write("long names");
  EXPECT_EQ(woken(), 0u);
  value = 0;
  unknown = 2;
  write("long name");
  EXPECT_EQ(woken(), 1u);
  auto k = key("long name");
  ASSERT_EQ(talos_rt_v1_assoc_delete(map, &k), TALOS_RT_OK);
  EXPECT_EQ(woken(), 1u);
  value = 1;
  unknown = 0;
  write("");
  EXPECT_EQ(woken(), 1u);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &root), TALOS_RT_OK);
}

TEST_F(ElementGroupTest, CaseEqualityCoversAssocRealAndAggregateContainers) {
  // Associative arrays: null vs empty, defaults, and entries.
  talos_rt_object_v1 *a = nullptr, *b = nullptr;
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &logicElement,
                                     TALOS_RT_ASSOC_KEY_SIGNED, 32, &a),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_assoc_create(lane, &logicElement,
                                     TALOS_RT_ASSOC_KEY_SIGNED, 32, &b),
            TALOS_RT_OK);
  talos_rt_gc_root_v1 roots[2]{};
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[0], &a), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[1], &b), TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_equal(nullptr, a, 1), 1u);
  EXPECT_EQ(talos_rt_v1_container_equal(a, b, 1), 1u);
  uint8_t defVal = 2, defUnk = 0;
  ASSERT_EQ(talos_rt_v1_assoc_set_default(lane, a, &defVal, &defUnk),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_equal(nullptr, a, 1), 0u);
  EXPECT_EQ(talos_rt_v1_container_equal(a, b, 1), 0u);
  ASSERT_EQ(talos_rt_v1_assoc_set_default(lane, b, &defVal, &defUnk),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_equal(a, b, 1), 1u);
  talos_rt_assoc_key_v1 key{};
  key.kind = TALOS_RT_ASSOC_KEY_SIGNED;
  key.width = 32;
  key.value = 7;
  uint8_t val = 11, unk = 0;
  ASSERT_EQ(
      talos_rt_v1_container_write_element(lane, a, 0, &key, &val, &unk, 0, 0),
      TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_equal(a, b, 1), 0u);
  ASSERT_EQ(
      talos_rt_v1_container_write_element(lane, b, 0, &key, &val, &unk, 0, 0),
      TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_equal(a, b, 1), 1u);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[1]), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[0]), TALOS_RT_OK);

  // Real dynamic arrays: signed zero and NaN payloads compare bit-exact.
  const talos_rt_element_type_v1 realElem{
      TALOS_RT_VERSION, TALOS_RT_ELEMENT_REAL, 902, 0,       0,
      sizeof(double),   alignof(double),       64,  nullptr, nullptr};
  talos_rt_object_v1 *ra = nullptr, *rb = nullptr;
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &realElem, 1, &ra),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_dynamic_array_create(lane, &realElem, 1, &rb),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[0], &ra), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[1], &rb), TALOS_RT_OK);
  uint64_t posZero = 0, negZero = uint64_t{1} << 63;
  uint64_t nan1 = 0x7ff8000000000001ULL, nan2 = 0x7ff8000000000002ULL;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, ra, 0, nullptr, &posZero,
                                                nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, rb, 0, nullptr, &negZero,
                                                nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_equal(ra, rb, 1), 0u);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, ra, 0, nullptr, &nan1,
                                                nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, rb, 0, nullptr, &nan1,
                                                nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_equal(ra, rb, 1), 1u);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, rb, 0, nullptr, &nan2,
                                                nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_equal(ra, rb, 1), 0u);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[1]), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[0]), TALOS_RT_OK);

  // Unpacked 160-bit aggregate queues compare stored value bytes.
  const talos_rt_element_type_v1 aggElem{TALOS_RT_VERSION,
                                         TALOS_RT_ELEMENT_AGGREGATE,
                                         903,
                                         0,
                                         0,
                                         20,
                                         4,
                                         160,
                                         nullptr,
                                         nullptr};
  talos_rt_object_v1 *qa = nullptr, *qb = nullptr;
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &aggElem, 0, &qa), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_queue_create(lane, &aggElem, 0, &qb), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[0], &qa), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_push(lane, &roots[1], &qb), TALOS_RT_OK);
  std::array<uint8_t, 20> bytesA{}, bytesB{};
  bytesA[0] = 11;
  bytesA[19] = 7;
  bytesB = bytesA;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, qa, 0, nullptr,
                                                bytesA.data(), nullptr, 0, 0),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, qb, 0, nullptr,
                                                bytesB.data(), nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_equal(qa, qb, 1), 1u);
  bytesB[19] = 8;
  ASSERT_EQ(talos_rt_v1_container_write_element(lane, qb, 0, nullptr,
                                                bytesB.data(), nullptr, 0, 0),
            TALOS_RT_OK);
  EXPECT_EQ(talos_rt_v1_container_equal(qa, qb, 1), 0u);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[1]), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_gc_root_pop(lane, &roots[0]), TALOS_RT_OK);
}

} // namespace
