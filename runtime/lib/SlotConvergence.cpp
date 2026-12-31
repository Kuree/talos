//===- SlotConvergence.cpp - Time slots that do not end -------------------===//

#include "SlotConvergence.h"

#include "ComputedWaits.h"
#include "ProcessContext.h"
#include "ProcessObservers.h"
#include "ProcessShared.h"
#include "ProcessValidation.h"
#include "WakeupCheck.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <utility>

using namespace talos::runtime;
using talos::process::currentWait;

namespace {
// Steps of a time slot, and rounds of the generated coordinator, before the
// runs of each process count against the limit.
constexpr uint64_t kFreeSteps = 1'000'000;
constexpr size_t kReportedProcesses = 5;
// The report also names what was ready in the generated coordinator in so many
// rounds before the limit.
constexpr uint64_t kLastRounds = 100;
constexpr uint64_t kSamplesToLimit = 1024;
constexpr uint64_t kMostSampledRounds = 65'536;
// The last hundredth of the limit is counted round by round.
constexpr uint64_t kCountedShare = 100;

// The coordinator asks for the first time after so many rounds, and then at
// least this often until rounds count: it settles some loops itself each time.
constexpr uint64_t kFirstRounds = 1024;
// A look first compares the design state before and after so many runs, or
// rounds of the coordinator. Only if it is the same it goes on run by run.
constexpr uint64_t kFirstRuns = 64;
constexpr uint32_t kRoundsOfLook = 16;
// The bytes of design state that a look may compare for each step that the slot
// has taken. A step costs hundreds of instructions.
constexpr uint64_t kBytesPerStep = 64;
// A copy pays only if it can be compared a few times.
constexpr uint64_t kLeastCompares = 4;

// The scheduler itself began the current time slot, and has counted its steps
// from there.
bool enteredSlot(const talos_rt_context *context) {
  return context->schedulerPreponedTime == context->schedulerTime;
}

// The counts of the current time slot; those of an earlier one are void.
SlotRuns *currentRuns(talos_rt_context *context) {
  if (!context->slotRuns)
    context->slotRuns = std::make_unique<SlotRuns>();
  SlotRuns &runs = *context->slotRuns;
  if (runs.generation == 0 || runs.time != context->schedulerTime) {
    runs.time = context->schedulerTime;
    ++runs.generation;
    runs.spawned.clear();
    runs.spawnedIndices.clear();
    runs.sampling = 1;
    runs.countsEachRound = false;
    runs.callbacks.clear();
    std::fill(runs.owners.begin(), runs.owners.end(), 0);
    std::fill(runs.lastReady.begin(), runs.lastReady.end(), 0);
    runs.firstStep = enteredSlot(context) ? 0 : context->schedulerSlotProgress;
    runs.rounds = kFirstRounds;
    runs.lookRound = 0;
    runs.wantsSlot = false;
    runs.look = {};
  }
  return &runs;
}

uint64_t stepOfSlot(const talos_rt_context *context, const SlotRuns &runs) {
  return context->schedulerSlotProgress - runs.firstStep;
}

// The slot has taken so many steps that runs count against the limit.
bool countsRuns(const talos_rt_context *context, const SlotRuns &runs) {
  return context->convergeLimit && stepOfSlot(context, runs) >= kFreeSteps;
}

// Nothing counts or looks at the runs in the next `steps` steps. The number of
// the first step of the slot can wrap (SlotRuns::firstStep), so the watch is
// set from the current step.
void watchAfter(talos_rt_context *context, uint64_t steps) {
  const uint64_t now = context->schedulerSlotProgress;
  context->schedulerSlotWatch = now + std::min(steps, UINT64_MAX - now);
}

// Generated loops can take many time slots without entering one here, which
// is what starts the count of steps again. Then the steps so far say nothing
// about this slot: watch it from now on.
bool beginsWatch(talos_rt_context *context) {
  if (enteredSlot(context) ||
      (context->slotRuns && context->slotRuns->generation &&
       context->slotRuns->time == context->schedulerTime))
    return false;
  currentRuns(context);
  watchAfter(context, talos_rt_context::kSlotWatchStart);
  return true;
}

talos_rt_status countRun(talos_rt_context *context, uint64_t &runs) {
  if (!context->convergeLimit || ++runs < context->convergeLimit)
    return TALOS_RT_OK;
  return context->schedulerStatus = TALOS_RT_NOT_CONVERGED;
}

template <typename Count>
talos_rt_status counted(talos_rt_context *context, Count count) {
  TALOS_RT_TRY {
    if (beginsWatch(context))
      return TALOS_RT_OK;
    SlotRuns &runs = *currentRuns(context);
    return countsRuns(context, runs) ? count(runs) : TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL {
    return context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
}

// Count work that can repeat without a step of the scheduler. It counts its own
// steps: the first million of a slot are free, as for the scheduler's.
template <typename Count>
talos_rt_status countUnscheduled(talos_rt_context *context, Count count) {
  if (!context->convergeLimit)
    return TALOS_RT_OK;
  TALOS_RT_TRY {
    if (!context->slotRuns)
      context->slotRuns = std::make_unique<SlotRuns>();
    SlotRuns &runs = *context->slotRuns;
    if (runs.unscheduledTime != context->schedulerTime) {
      runs.unscheduledTime = context->schedulerTime;
      runs.unscheduled = 0;
    }
    if (++runs.unscheduled <= kFreeSteps)
      return TALOS_RT_OK;
    return count(*currentRuns(context));
  }
  TALOS_RT_CATCH_ALL {
    return context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
}

// The names that talos_rt_v1_context_set_process_sources gave.
class ProcessNames {
public:
  explicit ProcessNames(const talos_rt_context *context) : context(context) {
    for (uint64_t index = 0; index != context->processSourceCount; ++index)
      indices.emplace(context->processSourceIDs[index], index);
  }
  std::string operator()(uint64_t stableID) const {
    auto found = indices.find(stableID);
    if (found == indices.end())
      return "process " + std::to_string(stableID);
    const uint32_t *name = context->processSourceNames + 2 * found->second;
    const char *texts = context->processSourceTexts;
    return std::string(texts + name[0]) + " (" + (texts + name[1]) + ")";
  }

private:
  const talos_rt_context *context;
  std::unordered_map<uint64_t, uint64_t> indices;
};

// The rounds that one sample stands for on average.
uint64_t sampledRounds(const talos_rt_context *context) {
  return std::clamp<uint64_t>(context->convergeLimit / kSamplesToLimit, 1,
                              kMostSampledRounds);
}

// Calls `visit` with each word of the ready set of the generated coordinator
// until it returns false. The kernels number their bits in one space and can
// share the words.
template <typename Visit>
void forEachReadyWord(const talos_rt_native_schedule_plan *plan, Visit visit) {
  const uint64_t *previous = nullptr;
  for (uint64_t index = 0; index != plan->clock_kernel_count; ++index) {
    const talos_rt_native_clock_kernel &kernel = plan->clock_kernels[index];
    if (kernel.ingress_mask == previous)
      continue;
    previous = kernel.ingress_mask;
    for (uint32_t word = 0; word != kernel.ingress_word_count; ++word)
      if (kernel.ingress_mask[word] && !visit(word, kernel.ingress_mask[word]))
        break;
  }
}

// The first owner that is ready in the generated coordinator: the one that it
// runs next. UINT32_MAX if none is, where the coordinator only commits.
uint32_t firstReadyOwner(const talos_rt_native_schedule_plan *plan) {
  uint32_t first = UINT32_MAX;
  forEachReadyWord(plan, [&](uint32_t word, uint64_t bits) {
    first = std::min(first, word * 64 + uint32_t(__builtin_ctzll(bits)));
    return false;
  });
  return first;
}

// Count `rounds` runs of the owner that the generated coordinator runs next.
// Without one, the rounds are nobody's runs.
talos_rt_status countGeneratedRuns(talos_rt_context *context, SlotRuns &runs,
                                   uint64_t rounds) {
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (!plan || !context->convergeLimit)
    return TALOS_RT_OK;
  const uint32_t first = firstReadyOwner(plan);
  if (first == UINT32_MAX)
    return TALOS_RT_OK;
  if (first >= runs.owners.size())
    runs.owners.resize(size_t{first} + 1);
  uint64_t &count = runs.owners[first];
  if (rounds > 1) {
    // A sample is an estimate, so it brings no owner to the limit.
    const uint64_t most =
        context->convergeLimit - context->convergeLimit / kCountedShare;
    if (count < most)
      count += std::min(rounds, most - count);
    runs.countsEachRound |= count >= most;
    return TALOS_RT_OK;
  }
  if (context->convergeLimit - count <= kLastRounds)
    forEachReadyWord(plan, [&](uint32_t word, uint64_t bits) {
      if (word >= runs.lastReady.size())
        runs.lastReady.resize(size_t{word} + 1);
      runs.lastReady[word] |= bits;
      return true;
    });
  return countRun(context, count);
}

talos_rt_status countProcessRun(talos_rt_context *context, SlotRuns &runs,
                                ProcessSlotRuns &process) {
  if (process.generation != runs.generation)
    process = {runs.generation, 0, 0, 0};
  return countRun(context, process.spawned
                               ? runs.spawned[process.spawned - 1].runs
                               : process.runs);
}

// Calls `visit` with the address and the size in bytes of everything that holds
// the values of variables, nets and drivers: the planes of the generated code,
// which stores without telling the runtime, and those of the runtime, which can
// be the same.
template <typename Visit>
void forEachPlane(const talos_rt_context *context, Visit visit) {
  for (const uint8_t *plane :
       {context->generatedStateValue, context->generatedStateUnknown})
    if (plane)
      visit(plane, static_cast<size_t>(context->generatedStateBytes));
  for (const CanonicalPlane *plane :
       {&context->stateValue, &context->stateUnknown}) {
    const auto *bytes = reinterpret_cast<const uint8_t *>(plane->data());
    if (bytes && bytes != context->generatedStateValue &&
        bytes != context->generatedStateUnknown)
      visit(bytes, plane->size() * sizeof(uint64_t));
  }
}

size_t stateBytes(const talos_rt_context *context) {
  size_t bytes = 0;
  forEachPlane(context, [&](const uint8_t *, size_t size) { bytes += size; });
  return bytes;
}

void copyState(const talos_rt_context *context, SlotRuns &runs) {
  runs.state.resize(stateBytes(context));
  size_t at = 0;
  forEachPlane(context, [&](const uint8_t *plane, size_t size) {
    std::memcpy(runs.state.data() + at, plane, size);
    at += size;
  });
}

bool stateIsCopy(const talos_rt_context *context, const SlotRuns &runs) {
  size_t at = 0;
  bool same = true;
  forEachPlane(context, [&](const uint8_t *plane, size_t size) {
    same = same && at + size <= runs.state.size() &&
           std::memcmp(runs.state.data() + at, plane, size) == 0;
    at += size;
  });
  return same && at == runs.state.size();
}

// The generated coordinator runs bodies without a step of the scheduler.
bool hasSilentRuns(const talos_rt_native_schedule_plan *plan) {
  return plan && (plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL);
}

// Whether each run in the rest of this time slot is a step of the scheduler.
bool runsAlone(const talos_rt_context *context) {
  return !hasSilentRuns(context->nativeSchedulePlan) ||
         context->nativeScheduleDeoptimized ||
         context->runtimeAloneTime == context->schedulerTime;
}

talos_rt_computed_wait_record_v1 *observerWait(ScheduledProcess &process) {
  return computedWait(process);
}
talos_rt_computed_wait_record_v1 *observerWait(ScheduledDesignTask &task) {
  return currentComputedWait(task);
}

// Whether `process` is about to resume from a marked wait.
template <typename Process>
bool atMarkedWait(Process &process, const talos_rt_wait_record_v1 *wait) {
  if (!process.started)
    return false;
  switch (process.suspendKind) {
  case TALOS_RT_SUSPEND_CHANGE:
  case TALOS_RT_SUSPEND_EDGE:
    return wait && (wait->flags & TALOS_RT_WAIT_STATE_ONLY);
  case TALOS_RT_SUSPEND_OBSERVER: {
    const talos_rt_computed_wait_record_v1 *observers = observerWait(process);
    return observers && (observers->flags & TALOS_RT_WAIT_STATE_ONLY);
  }
  default:
    return false;
  }
}

// Whether `process` can go back to its wait without a run. A wait that compares
// an expression with its value at the last change cannot: only a run of the
// process brings that value up to date.
template <typename Process> bool canSleepOn(Process &process) {
  if (process.suspendKind != TALOS_RT_SUSPEND_OBSERVER)
    return true;
  talos_rt_computed_wait_record_v1 *wait = observerWait(process);
  if (computedWaitOwesEvaluation(*wait))
    return false;
  const auto *dependencies =
      reinterpret_cast<const talos_rt_computed_dependency_v1 *>(
          reinterpret_cast<const uint8_t *>(wait) + wait->dependencies_offset);
  return std::all_of(
      dependencies, dependencies + wait->dependency_count,
      [](const talos_rt_computed_dependency_v1 &dependency) {
        return dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_DIRECT_SIGNAL ||
               dependency.kind ==
                   TALOS_RT_OBSERVER_DEPENDENCY_DIRECT_SIGNAL_TO_BITS ||
               dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_EVENT ||
               dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED;
      });
}

// The next look, or the next part of this one, begins at step `step`. Before it
// nothing looks at the runs, unless they count against the limit.
void beginLook(talos_rt_context *context, SlotRuns &runs, uint64_t step) {
  runs.look.begin = step;
  const uint64_t now = stepOfSlot(context, runs);
  const uint64_t next =
      context->convergeLimit ? std::min(step, kFreeSteps) : step;
  watchAfter(context, next > now ? next - now : 0);
}

// Ends the look at step `step`. The next one is as far again into the slot, so
// that a loop whose values do not repeat reaches the limit quickly. After one
// that let a process sleep on it only has to be worth its cost.
void endLook(talos_rt_context *context, SlotRuns &runs, uint64_t step) {
  const uint64_t next =
      runs.look.slept
          ? step + kLeastCompares * runs.state.size() / kBytesPerStep
          : 2 * step;
  runs.look = {};
  beginLook(context, runs, std::max(next, step + 1));
}

// Whether `process`, which is about to run, sleeps on instead.
template <typename Process>
bool sleepsOn(talos_rt_context *context, SlotRuns &runs, Process &process,
              uint64_t logical, const talos_rt_wait_record_v1 *wait) {
  SlotRuns::Look &look = runs.look;
  const uint64_t step = stepOfSlot(context, runs);
  // The coordinator looks at its rounds itself (lookAtRound).
  if (step < look.begin || !runsAlone(context))
    return false;
  // After a call of a task a process is at no wait. This is the rest of its
  // run, which begins and ends with values that it can still take back.
  const bool isRest =
      process.started && process.suspendKind == TALOS_RT_SUSPEND_NONE;
  if (isRest && !look.eachRun)
    return false;
  if (!look.copied) {
    const uint64_t bytes = std::max<uint64_t>(stateBytes(context), 1);
    look.compares = kBytesPerStep * step / bytes;
    if (look.compares < kLeastCompares) {
      beginLook(context, runs, kLeastCompares * bytes / kBytesPerStep + 1);
      return false;
    }
    copyState(context, runs);
    look.copied = true;
    beginLook(context, runs, step + kFirstRuns);
    return false;
  }
  // Since the last look at a run only that run took place, and all that it can
  // have changed is the design state.
  const bool followed = look.marked && step == look.step + 1 &&
                        context->hiddenChanges == look.hiddenChanges;
  const bool sameProcess = look.process == logical;
  look.step = step;
  look.process = logical;
  look.hiddenChanges = context->hiddenChanges;
  // It is the rest of the same run only if nothing else ran meanwhile.
  if (followed && sameProcess && isRest)
    return false;
  look.marked = atMarkedWait(process, wait);
  if (!look.marked || (look.eachRun && !followed) || look.compares-- <= 1 ||
      !stateIsCopy(context, runs)) {
    endLook(context, runs, step);
    return false;
  }
  if (!look.eachRun) {
    look.eachRun = true;
    ++runs.version;
  }
  if (process.slotRuns.version == runs.version && canSleepOn(process))
    return look.slept = true;
  process.slotRuns.version = runs.version;
  return false;
}

// Whether no process that is ready in the generated coordinator is at a wait
// without a mark. This only avoids a useless end of the coordinator: the
// runtime looks at each run again. A ready bit without a waiting process is
// that of one that has ended.
bool readyAtMarkedWaits(talos_rt_context *context) {
  collectReadyBits(context);
  bool marked = true;
  forEachReadyWord(context->nativeSchedulePlan, [&](uint32_t word,
                                                    uint64_t bits) {
    for (; bits && marked; bits &= bits - 1) {
      const size_t owner = word * size_t{64} + __builtin_ctzll(bits);
      if (owner < context->readyBits.size())
        for (auto wait : context->readyBits[owner].waits)
          if (ScheduledProcess *process = processAtWait(context, wait))
            marked = marked && atMarkedWait(*process, currentWait(*process));
    }
    return marked;
  });
  return marked;
}

// The generated coordinator is about to begin a round, `rounds` rounds into the
// slot. Returns after how many rounds to ask again, or 0 if the coordinator has
// to leave the rest of the slot to the runtime: nothing but processes at marked
// waits ran for some rounds, and the design state is what it was before them.
uint64_t lookAtRound(talos_rt_context *context, SlotRuns &runs,
                     uint64_t rounds) {
  SlotRuns::Look &look = runs.look;
  if (!hasSilentRuns(context->nativeSchedulePlan) || runs.wantsSlot)
    return rounds;
  if (!look.copied) {
    const uint64_t least = kLeastCompares * stateBytes(context) / kBytesPerStep;
    if (rounds < least)
      return least - rounds;
    copyState(context, runs);
    look.copied = true;
    return kRoundsOfLook;
  }
  // The rest of a body at an Active handoff is generated code.
  const bool settles = look.eachRun ? readyAtMarkedWaits(context) &&
                                          (++look.rounds < kRoundsOfLook ||
                                           (stateIsCopy(context, runs) &&
                                            !generatedBodySuspended(context)))
                                    : stateIsCopy(context, runs);
  if (!settles) {
    look = {};
    return rounds;
  }
  look.eachRun = true;
  if (look.rounds < kRoundsOfLook)
    return 1;
  look = {};
  runs.wantsSlot = true;
  context->runtimeStepTime = context->schedulerTime;
  context->nativeScheduleClockIngressPending = true;
  return 0;
}

// Whether the generated coordinator has to leave the rest of the slot to the
// runtime from here on. Each step of the scheduler is a round.
bool takesSlot(talos_rt_context *context, SlotRuns &runs) {
  const uint64_t step = stepOfSlot(context, runs);
  if (step < runs.look.begin || runs.wantsSlot || runsAlone(context))
    return false;
  const uint64_t next = lookAtRound(context, runs, step);
  if (next)
    beginLook(context, runs, step + next);
  else
    context->nativeScheduleEvalCutHandoff = true;
  return next == 0;
}

template <typename Process>
void sleepOn(talos_rt_context *context, Process &process, uint64_t logical,
             const talos_rt_wait_record_v1 *wait) {
  if (process.suspendKind == TALOS_RT_SUSPEND_OBSERVER) {
    waitOn(context, process, *observerWait(process));
  } else {
    forgetWake(process);
    removePollCandidate(context, process);
  }
  if (context->wakeupCheck) [[unlikely]]
    talos_rt_note_sleep_unlocked(context, logical, process.suspendKind, wait);
}

template <typename Process>
talos_rt_status noteRun(talos_rt_context *context, Process &process,
                        uint64_t logical, const talos_rt_wait_record_v1 *wait,
                        bool &asleep) {
  TALOS_RT_TRY {
    if (beginsWatch(context))
      return TALOS_RT_OK;
    SlotRuns &runs = *currentRuns(context);
    if (process.slotRuns.generation != runs.generation)
      process.slotRuns = {runs.generation, 0, 0, 0};
    asleep = sleepsOn(context, runs, process, logical, wait);
    return countsRuns(context, runs)
               ? countProcessRun(context, runs, process.slotRuns)
               : TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL {
    return context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
}

// The process that runs, and whether it is the one that starts the design.
std::pair<const ProcessSlotRuns *, bool>
runningProcess(const talos_rt_context *context) {
  const uint64_t token = context->activeLogicalProcessToken;
  if (token & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG) {
    auto found = context->scheduledProcessIndices.find(
        token & ~TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG);
    if (found == context->scheduledProcessIndices.end() ||
        found->second >= context->scheduledProcesses.size())
      return {nullptr, false};
    const ScheduledProcess &process =
        context->scheduledProcesses[found->second];
    return {&process.slotRuns, process.rootProcess};
  }
  if (const ScheduledDesignTask *task = context->activeDesignTask;
      task && task->id == token)
    return {&task->slotRuns, false};
  return {nullptr, false};
}
} // namespace

void talos_rt_set_converge_limit_unlocked(talos_rt_context *context,
                                          uint64_t limit) {
  context->convergeLimit = limit;
}

void talos_rt_sleep_on_unlocked(talos_rt_context *context,
                                ScheduledProcess &process) {
  process.selfWokenContinuation = UINT32_MAX;
  sleepOn(context, process, TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG | process.token,
          currentWait(process));
}

void talos_rt_sleep_on_unlocked(talos_rt_context *context,
                                ScheduledDesignTask &task) {
  sleepOn(context, task, task.id, designTaskWait(task));
}

talos_rt_status
talos_rt_note_spawn_unlocked(talos_rt_context *context,
                             const talos_rt_process_descriptor_v1 *descriptor,
                             uint32_t function, ProcessSlotRuns &process) {
  ++context->hiddenChanges;
  // A process of the design's own (IEEE 1800-2023 9.2) counts for itself.
  const auto [spawner, startsDesign] = runningProcess(context);
  if (!context->activeLogicalProcessToken || startsDesign)
    return TALOS_RT_OK;
  return counted(context, [&, spawner = spawner](SlotRuns &runs) {
    SlotRuns::Spawned group;
    group.root = context->activeLogicalProcessToken;
    group.descriptor = descriptor;
    group.function = function;
    if (spawner && spawner->generation == runs.generation && spawner->spawned) {
      group.spawner = spawner->spawned;
      group.root = runs.spawned[spawner->spawned - 1].root;
    }
    // Recursion: the group of the nearest process with this body.
    for (uint32_t at = group.spawner; at; at = runs.spawned[at - 1].spawner)
      if (runs.spawned[at - 1].descriptor == descriptor &&
          runs.spawned[at - 1].function == function) {
        process = {runs.generation, 0, at, 0};
        return TALOS_RT_OK;
      }
    if (runs.spawned.size() >= UINT32_MAX - 1)
      return TALOS_RT_OK;
    auto [entry, inserted] = runs.spawnedIndices.try_emplace(
        {group.root, group.spawner, descriptor, function},
        static_cast<uint32_t>(runs.spawned.size() + 1));
    if (inserted) {
      TALOS_RT_TRY { runs.spawned.push_back(group); }
      TALOS_RT_CATCH_ALL {
        runs.spawnedIndices.erase(entry);
        TALOS_RT_RETHROW;
      }
    }
    process = {runs.generation, 0, entry->second, 0};
    return TALOS_RT_OK;
  });
}

talos_rt_status talos_rt_count_process_run_unlocked(talos_rt_context *context,
                                                    ScheduledProcess &process) {
  return counted(context, [&](SlotRuns &runs) {
    return countProcessRun(context, runs, process.slotRuns);
  });
}

talos_rt_status talos_rt_note_process_run_unlocked(talos_rt_context *context,
                                                   ScheduledProcess &process,
                                                   bool &asleep) {
  return noteRun(context, process,
                 TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG | process.token,
                 currentWait(process), asleep);
}

talos_rt_status talos_rt_note_design_task_run_unlocked(
    talos_rt_context *context, ScheduledDesignTask &task, bool &asleep) {
  return noteRun(context, task, task.id, designTaskWait(task), asleep);
}

talos_rt_status
talos_rt_count_value_change_unlocked(talos_rt_context *context) {
  return countUnscheduled(context, [&](SlotRuns &runs) {
    return countRun(context, runs.callbacks["cbValueChange"]);
  });
}

talos_rt_status talos_rt_count_evaluation_unlocked(talos_rt_context *context,
                                                   ProcessSlotRuns &process) {
  // Until the steps of the scheduler count, these count their own.
  const SlotRuns *slot = context->slotRuns.get();
  if (countsSlotRuns(context) && slot && slot->generation &&
      slot->time == context->schedulerTime && countsRuns(context, *slot))
    return counted(context, [&](SlotRuns &runs) {
      return countProcessRun(context, runs, process);
    });
  return countUnscheduled(context, [&](SlotRuns &runs) {
    return countProcessRun(context, runs, process);
  });
}

talos_rt_status talos_rt_count_callback_run_unlocked(talos_rt_context *context,
                                                     const char *reason) {
  return counted(context, [&](SlotRuns &runs) {
    return countRun(context, runs.callbacks[reason]);
  });
}

talos_rt_status
talos_rt_count_coordinator_run_unlocked(talos_rt_context *context) {
  TALOS_RT_TRY {
    if (beginsWatch(context))
      return TALOS_RT_OK;
    SlotRuns &runs = *currentRuns(context);
    // Whatever it runs, it runs unseen.
    if (hasSilentRuns(context->nativeSchedulePlan))
      runs.look.marked = false;
    if (takesSlot(context, runs))
      return TALOS_RT_TIER_UNAVAILABLE;
    return countsRuns(context, runs) ? countGeneratedRuns(context, runs, 1)
                                     : TALOS_RT_OK;
  }
  TALOS_RT_CATCH_ALL {
    return context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
}

bool talos_rt_takes_slot_unlocked(talos_rt_context *context) {
  TALOS_RT_TRY {
    return !beginsWatch(context) && takesSlot(context, *currentRuns(context));
  }
  TALOS_RT_CATCH_ALL {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    return false;
  }
}

extern "C" int64_t
talos_rt_v1_scheduler_count_generated_runs(talos_rt_context *context) {
  if (!context)
    return -int64_t{TALOS_RT_INVALID_ARGUMENT};
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    SlotRuns &runs = *currentRuns(context);
    if (runs.rounds < kFreeSteps) {
      if (runs.rounds >= runs.lookRound) {
        const uint64_t next = lookAtRound(context, runs, runs.rounds);
        if (next == 0) {
          context->nativeScheduleEvalCutHandoff = true;
          return -int64_t{TALOS_RT_TIER_UNAVAILABLE};
        }
        runs.lookRound = runs.rounds + next;
      }
      const uint64_t next = std::min({runs.lookRound - runs.rounds,
                                      kFirstRounds, kFreeSteps - runs.rounds});
      runs.rounds += next;
      return static_cast<int64_t>(next);
    }
    if (!context->convergeLimit)
      return INT64_MAX;
    // Owners that become ready in a fixed order would always meet a fixed
    // number of rounds at the same owner, which would get the count of all.
    uint64_t rounds = runs.countsEachRound ? 1 : sampledRounds(context);
    if (rounds > 1) {
      runs.sampling = runs.sampling * UINT32_C(1664525) + UINT32_C(1013904223);
      rounds = rounds / 2 + (uint64_t{runs.sampling} * rounds >> 32);
    }
    const talos_rt_status status = countGeneratedRuns(context, runs, rounds);
    return status == TALOS_RT_OK ? static_cast<int64_t>(rounds)
                                 : -int64_t{status};
  }
  TALOS_RT_CATCH_ALL {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    return -int64_t{TALOS_RT_OUT_OF_MEMORY};
  }
}

extern "C" talos_rt_status talos_rt_v1_context_set_process_sources(
    talos_rt_context *context, const uint64_t *ids, const uint32_t *names,
    const char *texts, uint64_t count) {
  if (!context || (count && (!ids || !names || !texts)))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  context->processSourceIDs = ids;
  context->processSourceNames = names;
  context->processSourceTexts = texts;
  context->processSourceCount = count;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_context_set_net_names(
    talos_rt_context *context, const uint64_t *offsets, const uint32_t *names,
    const char *texts, uint64_t count) {
  if (!context || (count && (!offsets || !names || !texts)))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  context->netNameOffsets = offsets;
  context->netNames = names;
  context->netNameTexts = texts;
  context->netNameCount = count;
  return TALOS_RT_OK;
}

std::string
talos_rt_describe_running_process_unlocked(const talos_rt_context *context) {
  uint64_t id = 0;
  if (const talos_rt_process_instance_v1 *process =
          context->activeNativeProcess) {
    id = process->descriptor->handle.id;
  } else if (const ScheduledDesignTask *task = context->activeDesignTask) {
    id = talos::designbytecode::functionAt(context->designBytecodeImage,
                                           task->callers.empty()
                                               ? task->function
                                               : task->callers.front().function)
             .id;
  }
  const uint64_t *end = context->processSourceIDs + context->processSourceCount;
  if (!id || std::find(context->processSourceIDs, end, id) == end)
    return {};
  return ProcessNames(context)(id);
}

void talos_rt_report_not_converged_unlocked(talos_rt_context *context) {
  ProcessNames describe(context);
  // Far fewer runs than the limit are no part of the loop: such a process only
  // happened to run after the count began.
  uint64_t fewest = context->convergeLimit / 100;
  // By name, since the instances of one fork statement share theirs.
  std::map<std::string, uint64_t> counts;
  if (context->slotRuns) {
    const SlotRuns &runs = *context->slotRuns;
    auto add = [&](uint64_t count, std::string text) {
      if (count < fewest)
        return;
      uint64_t &most = counts[std::move(text)];
      most = std::max(most, count);
    };
    auto addProcess = [&](uint64_t count,
                          const talos_rt_process_instance_v1 *process) {
      if (count && count >= fewest && process)
        add(count, describe(process->descriptor->handle.id));
    };
    auto functionID = [&](uint32_t function) {
      return talos::designbytecode::functionAt(context->designBytecodeImage,
                                               function)
          .id;
    };
    // A process in a task goes by its own name.
    for (const ScheduledProcess &process : context->scheduledProcesses)
      if (process.slotRuns.generation == runs.generation)
        addProcess(process.slotRuns.runs, process.callers.empty()
                                              ? process.instance
                                              : process.callers.front());
    auto addTask = [&](const ScheduledDesignTask &task) {
      if (task.slotRuns.generation == runs.generation && task.slotRuns.runs)
        add(task.slotRuns.runs,
            describe(functionID(task.callers.empty()
                                    ? task.function
                                    : task.callers.front().function)));
    };
    for (const ScheduledDesignTask &task : context->scheduledDesignTasks)
      addTask(task);
    for (const SlotRuns::Spawned &group : runs.spawned)
      if (group.runs)
        add(group.runs,
            describe(group.descriptor ? group.descriptor->handle.id
                                      : functionID(group.function)));
    for (const auto &[reason, count] : runs.callbacks)
      add(count, std::string(reason) + " callbacks");
    if (const auto *plan = context->nativeSchedulePlan) {
      auto addOwner = [&](uint32_t bit, uint32_t slot) {
        uint64_t count = bit < runs.owners.size() ? runs.owners[bit] : 0;
        // Only the first ready owner of a round was counted.
        if (bit / 64 < runs.lastReady.size() &&
            (runs.lastReady[bit / 64] >> (bit % 64) & 1))
          count = std::max(count, context->convergeLimit - 1);
        if (slot < context->nativeScheduleActors.size())
          addProcess(count, context->nativeScheduleActors[slot]);
      };
      for (uint64_t index = 0; index != plan->merged_fragment_count; ++index)
        addOwner(plan->merged_fragments[index].bit,
                 plan->merged_fragments[index].actor_slot);
      // One owner can run the bodies of several processes.
      for (uint64_t index = 0; index != plan->fanout_entry_count; ++index)
        if (const auto &entry = plan->fanout_entries[index];
            (entry.reserved & TALOS_RT_FANOUT_ROUTE_MASK) ==
            TALOS_RT_FANOUT_DIRECT)
          addOwner(entry.merged_bit, entry.actor_slot);
    }
  }
  std::vector<std::pair<std::string, uint64_t>> entries(counts.begin(),
                                                        counts.end());
  std::stable_sort(
      entries.begin(), entries.end(),
      [](const auto &a, const auto &b) { return a.second > b.second; });
  if (entries.size() > kReportedProcesses)
    entries.resize(kReportedProcesses);
  std::fprintf(stderr,
               "error: the design did not converge at time %" PRIu64
               ": a process ran %" PRIu64 " times without time advancing\n",
               context->schedulerTime, context->convergeLimit);
  for (const auto &[text, count] : entries)
    std::fprintf(stderr, "  still running: %s\n", text.c_str());
  std::fprintf(stderr,
               "  This is a limit, not a proof that it never converges. "
               "--converge-limit=N raises it, 0 turns it off.\n");
}
