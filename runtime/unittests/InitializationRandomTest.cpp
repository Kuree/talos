//===- InitializationRandomTest.cpp - IEEE 18.14.1 scope streams --------===//

#include "../lib/ProcessValidation.h"
#include "../lib/RuntimeInternal.h"
#include "talos/Runtime/Runtime.h"
#include "gtest/gtest.h"

namespace {

talos_rt_status requirements(uint64_t *size, uint64_t *alignment) {
  *size = 0;
  *alignment = 8;
  return TALOS_RT_OK;
}

talos_rt_status execute(talos_rt_process_instance_v1 *instance) {
  *instance->action = {TALOS_RT_FRAGMENT_TERMINATE, 0, 0, 0, 0, 0};
  return TALOS_RT_OK;
}

void destroy(talos_rt_process_instance_v1 *) {}

class InitializationRandomTest : public ::testing::Test {
protected:
  void SetUp() override {
    ASSERT_EQ(talos_rt_v1_context_create(&context), TALOS_RT_OK);
    ASSERT_EQ(talos_rt_v1_context_seed(context, 9876), TALOS_RT_OK);
    layout = {TALOS_RT_VERSION, 0, 0, 8, nullptr, 0, 1, &continuation, 0};
    layout.checksum = talos::process::layoutChecksum(layout);
    descriptor = {{TALOS_RT_DESCRIPTOR_PROCESS, 0, 17},
                  TALOS_RT_VERSION,
                  0,
                  TALOS_RT_TIER_MASK_NATIVE,
                  0,
                  &layout,
                  requirements,
                  execute,
                  destroy,
                  nullptr,
                  nullptr,
                  nullptr};
  }
  void TearDown() override { talos_rt_v1_context_destroy(context); }

  uint64_t enter(uint64_t scope) {
    uint64_t activation = 0;
    EXPECT_EQ(
        talos_rt_v1_random_initialization_enter(context, scope, &activation),
        TALOS_RT_OK);
    return activation;
  }
  void leave(uint64_t activation) {
    EXPECT_EQ(talos_rt_v1_random_initialization_leave(context, activation),
              TALOS_RT_OK);
  }
  uint64_t next() {
    uint64_t value = 0;
    EXPECT_EQ(talos_rt_v1_random_next(context, &value), TALOS_RT_OK);
    return value;
  }
  size_t add(uint32_t flags = 0) {
    talos_rt_process_instance_v1 *instance = nullptr;
    EXPECT_EQ(talos_rt_v1_process_instance_create(&descriptor, &instance),
              TALOS_RT_OK);
    EXPECT_EQ(talos_rt_v1_scheduler_add_planned(context, instance, flags, 0,
                                                nullptr, nullptr, 0),
              TALOS_RT_OK);
    return context->scheduledProcesses.size() - 1;
  }
  static void same(const talos_rt_random_state_v1 &left,
                   const talos_rt_random_state_v1 &right) {
    EXPECT_EQ(left.state, right.state);
    EXPECT_EQ(left.increment, right.increment);
  }

  talos_rt_context *context = nullptr;
  uint32_t continuation = 0;
  talos_rt_frame_layout_v1 layout{};
  talos_rt_process_descriptor_v1 descriptor{};
};

TEST_F(InitializationRandomTest,
       ScopesStartWithDefaultSeedAndResumeIndependently) {
  talos_rt_random_state_v1 reference{};
  talos_rt_v1_random_state_seed(&reference, 9876,
                                TALOS_RT_RANDOM_DEFAULT_INCREMENT >> 1);
  uint64_t expectedFirst = talos_rt_v1_random_state_next64(&reference);
  uint64_t a = enter(100);
  EXPECT_EQ(next(), expectedFirst);
  leave(a);
  a = enter(100);
  EXPECT_EQ(next(), talos_rt_v1_random_state_next64(&reference));
  for (unsigned i = 0; i != 40; ++i)
    (void)next();
  leave(a);
  uint64_t b = enter(200);
  EXPECT_EQ(next(), expectedFirst);
  leave(b);
  // Creating and drawing from scopes did not consume the context stream.
  EXPECT_EQ(next(), expectedFirst);
}

TEST_F(InitializationRandomTest,
       NestedBindingsRestoreStartupProcessAndStreams) {
  RandomStream startup = context->random;
  context->activeRandom = &startup;
  context->activeLogicalProcessToken = 42;
  uint64_t a = enter(10);
  EXPECT_EQ(context->activeLogicalProcessToken, 0u);
  (void)next();
  auto *aStream = context->activeRandom;
  auto aState = *aStream;
  uint64_t b = enter(20);
  (void)next();
  EXPECT_EQ(talos_rt_v1_random_initialization_leave(context, a),
            TALOS_RT_INVALID_LIFECYCLE);
  leave(b);
  EXPECT_EQ(context->activeRandom, aStream);
  same(*aStream, aState);
  leave(a);
  EXPECT_EQ(context->activeLogicalProcessToken, 42u);
  EXPECT_EQ(context->activeRandom, &startup);
  same(startup, context->random);
  context->activeRandom = nullptr;
  context->activeLogicalProcessToken = 0;
}

TEST_F(InitializationRandomTest, StaticRegistrationUsesContainingScope) {
  uint64_t a = enter(10);
  size_t first = add();
  auto firstState = context->scheduledProcesses[first].random;
  EXPECT_EQ(context->scheduledProcesses[first].initializationRandomScope, 10u);
  EXPECT_EQ(context->scheduledProcesses[first].parent, 0u);
  (void)add();
  (void)next();
  leave(a);
  uint64_t b = enter(20);
  size_t other = add();
  same(context->scheduledProcesses[other].random, firstState);
  leave(b);
}

TEST_F(InitializationRandomTest, SpawnTableRowsBindTheirScopes) {
  talos_rt_process_spawn_plan_v1 plan{
      &descriptor, 0, nullptr, nullptr, nullptr, 0, 0, UINT32_MAX, 0, 0, 0, 0, nullptr};
  const talos_rt_process_spawn_entry_v1 entries[] = {
      {&plan, 0, 10}, {&plan, 0, 0}, {&plan, 0, 20}, {&plan, 0, 10}};
  auto *activeRandom = context->activeRandom;
  ASSERT_EQ(talos_rt_v1_process_spawn_batch(context, entries, nullptr, 4),
            TALOS_RT_OK);
  EXPECT_EQ(context->initializationRandomScopes->activeScope, 0u);
  EXPECT_TRUE(context->initializationRandomScopes->activations.empty());
  EXPECT_EQ(context->activeRandom, activeRandom);

  // The same rows as separate enter/spawn/leave sequences.
  talos_rt_context *reference = nullptr;
  ASSERT_EQ(talos_rt_v1_context_create(&reference), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_context_seed(reference, 9876), TALOS_RT_OK);
  for (const auto &entry : entries) {
    uint64_t activation = 0;
    if (entry.initialization_scope)
      ASSERT_EQ(talos_rt_v1_random_initialization_enter(
                    reference, entry.initialization_scope, &activation),
                TALOS_RT_OK);
    EXPECT_NE(talos_rt_v1_process_spawn(reference, &plan, nullptr), 0u);
    if (entry.initialization_scope)
      ASSERT_EQ(talos_rt_v1_random_initialization_leave(reference, activation),
                TALOS_RT_OK);
  }
  ASSERT_EQ(context->scheduledProcesses.size(), 4u);
  ASSERT_EQ(reference->scheduledProcesses.size(), 4u);
  for (size_t index = 0; index != 4; ++index) {
    const auto &process = context->scheduledProcesses[index];
    EXPECT_EQ(process.initializationRandomScope,
              entries[index].initialization_scope);
    same(process.random, reference->scheduledProcesses[index].random);
  }
  same(context->random, reference->random);
  talos_rt_v1_context_destroy(reference);
}

TEST_F(InitializationRandomTest, SpawnTableStopsAtAFailedBinding) {
  talos_rt_process_spawn_plan_v1 plan{
      &descriptor, 0, nullptr, nullptr, nullptr, 0, 0, UINT32_MAX, 0, 0, 0, 0, nullptr};
  const talos_rt_process_spawn_entry_v1 entries[] = {{&plan, 0, 10},
                                                     {&plan, 0, 20}};
  ASSERT_EQ(talos_rt_v1_process_spawn_batch(context, entries, nullptr, 1),
            TALOS_RT_OK);
  context->initializationRandomScopes->nextToken = 0;
  EXPECT_EQ(talos_rt_v1_process_spawn_batch(context, entries + 1, nullptr, 1),
            TALOS_RT_OUT_OF_RESOURCES);
  EXPECT_EQ(context->scheduledProcesses.size(), 1u);
  EXPECT_EQ(talos_rt_v1_process_spawn_batch(nullptr, entries, nullptr, 1),
            TALOS_RT_INVALID_ARGUMENT);
}

TEST_F(InitializationRandomTest,
       DynamicChildrenBorrowTheirRunningParentStream) {
  uint64_t a = enter(10);
  size_t parent = add();
  auto parentState = context->scheduledProcesses[parent].random;
  context->activeLogicalProcessToken =
      context->scheduledProcesses[parent].token |
      TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
  context->activeRandom = nullptr;
  size_t child = add();
  EXPECT_EQ(context->scheduledProcesses[child].initializationRandomScope, 0u);
  EXPECT_EQ(context->scheduledProcesses[child].parent,
            context->activeLogicalProcessToken);
  EXPECT_NE(context->scheduledProcesses[parent].random.state,
            parentState.state);
  EXPECT_EQ(talos_rt_v1_random_seed(context, 123), TALOS_RT_OK);
  // Restore the scheduler binding that the primed startup actor borrowed.
  context->activeLogicalProcessToken = 0;
  context->activeRandom = &context->initializationRandomScopes->streams.at(10);
  leave(a);
}

TEST_F(InitializationRandomTest,
       ReseedingDormantNativeAndBytecodeRootsUsesScopes) {
  uint64_t a = enter(10);
  size_t first = add();
  size_t second = add();
  leave(a);
  uint64_t b = enter(20);
  size_t other = add();
  leave(b);
  for (uint64_t scope : {uint64_t{10}, uint64_t{20}}) {
    context->scheduledDesignTasks.emplace_back();
    auto &task = context->scheduledDesignTasks.back();
    task.id = context->scheduledDesignTasks.size();
    task.initializationRandomScope = scope;
    task.insertionSequence = context->nextProcessInsertionSequence++;
  }
  context->scheduledDesignTasks.emplace_back();
  auto &running = context->scheduledDesignTasks.back();
  running.id = 3;
  running.started = true;
  running.random = {{11, 13}, {}};
  ASSERT_EQ(talos_rt_v1_context_seed(context, 4567), TALOS_RT_OK);
  same(context->scheduledProcesses[first].random,
       context->scheduledProcesses[other].random);
  same(context->scheduledProcesses[second].random,
       context->scheduledDesignTasks[1].random);
  auto &scope = context->initializationRandomScopes->streams.at(10);
  auto scopeState = scope;
  RandomStream nextChild;
  talos_rt_random_split_initialization_unlocked(context, 10, nextChild);
  EXPECT_NE(nextChild.state, context->scheduledDesignTasks[0].random.state);
  same(context->scheduledDesignTasks[2].random, running.random);
  // The next child is the fourth scope-10 split after the two native and one
  // bytecode roots, and entering the scope resumes that advanced stream.
  scope = scopeState;
  a = enter(10);
  EXPECT_EQ(next(), talos_rt_v1_random_state_next64(&scopeState));
  leave(a);
}

TEST_F(InitializationRandomTest,
       ExplicitUrRandomSeedWorksInStaticInitialization) {
  uint64_t a = enter(10);
  auto initial = *context->activeRandom;
  ASSERT_EQ(talos_rt_v1_random_seed(context, 99), TALOS_RT_OK);
  uint64_t seeded = next();
  ASSERT_EQ(talos_rt_v1_random_seed(context, 99), TALOS_RT_OK);
  EXPECT_EQ(next(), seeded);
  leave(a);
  uint64_t b = enter(20);
  same(*context->activeRandom, initial);
  leave(b);
}

TEST_F(InitializationRandomTest, ManualSeedReplacesInheritedThreadSequence) {
  size_t first = add();
  size_t second = add();
  auto &left = context->scheduledProcesses[first];
  auto &right = context->scheduledProcesses[second];
  ASSERT_NE(left.random.increment, right.random.increment);
  auto untouched = right.random;
  auto contextState = context->random;
  context->activeLogicalProcessToken =
      left.token | TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
  context->activeRandom = &left.random;
  ASSERT_EQ(talos_rt_v1_random_seed(context, 123), TALOS_RT_OK);
  auto seeded = left.random;
  same(right.random, untouched);
  same(context->random, contextState);
  context->activeLogicalProcessToken =
      right.token | TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
  context->activeRandom = &right.random;
  ASSERT_EQ(talos_rt_v1_random_seed(context, 123), TALOS_RT_OK);
  same(right.random, seeded);

  // Bytecode tasks use exactly the same mapping, including a running task
  // whose stream was inherited from a different parent.
  context->scheduledDesignTasks.emplace_back();
  auto &task = context->scheduledDesignTasks.back();
  task.id = 1;
  talos_rt_v1_random_state_seed(&task.random, 987, 654);
  context->activeLogicalProcessToken = task.id;
  context->activeRandom = &task.random;
  ASSERT_EQ(talos_rt_v1_random_seed(context, 123), TALOS_RT_OK);
  same(task.random, seeded);
  for (unsigned index = 0; index != 16; ++index)
    EXPECT_EQ(next(), talos_rt_v1_random_state_next64(&seeded));

  context->activeLogicalProcessToken = 0;
  context->activeRandom = nullptr;
}

TEST_F(InitializationRandomTest, MalformedBindingsDoNotChangeTheActiveStream) {
  uint64_t activation = 999;
  auto before = context->random;
  EXPECT_EQ(talos_rt_v1_random_initialization_enter(nullptr, 1, &activation),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_random_initialization_enter(context, 0, &activation),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_random_initialization_enter(context, 1, nullptr),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_random_initialization_leave(context, 9),
            TALOS_RT_INVALID_LIFECYCLE);
  EXPECT_EQ(activation, 999u);
  same(context->random, before);
  uint64_t a = enter(1);
  leave(a);
  EXPECT_EQ(talos_rt_v1_random_initialization_leave(context, a),
            TALOS_RT_INVALID_LIFECYCLE);
  uint64_t b = enter(1);
  EXPECT_NE(a, b);
  leave(b);
}

TEST_F(InitializationRandomTest,
       DetachedProcessesDoNotAdvanceSpawnerOrScopeStreams) {
  // Dynamic internal spawns must leave the parent thread's generator untouched
  // while still seeding the internal child deterministically (18.14.1).
  uint64_t a = enter(10);
  size_t parent = add();
  auto parentInitial = context->scheduledProcesses[parent].random;
  context->activeLogicalProcessToken =
      context->scheduledProcesses[parent].token |
      TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
  context->activeRandom = nullptr;

  size_t detachedControls = add(TALOS_RT_SCHEDULE_DETACHED_CONTROLS);
  same(context->scheduledProcesses[parent].random, parentInitial);
  EXPECT_EQ(context->scheduledProcesses[detachedControls].parent, 0u);
  EXPECT_TRUE(context->scheduledProcesses[detachedControls].detachedRandom);

  size_t detachedRandom = add(TALOS_RT_SCHEDULE_DETACHED_RANDOM);
  same(context->scheduledProcesses[parent].random, parentInitial);
  EXPECT_EQ(context->scheduledProcesses[detachedRandom].parent,
            context->activeLogicalProcessToken);
  EXPECT_TRUE(context->scheduledProcesses[detachedRandom].detachedRandom);
  EXPECT_NE(context->scheduledProcesses[detachedControls].random.increment,
            context->scheduledProcesses[detachedRandom].random.increment);

  // An ordinary forked child must still advance the parent and receive a
  // different stream from the detached internal children.
  size_t realChild = add();
  EXPECT_NE(context->scheduledProcesses[parent].random.state,
            parentInitial.state);
  EXPECT_NE(context->scheduledProcesses[realChild].random.increment,
            context->scheduledProcesses[detachedRandom].random.increment);

  context->activeLogicalProcessToken = 0;
  context->activeRandom = &context->initializationRandomScopes->streams.at(10);
  leave(a);

  // Detached root helpers must not shift subsequent static process seeds,
  // either on initial registration or on context reseeding.
  uint64_t s1 = enter(30);
  size_t detachedRoot = add(TALOS_RT_SCHEDULE_DETACHED_RANDOM);
  size_t firstRoot = add();
  auto firstInitial = context->scheduledProcesses[firstRoot].random;
  leave(s1);

  uint64_t s2 = enter(40);
  size_t cleanRoot = add();
  same(context->scheduledProcesses[cleanRoot].random, firstInitial);
  leave(s2);

  // Include a detached bytecode root before a normal bytecode root and verify
  // context reseeding keeps both scopes aligned.
  context->scheduledDesignTasks.emplace_back();
  auto &detachedTask = context->scheduledDesignTasks.back();
  detachedTask.id = 1;
  detachedTask.initializationRandomScope = 30;
  detachedTask.detachedRandom = true;
  detachedTask.insertionSequence = context->nextProcessInsertionSequence++;

  context->scheduledDesignTasks.emplace_back();
  auto &normalTask1 = context->scheduledDesignTasks.back();
  normalTask1.id = 2;
  normalTask1.initializationRandomScope = 30;
  normalTask1.insertionSequence = context->nextProcessInsertionSequence++;

  context->scheduledDesignTasks.emplace_back();
  auto &normalTask2 = context->scheduledDesignTasks.back();
  normalTask2.id = 3;
  normalTask2.initializationRandomScope = 40;
  normalTask2.insertionSequence = context->nextProcessInsertionSequence++;

  ASSERT_EQ(talos_rt_v1_context_seed(context, 4321), TALOS_RT_OK);
  same(context->scheduledProcesses[firstRoot].random,
       context->scheduledProcesses[cleanRoot].random);
  same(context->scheduledDesignTasks[1].random,
       context->scheduledDesignTasks[2].random);
  EXPECT_NE(context->scheduledProcesses[detachedRoot].random.increment,
            context->scheduledProcesses[firstRoot].random.increment);
}

TEST_F(InitializationRandomTest, InternalProcessesGetDistinctNumberedStreams) {
  size_t parent = add();
  auto bind = [&](size_t index) {
    context->activeLogicalProcessToken =
        context->scheduledProcesses[index].token |
        TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
    context->activeRandom = nullptr;
  };
  auto drawIn = [&](size_t index) {
    bind(index);
    uint64_t value = next();
    bind(parent);
    return value;
  };
  bind(parent);
  talos_rt_random_state_v1 before = context->scheduledProcesses[parent].random;

  // Two activations of one statement, and a process between them that draws
  // nothing, as one that exists only with some compiler options.
  size_t first = add(TALOS_RT_SCHEDULE_DETACHED_CONTROLS);
  size_t silent = add(TALOS_RT_SCHEDULE_DETACHED_CONTROLS |
                      TALOS_RT_SCHEDULE_NO_RANDOM_STREAM);
  EXPECT_EQ(context->scheduledProcesses[silent].random.increment, 0u);
  size_t second = add(TALOS_RT_SCHEDULE_DETACHED_RANDOM);
  // The second activation draws first.
  uint64_t secondValue = drawIn(second);
  uint64_t firstValue = drawIn(first);
  EXPECT_NE(firstValue, secondValue);
  EXPECT_NE(context->scheduledProcesses[first].random.increment,
            context->scheduledProcesses[second].random.increment);
  EXPECT_NE(drawIn(first), secondValue);
  same(context->scheduledProcesses[parent].random, before);

  // The numbers go on after the parent restores its state (18.13.5).
  ASSERT_EQ(talos_rt_v1_random_set_state(context, &before), TALOS_RT_OK);
  size_t inner = add(TALOS_RT_SCHEDULE_DETACHED_CONTROLS);
  uint64_t innerValue = drawIn(inner);
  EXPECT_NE(innerValue, firstValue);
  EXPECT_NE(innerValue, secondValue);
  same(context->scheduledProcesses[parent].random, before);

  // Without the helper and drawing in creation order, the values agree.
  talos_rt_context *measured = context;
  ASSERT_EQ(talos_rt_v1_context_create(&context), TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_context_seed(context, 9876), TALOS_RT_OK);
  parent = add();
  bind(parent);
  size_t again = add(TALOS_RT_SCHEDULE_DETACHED_CONTROLS);
  size_t againSecond = add(TALOS_RT_SCHEDULE_DETACHED_CONTROLS);
  size_t againInner = add(TALOS_RT_SCHEDULE_DETACHED_CONTROLS);
  EXPECT_EQ(drawIn(again), firstValue);
  EXPECT_EQ(drawIn(againSecond), secondValue);
  EXPECT_EQ(drawIn(againInner), innerValue);
  talos_rt_v1_context_destroy(context);
  context = measured;
  context->activeLogicalProcessToken = 0;
}

TEST_F(InitializationRandomTest, InternalStreamHasAStateBeforeItsFirstDraw) {
  size_t parent = add();
  uint64_t parentToken = context->scheduledProcesses[parent].token |
                         TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
  context->activeLogicalProcessToken = parentToken;
  size_t child = add(TALOS_RT_SCHEDULE_DETACHED_CONTROLS);
  size_t idle = add(TALOS_RT_SCHEDULE_DETACHED_CONTROLS);
  uint64_t childToken = context->scheduledProcesses[child].token |
                        TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG;
  talos_rt_random_state_v1 read{};
  ASSERT_EQ(talos_rt_v1_process_random_get(context, childToken, &read),
            TALOS_RT_OK);
  EXPECT_EQ(read.increment & 1, 1u);
  context->activeLogicalProcessToken = childToken;
  EXPECT_EQ(next(), talos_rt_v1_random_state_next64(&read));
  same(context->scheduledProcesses[child].random, read);
  // srandom() replaces the numbered state.
  ASSERT_EQ(talos_rt_v1_random_seed(context, 5), TALOS_RT_OK);
  talos_rt_random_state_v1 seeded{};
  talos_rt_v1_random_state_seed(&seeded, 5,
                                TALOS_RT_RANDOM_DEFAULT_INCREMENT >> 1);
  same(context->scheduledProcesses[child].random, seeded);
  // A process that ends without a draw keeps a state that no other one had.
  auto last = context->scheduledProcesses[idle].random;
  EXPECT_EQ(last.increment & 1, 1u);
  EXPECT_NE(last.increment, read.increment);
  context->activeLogicalProcessToken = parentToken;
  size_t sibling = add(TALOS_RT_SCHEDULE_DETACHED_CONTROLS);
  EXPECT_NE(context->scheduledProcesses[sibling].random.increment,
            last.increment);

  // An exported task numbers on where its caller stopped (18.14.1).
  uint64_t previous =
      *context->scheduledProcesses[parent].random.internalStreams;
  RandomStream lent = talos_rt_random_lend_active_unlocked(context);
  EXPECT_EQ(*lent.internalStreams, previous + 1);
  same(lent, context->scheduledProcesses[parent].random);
  EXPECT_EQ(lent.internalStreams,
            context->scheduledProcesses[parent].random.internalStreams);
  context->activeLogicalProcessToken = 0;
}

TEST_F(InitializationRandomTest, DirectSourceRandomEntriesMatchScopedStreams) {
  uint64_t scope = enter(77);
  ASSERT_EQ(talos_rt_v1_random_reserve_source(context, 4), TALOS_RT_OK);
  leave(scope);
  scope = enter(77);
  ASSERT_EQ(talos_rt_v1_random_reserve_source(context, 9), TALOS_RT_OK);
  leave(scope);

  // Reserved streams match source_enter/leave one for one (IEEE 1800-2023
  // 18.14).
  uint64_t activation = 0;
  ASSERT_EQ(talos_rt_v1_random_source_enter(context, 4, &activation),
            TALOS_RT_OK);
  talos_rt_random_state_v1 expected4 = *context->activeRandom;
  ASSERT_EQ(talos_rt_v1_random_source_leave(context, activation), TALOS_RT_OK);

  ASSERT_EQ(talos_rt_v1_random_source_enter(context, 9, &activation),
            TALOS_RT_OK);
  talos_rt_random_state_v1 expected9 = *context->activeRandom;
  ASSERT_EQ(talos_rt_v1_random_source_leave(context, activation), TALOS_RT_OK);

  uint64_t draw = 0;
  ASSERT_EQ(talos_rt_v1_random_source_next(context, 4, &draw), TALOS_RT_OK);
  EXPECT_EQ(draw, talos_rt_v1_random_state_next64(&expected4));

  uint64_t bounded = 0;
  uint64_t expectedBounded = 0;
  ASSERT_EQ(talos_rt_v1_random_source_bounded(context, 9, 13, &bounded),
            TALOS_RT_OK);
  ASSERT_EQ(talos_rt_v1_random_state_bounded(&expected9, 13, &expectedBounded),
            TALOS_RT_OK);
  EXPECT_EQ(bounded, expectedBounded);

  // Seeding one source leaves the other untouched and determines its sequence.
  ASSERT_EQ(talos_rt_v1_random_source_seed(context, 4, 321), TALOS_RT_OK);
  talos_rt_random_state_v1 seeded{};
  talos_rt_v1_random_state_seed(&seeded, 321,
                                TALOS_RT_RANDOM_DEFAULT_INCREMENT >> 1);
  ASSERT_EQ(talos_rt_v1_random_source_next(context, 4, &draw), TALOS_RT_OK);
  EXPECT_EQ(draw, talos_rt_v1_random_state_next64(&seeded));
  ASSERT_EQ(talos_rt_v1_random_source_next(context, 9, &draw), TALOS_RT_OK);
  EXPECT_EQ(draw, talos_rt_v1_random_state_next64(&expected9));

  // Unreserved sources and invalid arguments fail cleanly.
  EXPECT_EQ(talos_rt_v1_random_source_next(context, 99, &draw),
            TALOS_RT_INVALID_LIFECYCLE);
  EXPECT_EQ(talos_rt_v1_random_source_bounded(context, 4, 0, &draw),
            TALOS_RT_INVALID_ARGUMENT);
  EXPECT_EQ(talos_rt_v1_random_source_seed(context, 99, 1),
            TALOS_RT_INVALID_LIFECYCLE);
}

// A process that starts later than its draw still starts with the seed that was
// reserved for it, and draws nothing from its scope (IEEE 1800-2023 18.14.1).
TEST_F(InitializationRandomTest, SecondReservationFindsTheSeedOfTheFirst) {
  auto reserve = [&](uint64_t source) {
    uint64_t scope = enter(77);
    EXPECT_EQ(talos_rt_v1_random_reserve_source(context, source), TALOS_RT_OK);
    return scope;
  };
  auto reserved = [&](uint64_t source) {
    uint64_t activation = 0;
    EXPECT_EQ(talos_rt_v1_random_source_enter(context, source, &activation),
              TALOS_RT_OK);
    talos_rt_random_state_v1 state = *context->activeRandom;
    EXPECT_EQ(talos_rt_v1_random_source_leave(context, activation),
              TALOS_RT_OK);
    return state;
  };
  // Another process starts at the place of the first reservation.
  uint64_t scope = reserve(4);
  add();
  leave(scope);
  leave(reserve(9));
  scope = reserve(4);
  size_t moved = add();
  leave(scope);
  leave(reserve(5));
  same(context->scheduledProcesses[moved].random, reserved(4));

  uint64_t twin = enter(78);
  for (uint64_t source : {4, 9, 5})
    same(context->scheduledProcesses[add()].random, reserved(source));
  leave(twin);
}

TEST_F(InitializationRandomTest, DirectActorRandomEntriesUseActorSlotStream) {
  size_t first = add();
  size_t second = add();
  context->nativeScheduleActorIndices = {first, second};
  talos_rt_random_state_v1 expectedFirst =
      context->scheduledProcesses[first].random;
  talos_rt_random_state_v1 expectedSecond =
      context->scheduledProcesses[second].random;

  uint64_t draw = 0;
  ASSERT_EQ(talos_rt_v1_random_actor_next(context, 0, &draw), TALOS_RT_OK);
  EXPECT_EQ(draw, talos_rt_v1_random_state_next64(&expectedFirst));

  uint64_t bounded = 0;
  uint64_t expectedBounded = 0;
  ASSERT_EQ(talos_rt_v1_random_actor_bounded(context, 1, 17, &bounded),
            TALOS_RT_OK);
  ASSERT_EQ(
      talos_rt_v1_random_state_bounded(&expectedSecond, 17, &expectedBounded),
      TALOS_RT_OK);
  EXPECT_EQ(bounded, expectedBounded);

  // Nested actor_enter/actor_leave binds findActiveStream without disturbing
  // the other actor or context->random, and restores the outer binding.
  talos_rt_random_state_v1 contextBefore = context->random;
  uint32_t outerPrev = talos_rt_v1_random_actor_enter(context, 0);
  EXPECT_EQ(outerPrev, UINT32_MAX);
  EXPECT_EQ(next(), talos_rt_v1_random_state_next64(&expectedFirst));
  uint32_t innerPrev = talos_rt_v1_random_actor_enter(context, 1);
  EXPECT_EQ(innerPrev, 0u);
  EXPECT_EQ(next(), talos_rt_v1_random_state_next64(&expectedSecond));
  talos_rt_v1_random_actor_leave(context, innerPrev);
  EXPECT_EQ(next(), talos_rt_v1_random_state_next64(&expectedFirst));
  talos_rt_v1_random_actor_leave(context, outerPrev);
  EXPECT_EQ(context->activeRandomActorSlot, UINT32_MAX);
  same(context->random, contextBefore);

  // Direct actor seed sets only that actor's stream.
  ASSERT_EQ(talos_rt_v1_random_actor_seed(context, 0, 555), TALOS_RT_OK);
  talos_rt_random_state_v1 seeded{};
  talos_rt_v1_random_state_seed(&seeded, 555,
                                TALOS_RT_RANDOM_DEFAULT_INCREMENT >> 1);
  ASSERT_EQ(talos_rt_v1_random_actor_next(context, 0, &draw), TALOS_RT_OK);
  EXPECT_EQ(draw, talos_rt_v1_random_state_next64(&seeded));
  ASSERT_EQ(talos_rt_v1_random_actor_next(context, 1, &draw), TALOS_RT_OK);
  EXPECT_EQ(draw, talos_rt_v1_random_state_next64(&expectedSecond));

  EXPECT_EQ(talos_rt_v1_random_actor_next(context, 5, &draw),
            TALOS_RT_INVALID_LIFECYCLE);
  EXPECT_EQ(talos_rt_v1_random_actor_bounded(context, 0, 0, &draw),
            TALOS_RT_INVALID_ARGUMENT);
}

} // namespace
