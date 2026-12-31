//===- MonitorWaits.cpp - What the $monitor and $fmonitor tasks wait for --===//
//
// IEEE 1800-2023 4.4.2.9, 21.2.3, 21.3.2: a monitor displays its arguments at
// the end of a time step in which the value of one of them differs from the
// value displayed last. A value that changes and changes back within the step
// displays nothing. So nothing wakes a monitor while the step runs. At its
// end, the Postponed region evaluates the arguments of each monitor that is
// due, all of them once, and wakes the monitor when a value differs. The
// display then takes these values.
//
// A monitor whose arguments read only static signals subscribes to nothing.
// The runtime keeps the words of the design state that they read
// (MonitorWord), and the monitor is due when one of them differs from what it
// was at the last evaluation. The generated clock loop makes this comparison
// itself (talos_rt_slot_watches_v1) and calls the runtime for a difference.
//
// Any other monitor subscribes to what its arguments read, and is due after a
// change (SignalWaitLatch::monitorChange). How often an argument with an effect
// is evaluated, such as a function that reads a file, can be seen. So a list
// with such an argument always compares the words too: a signal that changed
// back is no change.
//
// Nobody can see how often a list without effects is evaluated. Its evaluation
// skips the arguments that read nothing new and stops at the first value that
// differs, and the display evaluates the list itself.
//
// The value of an argument can also differ from one step to the next while
// nothing that it depends on changes: $sampled follows a step later (16.5.1),
// $past at a clock tick (16.9.3), and `x + $time` with the time. Such an
// argument (TALOS_RT_OBSERVER_FOLLOWS_TIME) is evaluated at the end of each
// step, and the others then only if it differs.
//
//===----------------------------------------------------------------------===//

#include "MonitorWaits.h"

#include "ComputedWaits.h"
#include "ProcessObservers.h"
#include "ProcessShared.h"
#include "RuntimeInternal.h"
#include "SignalSemantics.h"
#include "talos/Runtime/MonitorWatch.h"

#include <algorithm>
#include <cstring>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

using namespace talos::runtime;
using talos::process::computedWaitSpan;
using talos::process::findObserverDescriptor;

namespace {

// $monitoroff suspends the reports of the $monitor, not of an $fmonitor
// (21.3.2). $monitoron displays at once and has the monitor wait anew.
bool suspended(const talos_rt_context *context, const MonitorWaiter &waiter) {
  return !context->monitorEnabled &&
         waiter.logical == context->monitorLogicalProcessToken;
}

struct StateWord {
  uint64_t value = 0;
  uint64_t unknown = 0;
};

// The current value of a word of the design state.
StateWord readStateWord(talos_rt_context *context, uint64_t word) {
  const talos_rt_native_schedule_plan *plan =
      context->stateValue.shared()
          ? nullptr
          : selectCanonicalReadPlanesUnlocked(
                context, word * 64,
                std::min<uint64_t>(64, context->execution->state_bit_count -
                                           word * 64));
  StateWord result;
  if (!plan) {
    result.value = context->stateValue[word];
    result.unknown = context->stateUnknown[word];
    return result;
  }
  const uint64_t bytes = std::min<uint64_t>(
      8, (context->execution->state_bit_count + 7) / 8 - word * 8);
  std::memcpy(&result.value, plan->state_value + word * 8, bytes);
  if (plan->state_unknown)
    std::memcpy(&result.unknown, plan->state_unknown + word * 8, bytes);
  return result;
}

SignalWaitLatch *latchOf(talos_rt_context *context, uint64_t logical) {
  if (logical & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) {
    ScheduledProcess *process = findLiveScheduledProcess(
        context, logical & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG);
    return process ? process->signalLatch.get() : nullptr;
  }
  ScheduledDesignTask *task = findDesignTask(context, logical);
  return task ? task->signalLatch.get() : nullptr;
}

struct StatePlanes {
  const uint8_t *value = nullptr;
  const uint8_t *unknown = nullptr;
};

// The planes that hold the current value of every bit of the design state, if
// there are such. While generated code keeps an image of its own and the
// runtime has written to the other, or VPI observes it, which image holds a bit
// depends on the last writer (selectCanonicalReadPlanesUnlocked).
StatePlanes currentPlanes(talos_rt_context *context) {
  if (!context->stateValue.shared())
    if (const auto *plan = directStateReadPlanUnlocked(context)) {
      if (context->vpiObservationDemand ||
          context->nativeScheduleDirtyRootsPresent)
        return {};
      return {plan->state_value, plan->state_unknown};
    }
  return {reinterpret_cast<const uint8_t *>(context->stateValue.data()),
          reinterpret_cast<const uint8_t *>(context->stateUnknown.data())};
}

StateWord readStateWord(talos_rt_context *context, const StatePlanes &planes,
                        uint64_t word) {
  if (!planes.value)
    return readStateWord(context, word);
  StateWord result;
  std::memcpy(&result.value, planes.value + word * 8, 8);
  if (planes.unknown)
    std::memcpy(&result.unknown, planes.unknown + word * 8, 8);
  return result;
}

// Whether `word` differs from what it was at the last evaluation.
bool wordDiffers(talos_rt_context *context, const StatePlanes &planes,
                 const MonitorWord &word) {
  const StateWord current = readStateWord(context, planes, word.word);
  return (((current.value ^ word.value) | (current.unknown ^ word.unknown)) &
          word.mask) != 0;
}

// Whether a word that the arguments of `waiter` read does.
bool wordsDiffer(talos_rt_context *context, const StatePlanes &planes,
                 const MonitorWaiter &waiter) {
  return std::any_of(waiter.words.begin(), waiter.words.end(),
                     [&](const MonitorWord &word) {
                       return wordDiffers(context, planes, word);
                     });
}

// Whether the arguments of `wait` read an event that was triggered in this time
// step. `extras` are the objects that the wait watches beyond its dependencies.
bool readsTriggeredEvent(const talos_rt_context *context,
                         const talos_rt_computed_wait_record_v1 &wait,
                         const ComputedWaitExtraReads &extras) {
  auto triggered = [&](uint64_t event) {
    auto found = context->events.find(event);
    return found != context->events.end() && found->second.generation != 0 &&
           found->second.lastTriggeredTime == context->schedulerTime;
  };
  auto watchesTriggered = [&](uint64_t token) {
    auto found = context->eventWatchTokenEvents.find(token);
    return found != context->eventWatchTokenEvents.end() &&
           triggered(found->second);
  };
  const auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
      &wait, wait.dependencies_offset, wait.dependency_count);
  for (uint32_t index = 0; dependencies && index != wait.dependency_count;
       ++index)
    if (dependencies[index].kind == TALOS_RT_OBSERVER_DEPENDENCY_EVENT
            ? triggered(dependencies[index].stable_id)
            : dependencies[index].kind ==
                      TALOS_RT_OBSERVER_DEPENDENCY_MANAGED &&
                  watchesTriggered(dependencies[index].stable_id))
      return true;
  return std::any_of(
      extras.begin(), extras.end(), [&](const std::vector<uint64_t> &tokens) {
        return std::any_of(tokens.begin(), tokens.end(), watchesTriggered);
      });
}

// If the state of an event that the arguments read ends with this time step,
// the monitor is due in the next one (15.5.3).
void noteTriggeredEvents(talos_rt_context *context, MonitorWaiter &waiter,
                         const talos_rt_computed_wait_record_v1 &wait,
                         const ComputedWaitExtraReads &extras) {
  waiter.triggeredAt = UINT64_MAX;
  if (!waiter.subscribed || !readsTriggeredEvent(context, wait, extras))
    return;
  waiter.triggeredAt = context->schedulerTime;
  context->slotWatches.pending |= kMonitorPendingDue;
}

// Takes the current words as those of the last evaluation, also in the
// comparisons of the generated loop.
void refreshWords(talos_rt_context *context, const StatePlanes &planes,
                  MonitorWaiter &waiter) {
  talos_rt_slot_watch_v1 *entry =
      waiter.compared ? context->slotWatchEntries.data() + waiter.firstEntry
                      : nullptr;
  for (MonitorWord &word : waiter.words) {
    const StateWord current = readStateWord(context, planes, word.word);
    word.value = current.value;
    word.unknown = current.unknown;
    if (!entry)
      continue;
    entry++->expected = current.value & word.mask;
    if (context->slotWatchPlanes == 2)
      entry++->expected = current.unknown & word.mask;
  }
}

// Gives the generated loop the comparisons that find a monitor due. They stay
// as they are, but for the expected words, until a monitor comes, goes or
// reads something else, the monitor flag changes or the planes move.
void updateSlotWatches(talos_rt_context *context) {
  talos_rt_slot_watches_v1 &slot = context->slotWatches;
  auto &entries = context->slotWatchEntries;
  entries.clear();
  const StatePlanes planes = currentPlanes(context);
  context->slotWatchPlane = planes.value;
  context->slotWatchPlanes = planes.unknown ? 2 : 1;
  slot.pending &= ~(kMonitorPendingRead | kMonitorPendingStep);
  for (MonitorWaiter &waiter : context->monitorWaiters) {
    waiter.compared = false;
    if (suspended(context, waiter))
      continue;
    if (waiter.followsTime)
      slot.pending |= kMonitorPendingStep;
    if (waiter.subscribed) {
      const SignalWaitLatch *latch = latchOf(context, waiter.logical);
      if (waiter.triggeredAt != UINT64_MAX ||
          (latch && latch->monitorChange > MonitorChange::None))
        slot.pending |= kMonitorPendingDue;
      continue;
    }
    if (!planes.value) {
      if (!waiter.words.empty())
        slot.pending |= kMonitorPendingRead;
      continue;
    }
    waiter.compared = true;
    waiter.firstEntry = entries.size();
    for (const MonitorWord &word : waiter.words) {
      const uint64_t offset = word.word * 8;
      entries.push_back(
          {planes.value + offset, word.mask, word.value & word.mask});
      if (planes.unknown)
        entries.push_back(
            {planes.unknown + offset, word.mask, word.unknown & word.mask});
    }
  }
  slot.count = static_cast<uint32_t>(entries.size());
  slot.entries = entries.data();
}

bool isMonitor(const talos_rt_context *context, uint64_t logical) {
  return context->monitorLogicalProcessToken == logical ||
         (!context->fileMonitors.empty() &&
          context->fileMonitors.count(logical) != 0);
}

// The bits of the state that `dependency` names, as one mask for each word.
// Calls `take` with them until it returns false. Returns false too if the
// dependency is no signal of the design state.
template <typename Take>
bool forEachWord(talos_rt_context *context,
                 const talos_rt_computed_dependency_v1 &dependency, Take take) {
  talos_rt_stable_handle_v1 decoded;
  if (dependency.kind != TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL ||
      !talos_rt_stable_handle_decode(dependency.stable_id, &decoded) ||
      decoded.offset < 0 || decoded.kind == TALOS_RT_STABLE_HANDLE_AUTOMATIC)
    return false;
  uint64_t begin = static_cast<uint64_t>(decoded.offset);
  if (decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC) {
    const NativeStaticState *state = findNativeStaticState(context, decoded.id);
    if (!state)
      return false;
    begin += state->bitOffset;
  }
  const uint64_t stateBits = context->execution->state_bit_count;
  if (dependency.width == 0 || begin >= stateBits ||
      dependency.width > stateBits - begin)
    return false;
  const uint64_t end = begin + dependency.width;
  for (uint64_t word = begin / 64; word * 64 < end; ++word) {
    const uint64_t low = std::max(begin, word * 64) - word * 64;
    const uint64_t high = std::min(end - word * 64, uint64_t{64});
    const uint64_t mask =
        (high == 64 ? ~uint64_t{0} : (uint64_t{1} << high) - 1) &
        (~uint64_t{0} << low);
    if (!take(word, mask))
      return false;
  }
  return true;
}

// The bit of argument `index` in a set of arguments. All from the 64th on share
// one.
uint64_t monitorArgumentBit(size_t index) {
  return uint64_t{1} << std::min<size_t>(index, 63);
}

// Collects the words of the state that hold what the arguments of the wait
// read. Leaves `waiter` subscribed unless every argument reads static signals
// only (as MonitorWatchAnalysis has it at compile time).
void collectWords(talos_rt_context *context, MonitorWaiter &waiter,
                  const talos_rt_execution_descriptor_v1 *execution) {
  waiter.subscribed = true;
  waiter.comparesWords = false;
  waiter.followsTime = false;
  waiter.hasEffects = true;
  waiter.words.clear();
  waiter.otherArguments = ~uint64_t{0};
  if (!execution)
    return;
  bool hasEffects = false, known = true;
  for (const talos_rt_computed_observer_v1 &observer : waiter.observers) {
    const talos_rt_observer_descriptor_v1 *descriptor =
        findObserverDescriptor(execution, observer.code_unit_id);
    known &= descriptor && !hasArgumentRefCaptures(*descriptor);
    const uint32_t flags = descriptor ? descriptor->flags : 0;
    waiter.followsTime |= (flags & TALOS_RT_OBSERVER_FOLLOWS_TIME) != 0;
    hasEffects |= (flags & TALOS_RT_OBSERVER_HAS_EFFECTS) != 0;
  }
  if (!known)
    return;
  waiter.hasEffects = hasEffects;
  // A single $fmonitor site can run repeatedly. Count the other active
  // waits too. Without a clock loop, allow a pair of words, enough
  // for a net and its index or for a scalar that crosses a word boundary.
  size_t limit =
      context->nativeSchedulePlan ? TALOS_RT_MAX_MONITOR_WATCH_WORDS : 2;
  for (const MonitorWaiter &other : context->monitorWaiters)
    if (&other != &waiter && !other.subscribed &&
        isMonitor(context, other.logical))
      limit -= std::min(limit, other.words.size());
  // More words are of no use to the generated loop, but tell which arguments
  // may differ. How often a list with an effect is evaluated depends on them.
  const size_t most =
      hasEffects ? SIZE_MAX : size_t{TALOS_RT_MAX_MONITOR_WATCH_WORDS};
  uint64_t otherArguments = 0;
  for (size_t index = 0; index != waiter.observers.size(); ++index) {
    const uint64_t argument = monitorArgumentBit(index);
    const talos_rt_computed_observer_v1 &observer = waiter.observers[index];
    for (uint32_t offset = 0; offset != observer.dependency_count; ++offset) {
      const talos_rt_computed_dependency_v1 &dependency =
          waiter.dependencies[observer.dependency_begin + offset];
      if (dependency.kind != TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL)
        otherArguments |= argument;
      else
        known &=
            forEachWord(context, dependency, [&](uint64_t word, uint64_t mask) {
              waiter.words.push_back({word, mask, argument, 0, 0});
              return waiter.words.size() <= most;
            });
      if (!known) {
        waiter.words.clear();
        return;
      }
    }
  }
  waiter.comparesWords = true;
  waiter.otherArguments = otherArguments;
  waiter.subscribed = otherArguments != 0 || waiter.words.size() > limit;
  // Arguments that share a word share its comparison.
  std::sort(waiter.words.begin(), waiter.words.end(),
            [](const MonitorWord &lhs, const MonitorWord &rhs) {
              return lhs.word < rhs.word;
            });
  size_t count = 0;
  for (const MonitorWord &word : waiter.words)
    if (count != 0 && waiter.words[count - 1].word == word.word) {
      waiter.words[count - 1].mask |= word.mask;
      waiter.words[count - 1].arguments |= word.arguments;
    } else {
      waiter.words[count++] = word;
    }
  waiter.words.resize(count);
}

// Whether `waiter` holds the observers and dependencies of `wait`. An argument
// can read another object or element each time that it is displayed.
template <typename Record>
bool matches(const std::vector<Record> &kept, const Record *records,
             uint32_t count) {
  return kept.size() == count &&
         (count == 0 ||
          std::memcmp(kept.data(), records, count * sizeof(Record)) == 0);
}

// Drops the records of the monitors that ended, or that another display list
// replaced (21.2.3).
void dropEndedMonitors(talos_rt_context *context) {
  auto &waiters = context->monitorWaiters;
  auto ended = [&](const MonitorWaiter &waiter) {
    if (waiter.waiting)
      return false;
    if (!isMonitor(context, waiter.logical))
      return true;
    const uint64_t token =
        waiter.logical & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;
    if (token != waiter.logical)
      return !findLiveScheduledProcess(context, token);
    const ScheduledDesignTask *task = findDesignTask(context, token);
    return !task || task->terminated;
  };
  const auto last = std::remove_if(waiters.begin(), waiters.end(), ended);
  if (last == waiters.end())
    return;
  context->runningMonitors -= static_cast<size_t>(waiters.end() - last);
  waiters.erase(last, waiters.end());
  updateSlotWatches(context);
}

// The arguments of `waiter` that read a word with another value than at the
// last evaluation, or something that no word tells.
uint64_t changedArguments(talos_rt_context *context, const StatePlanes &planes,
                          const MonitorWaiter &waiter) {
  uint64_t arguments = waiter.otherArguments;
  for (const MonitorWord &word : waiter.words)
    if (wordDiffers(context, planes, word))
      arguments |= word.arguments;
  return arguments;
}

// The objects that the argument `index` of `wait` read last.
std::vector<uint64_t>
watchedObjects(const talos_rt_computed_wait_record_v1 &wait, uint32_t index,
               const ComputedWaitExtraReads &extras) {
  std::vector<uint64_t> objects;
  if (index < extras.size())
    objects = extras[index];
  const auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
      &wait, wait.observers_offset, wait.observer_count);
  const auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
      &wait, wait.dependencies_offset, wait.dependency_count);
  for (uint32_t offset = 0; offset != observers[index].dependency_count;
       ++offset) {
    const talos_rt_computed_dependency_v1 &dependency =
        dependencies[observers[index].dependency_begin + offset];
    if (dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED)
      objects.push_back(dependency.stable_id);
  }
  return objects;
}

// Which arguments of a monitor to evaluate.
enum class MonitorArguments { All, FollowingTime, Others };

// IEEE 1800-2023 21.2.3: evaluates the arguments of the waiting monitor
// `logical`, each once, and wakes it if one of them differs from its last
// value. `triggered` tells that. With `byTime` it is due only because the value
// of an argument may differ in each time step: if none of these does, the
// others are not evaluated, since nothing that they read has changed. A select
// whose strength is compared then uses the selectors of its last evaluation. It
// is evaluated with the others if a value differs. A list without effects needs
// no more than the first value that differs.
template <typename Process>
bool evaluateMonitor(talos_rt_context *context, uint64_t logical, bool byTime,
                     bool &triggered) {
  constexpr bool native = std::is_same_v<Process, ScheduledProcess>;
  Process *process = nullptr;
  talos_rt_computed_wait_record_v1 *wait = nullptr;
  // An evaluation can end the monitor and move the others.
  auto find = [&] {
    if constexpr (native) {
      process = findLiveScheduledProcess(
          context, logical & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG);
      wait = process ? computedWait(*process) : nullptr;
    } else {
      process = findDesignTask(context, logical);
      wait = process ? currentComputedWait(*process) : nullptr;
    }
    return wait && !process->signalTriggered;
  };
  auto executionOf = [&] {
    if constexpr (native)
      return process->instance->descriptor->execution;
    else
      return context->execution;
  };
  ObserverScratch scratch(context);
  bool waits = find(), differs = false, hasEffects = true;
  uint64_t changed = ~uint64_t{0};
  if (const MonitorWaiter *waiter =
          talos_rt_monitor_waiter_unlocked(context, logical);
      waiter && !waiter->hasEffects) {
    hasEffects = false;
    if (!waiter->followsTime && waiter->observers.size() > 1)
      changed = changedArguments(context, currentPlanes(context), *waiter);
  }
  // The arguments that used the selectors of an earlier evaluation.
  std::vector<uint32_t> selects;
  auto evaluate = [&](MonitorArguments which) {
    for (uint32_t index = 0;
         waits && index != wait->clause_count && (hasEffects || !differs);
         ++index) {
      const auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
          wait, wait->observers_offset, wait->observer_count);
      const talos_rt_computed_clause_v1 *clauses = computedWaitClauses(*wait);
      if (!observers || !clauses)
        return false;
      const talos_rt_computed_clause_v1 clause = clauses[index];
      // An object that the argument read can change without a word.
      const ComputedWaitExtraReads &extras = process->computedExtraReads;
      if (!(changed & monitorArgumentBit(clause.primary_observer)) &&
          (clause.primary_observer >= extras.size() ||
           extras[clause.primary_observer].empty()))
        continue;
      const talos_rt_computed_observer_v1 observer =
          observers[clause.primary_observer];
      const talos_rt_observer_descriptor_v1 *descriptor =
          findObserverDescriptor(executionOf(), observer.code_unit_id);
      if (!descriptor)
        return false;
      const bool followsTime =
          (descriptor->flags & TALOS_RT_OBSERVER_FOLLOWS_TIME) != 0;
      if ((which == MonitorArguments::FollowingTime && !followsTime) ||
          (which == MonitorArguments::Others && followsTime &&
           std::find(selects.begin(), selects.end(), index) == selects.end()))
        continue;
      MonitorWaiter *waiter =
          talos_rt_monitor_waiter_unlocked(context, logical);
      if (!waiter)
        return false;
      waiter->comparesTime = which == MonitorArguments::FollowingTime;
      waiter->usesSelectors = false;
      waiter->evaluated = clause.primary_observer;
      // It may use its selectors again, and then watches the same objects.
      if (waiter->comparesTime &&
          (descriptor->flags & TALOS_RT_OBSERVER_HAS_EFFECTS) != 0)
        waiter->reads[waiter->evaluated] = watchedObjects(
            *wait, waiter->evaluated, process->computedExtraReads);
      std::vector<uint64_t> reads;
      const bool readsObjects = watchesManagedValues(
          observer,
          computedWaitSpan<talos_rt_computed_dependency_v1>(
              wait, wait->dependencies_offset, wait->dependency_count));
      if (!talos_rt_evaluate_monitor_argument_unlocked(
              context, *process, clause.primary_observer, scratch.value,
              scratch.unknown, readsObjects ? &reads : nullptr))
        return false;
      waits = find();
      waiter = talos_rt_monitor_waiter_unlocked(context, logical);
      if (!waits || !waiter)
        break;
      waiter->comparesTime = false;
      if (waiter->usesSelectors)
        selects.push_back(index);
      if (clause.primary_observer < waiter->reads.size())
        waiter->reads[clause.primary_observer] = std::move(reads);
      differs |= computedClauseOccurs(*descriptor, *wait, observer, clause,
                                      scratch.value, scratch.unknown,
                                      /*eventTriggered=*/false,
                                      /*postponed=*/true);
    }
    return true;
  };
  if (!evaluate(byTime ? MonitorArguments::FollowingTime
                       : MonitorArguments::All) ||
      (byTime && differs && !evaluate(MonitorArguments::Others)))
    return false;
  MonitorWaiter *waiter = talos_rt_monitor_waiter_unlocked(context, logical);
  if (!waits || !waiter)
    return true;
  // What the evaluation itself wrote is no change.
  refreshWords(context, currentPlanes(context), *waiter);
  if (process->signalLatch &&
      process->signalLatch->monitorChange != MonitorChange::Unused)
    process->signalLatch->monitorChange = MonitorChange::None;
  noteTriggeredEvents(context, *waiter, *wait, process->computedExtraReads);
  waiter->sampled = differs && hasEffects;
  if (differs) {
    resumeFromWait(context, *process, *wait);
    wakeWaiter(context, *process);
    triggered = true;
  }
  return true;
}

} // namespace

// Finds the record of a monitor. The monitors that wake together wait again in
// the order of the records, so the search goes on from the last one found.
MonitorWaiter *talos_rt_monitor_waiter_unlocked(talos_rt_context *context,
                                                uint64_t logical) {
  auto &waiters = context->monitorWaiters;
  const size_t count = waiters.size();
  size_t index = context->monitorWaiterHint;
  for (size_t visited = 0; visited != count; ++visited, ++index) {
    if (index >= count)
      index = 0;
    if (waiters[index].logical == logical) {
      context->monitorWaiterHint = index;
      return &waiters[index];
    }
  }
  return nullptr;
}

extern "C" uint32_t talos_rt_v1_monitor_sampled(talos_rt_context *context) {
  if (!context)
    return 0;
  ContextMutexLock lock(context);
  MonitorWaiter *waiter = talos_rt_monitor_waiter_unlocked(
      context, context->activeLogicalProcessToken);
  if (!waiter)
    return 0;
  if (!waiter->comparesTime)
    return waiter->sampled;
  // The argument goes on watching the objects that its selectors read.
  waiter->usesSelectors = true;
  if (context->observerManagedReads)
    context->observerManagedReads->insert(
        context->observerManagedReads->end(),
        waiter->reads[waiter->evaluated].begin(),
        waiter->reads[waiter->evaluated].end());
  return 1;
}

MonitorWaitKind talos_rt_begin_monitor_wait_unlocked(
    talos_rt_context *context, talos_rt_computed_wait_record_v1 &wait,
    const talos_rt_execution_descriptor_v1 *execution, uint64_t logical,
    const ComputedWaitExtraReads &extras) {
  if (!isMonitor(context, logical))
    return MonitorWaitKind::None;
  const auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
      &wait, wait.observers_offset, wait.observer_count);
  const auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
      &wait, wait.dependencies_offset, wait.dependency_count);
  if (!observers || !dependencies) {
    context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
    return MonitorWaitKind::None;
  }
  // The plan of a design with a monitor task has the hook
  // (TALOS_RT_NATIVE_SCHEDULE_POSTPONED_HOOKS), so every slot end gets here.
  TALOS_RT_TRY {
    MonitorWaiter *waiter = talos_rt_monitor_waiter_unlocked(context, logical);
    if (!waiter) {
      context->monitorWaiters.emplace_back();
      waiter = &context->monitorWaiters.back();
      waiter->logical = logical;
    } else if (!waiter->waiting) {
      --context->runningMonitors;
    }
    // The initial display is itself the Postponed sample (21.2.3, 4.4.2.9).
    waiter->evaluatedAt = context->schedulerTime;
    waiter->waiting = true;
    // The values that a display took from an evaluation are older than what an
    // argument of another monitor wrote since.
    const bool sampled = std::exchange(waiter->sampled, false);
    const StatePlanes planes = currentPlanes(context);
    if (!matches(waiter->observers, observers, wait.observer_count) ||
        !matches(waiter->dependencies, dependencies, wait.dependency_count)) {
      waiter->reads.assign(wait.observer_count, {});
      waiter->observers.assign(observers, observers + wait.observer_count);
      waiter->dependencies.assign(dependencies,
                                  dependencies + wait.dependency_count);
      collectWords(context, *waiter, execution);
      waiter->compared = false;
      refreshWords(context, planes, *waiter);
      updateSlotWatches(context);
    } else if (!sampled) {
      refreshWords(context, planes, *waiter);
    }
    if (!sampled)
      if (SignalWaitLatch *latch = latchOf(context, logical))
        latch->monitorChange = MonitorChange::None;
    noteTriggeredEvents(context, *waiter, wait, extras);
    context->postponedSlotHooks |= kMonitorSlotHook;
    return waiter->subscribed ? MonitorWaitKind::Subscribed
                              : MonitorWaitKind::Watched;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return MonitorWaitKind::None;
}

bool talos_rt_end_monitor_wait_unlocked(talos_rt_context *context,
                                        uint64_t logical) {
  // The monitor keeps its record while it displays.
  MonitorWaiter *waiter = talos_rt_monitor_waiter_unlocked(context, logical);
  if (!waiter || !waiter->waiting)
    return true;
  waiter->waiting = false;
  ++context->runningMonitors;
  return waiter->subscribed;
}

void talos_rt_update_slot_watches_unlocked(talos_rt_context *context) {
  updateSlotWatches(context);
}

void talos_rt_refresh_slot_watches_unlocked(talos_rt_context *context) {
  if ((context->slotWatches.pending & kMonitorPendingRead) ||
      context->slotWatchPlane != currentPlanes(context).value)
    updateSlotWatches(context);
}

bool talos_rt_monitor_due_unlocked(talos_rt_context *context) {
  // A monitor that is not waiting may have ended. A generated loop that read
  // the hook byte on entry leaves once after the last one did.
  if (context->runningMonitors)
    return true;
  if (context->monitorWaiters.empty())
    return (context->postponedSlotHooks & kMonitorSlotHook) != 0;
  const uint32_t pending = context->slotWatches.pending;
  if ((pending & kMonitorPendingDue) ||
      ((pending & kMonitorPendingStep) &&
       context->monitorStep != context->schedulerTime))
    return true;
  if (pending & kMonitorPendingRead)
    return std::any_of(context->monitorWaiters.begin(),
                       context->monitorWaiters.end(),
                       [&](const MonitorWaiter &waiter) {
                         return !suspended(context, waiter) &&
                                wordsDiffer(context, {}, waiter);
                       });
  if (context->slotWatchEntries.empty())
    return false;
  if (context->slotWatchPlane != currentPlanes(context).value)
    return true;
  return std::any_of(context->slotWatchEntries.begin(),
                     context->slotWatchEntries.end(),
                     [](const talos_rt_slot_watch_v1 &entry) {
                       uint64_t word;
                       std::memcpy(&word, entry.address, sizeof(word));
                       return ((word ^ entry.expected) & entry.mask) != 0;
                     });
}

bool talos_rt_evaluate_postponed_observers_unlocked(talos_rt_context *context,
                                                    bool &triggered) {
  triggered = false;
  if (!context)
    return false;
  TALOS_RT_TRY {
    if (context->slotWatches.pending & kMonitorPendingRead)
      talos_rt_refresh_slot_watches_unlocked(context);
    if (!talos_rt_monitor_due_unlocked(context))
      return true;
    if (context->runningMonitors)
      dropEndedMonitors(context);
    if (context->monitorWaiters.empty()) {
      // The last monitor left (finished or replaced).
      context->postponedSlotHooks &= ~kMonitorSlotHook;
      context->postponedHooksDisarmed = true;
      return true;
    }
    talos_rt_refresh_slot_watches_unlocked(context);
    const StatePlanes planes = currentPlanes(context);
    context->slotWatches.pending &= ~kMonitorPendingDue;
    const bool newStep = context->monitorStep != context->schedulerTime;
    context->monitorStep = context->schedulerTime;
    std::vector<uint64_t> due = std::move(context->dueMonitors);
    due.clear();
    for (MonitorWaiter &waiter : context->monitorWaiters) {
      if (!waiter.waiting || suspended(context, waiter))
        continue;
      SignalWaitLatch *latch =
          waiter.subscribed ? latchOf(context, waiter.logical) : nullptr;
      const MonitorChange change =
          latch ? latch->monitorChange : MonitorChange::None;
      bool changed = change == MonitorChange::Object ||
                     (waiter.triggeredAt != UINT64_MAX &&
                      waiter.triggeredAt != context->schedulerTime);
      if (!changed && (!waiter.subscribed || change == MonitorChange::Signal)) {
        changed = !waiter.comparesWords || wordsDiffer(context, planes, waiter);
        if (!changed && latch)
          latch->monitorChange = MonitorChange::None;
      }
      // One display per time step (21.2.3). What an evaluation in this step
      // changes is for the next one.
      if (waiter.evaluatedAt == context->schedulerTime) {
        if (changed || waiter.triggeredAt != UINT64_MAX)
          context->slotWatches.pending |= kMonitorPendingDue;
        continue;
      }
      if (!changed && !(newStep && waiter.followsTime))
        continue;
      waiter.evaluatedAt = context->schedulerTime;
      waiter.dueByTime = !changed;
      due.push_back(waiter.logical);
    }
    if (due.empty()) {
      context->dueMonitors = std::move(due);
      return true;
    }
    // One lane serves the managed values of all evaluations.
    std::optional<ManagedExecutionScope> managedExecution;
    if (context->managedHeap)
      if (managedExecution.emplace(context);
          managedExecution->getStatus() != TALOS_RT_OK) {
        context->schedulerStatus = managedExecution->getStatus();
        return false;
      }
    // The evaluations run as part of the Postponed region.
    const uint32_t homeRegion = context->activeHomeRegion;
    const uint32_t execRegion = context->activeExecRegion;
    context->activeHomeRegion = context->activeExecRegion =
        TALOS_RT_REGION_POSTPONED;
    const bool evaluated =
        std::all_of(due.begin(), due.end(), [&](uint64_t logical) {
          const MonitorWaiter *waiter =
              talos_rt_monitor_waiter_unlocked(context, logical);
          if (!waiter)
            return true;
          return logical & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG
                     ? evaluateMonitor<ScheduledProcess>(
                           context, logical, waiter->dueByTime, triggered)
                     : evaluateMonitor<ScheduledDesignTask>(
                           context, logical, waiter->dueByTime, triggered);
        });
    context->activeHomeRegion = homeRegion;
    context->activeExecRegion = execRegion;
    if (!evaluated)
      return false;
    context->dueMonitors = std::move(due);
    return context->schedulerStatus == TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return false;
}
