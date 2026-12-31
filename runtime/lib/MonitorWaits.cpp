//===- MonitorWaits.cpp - What the $monitor and $fmonitor tasks wait for --===//
//
// IEEE 1800-2023 4.4.2.9, 21.2.3, 21.3.2: a monitor displays its arguments at
// the end of a time step in which the value of one of them differs from the
// value displayed last. A value that changes and changes back within the step
// displays nothing. So nothing wakes a monitor while the step runs. At its
// end, the Postponed region evaluates the arguments of each monitor that is
// due, once, and wakes the monitor when a value differs.
//
// A monitor whose arguments read only static signals subscribes to nothing.
// The runtime keeps the words of the design state that they read
// (MonitorWord), and the monitor is due when one of them differs from what it
// was at the last evaluation. The generated clock loop makes this comparison
// itself (talos_rt_slot_watches_v1) and calls the runtime for a difference.
//
// Any other monitor subscribes to what its arguments read. A change marks the
// arguments due (SignalWaitLatch::dueArguments).
//
// How often an argument with an effect is evaluated, such as a function that
// reads a file, can be seen. Both kinds of monitor evaluate it for a comparison
// only if a signal that it reads ends the step with another value, or an object
// or event that it depends on changed (MonitorWaiter::inputs).
//
// The value of an argument can also differ from one step to the next while
// nothing that it depends on changes: $sampled follows a step later (16.5.1),
// $past at a clock tick (16.9.3), and `x + $time` with the time. Such an
// argument (TALOS_RT_OBSERVER_FOLLOWS_TIME) is due at the end of each step.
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
#include <type_traits>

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

const SignalWaitLatch *latchOf(talos_rt_context *context, uint64_t logical) {
  if (logical & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) {
    const ScheduledProcess *process = findLiveScheduledProcess(
        context, logical & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG);
    return process ? process->signalLatch.get() : nullptr;
  }
  const ScheduledDesignTask *task = findDesignTask(context, logical);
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

// The arguments of `waiter` that read a word which differs from what it was at
// the last evaluation.
bool findDifferentArguments(talos_rt_context *context,
                            const StatePlanes &planes,
                            const MonitorWaiter &waiter,
                            MonitorArguments *arguments = nullptr) {
  bool changed = false;
  for (const MonitorWord &word : waiter.words) {
    const StateWord current = readStateWord(context, planes, word.word);
    const uint64_t different =
        (current.value ^ word.value) | (current.unknown ^ word.unknown);
    if (!(different & word.mask))
      continue;
    if (!arguments)
      return true;
    changed = true;
    for (uint32_t index = word.firstRead; index != word.endRead; ++index)
      if (waiter.reads[index].mask & different)
        arguments->set(waiter.reads[index].argument);
  }
  return changed;
}

// If another argument causes a display, an unchanged selector still supplies
// the index in its cell. Keep the reads of that index for the next wait too
// (IEEE 1800-2023 21.2.3).
template <typename Process>
void keepIndexReads(Process &process, uint32_t index,
                    MonitorWaiter::Sample &sample) {
  talos_rt_computed_wait_record_v1 *wait;
  if constexpr (std::is_same_v<Process, ScheduledProcess>)
    wait = computedWait(process);
  else
    wait = currentComputedWait(process);
  if (!wait)
    return;
  auto *observers = computedWaitSpan<talos_rt_computed_observer_v1>(
      wait, wait->observers_offset, wait->observer_count);
  auto *dependencies = computedWaitSpan<talos_rt_computed_dependency_v1>(
      wait, wait->dependencies_offset, wait->dependency_count);
  if (!observers || !dependencies)
    return;
  if (index < process.computedExtraReads.size())
    sample.reads = process.computedExtraReads[index];
  const auto &observer = observers[index];
  for (uint32_t i = 0; i != observer.dependency_count; ++i) {
    const auto &dependency = dependencies[observer.dependency_begin + i];
    if (dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_MANAGED &&
        dependency.stable_id)
      sample.reads.push_back(dependency.stable_id);
  }
}

// Takes the current words as those of the last evaluation, also in the
// comparisons of the generated loop.
void refreshWords(talos_rt_context *context, const StatePlanes &planes,
                  MonitorWaiter &waiter) {
  talos_rt_slot_watch_v1 *entry =
      waiter.compared ? context->slotWatchEntries.data() + waiter.firstEntry
                      : nullptr;
  for (MonitorInput &input : waiter.inputs) {
    const StateWord current = readStateWord(context, planes, input.word);
    input.value = current.value;
    input.unknown = current.unknown;
  }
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
    if (waiter.stepArguments.any())
      slot.pending |= kMonitorPendingStep;
    if (waiter.subscribed) {
      const SignalWaitLatch *latch = latchOf(context, waiter.logical);
      if (latch && latch->dueArguments && latch->dueArguments->any())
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

// Collects what the arguments with an effect of a subscribed monitor read.
void collectInputs(talos_rt_context *context, MonitorWaiter &waiter,
                   const talos_rt_execution_descriptor_v1 *execution) {
  for (uint32_t index = 0; index != waiter.observers.size(); ++index) {
    const talos_rt_computed_observer_v1 &observer = waiter.observers[index];
    const talos_rt_observer_descriptor_v1 *descriptor =
        findObserverDescriptor(execution, observer.code_unit_id);
    // An argument that follows the time is evaluated in each step.
    if (!descriptor ||
        !(descriptor->flags & TALOS_RT_OBSERVER_HAS_EFFECTS) ||
        (descriptor->flags & TALOS_RT_OBSERVER_FOLLOWS_TIME) ||
        hasArgumentRefCaptures(*descriptor))
      continue;
    const size_t first = waiter.inputs.size();
    bool known = true;
    for (uint32_t offset = 0; known && offset != observer.dependency_count;
         ++offset) {
      const talos_rt_computed_dependency_v1 &dependency =
          waiter.dependencies[observer.dependency_begin + offset];
      if (dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL)
        known = forEachWord(context, dependency,
                            [&](uint64_t word, uint64_t mask) {
                              waiter.inputs.push_back({word, mask, 0, 0, index});
                              return true;
                            });
    }
    if (known)
      waiter.comparedArguments.set(index);
    else
      waiter.inputs.resize(first);
  }
}

// Adds the arguments in `changes` that have to be evaluated to those of
// `waiter`: all but those with an effect whose signals all have the values that
// they had at the last evaluation.
void addDueArguments(talos_rt_context *context, const StatePlanes &planes,
                     MonitorWaiter &waiter, const MonitorChanges &changes) {
  if (waiter.comparedArguments.any()) {
    waiter.dueArguments = changes.objects;
    for (uint32_t index = 0; index != waiter.observers.size(); ++index)
      if (changes.test(index) && !waiter.comparedArguments.test(index))
        waiter.dueArguments.set(index);
    for (const MonitorInput &input : waiter.inputs) {
      if (!changes.test(input.argument) ||
          waiter.dueArguments.test(input.argument))
        continue;
      const StateWord current = readStateWord(context, planes, input.word);
      if (((current.value ^ input.value) | (current.unknown ^ input.unknown)) &
          input.mask)
        waiter.dueArguments.set(input.argument);
    }
    return;
  }
  waiter.dueArguments.merge(changes);
}

// Collects the words of the state that hold what the arguments of the wait
// read. Leaves `waiter` subscribed unless every argument reads static signals
// only (as MonitorWatchAnalysis has it at compile time).
void collectWords(talos_rt_context *context, MonitorWaiter &waiter,
                  const talos_rt_execution_descriptor_v1 *execution) {
  waiter.subscribed = true;
  waiter.stepArguments.reset(waiter.observers.size());
  waiter.dueArguments.reset(waiter.observers.size());
  waiter.words.clear();
  waiter.reads.clear();
  waiter.inputs.clear();
  waiter.comparedArguments.reset(waiter.observers.size());
  if (!execution)
    return;
  bool fixed = true;
  for (uint32_t index = 0; index != waiter.observers.size(); ++index) {
    const talos_rt_observer_descriptor_v1 *descriptor =
        findObserverDescriptor(execution, waiter.observers[index].code_unit_id);
    fixed &= descriptor && !hasArgumentRefCaptures(*descriptor);
    if (descriptor && (descriptor->flags & TALOS_RT_OBSERVER_FOLLOWS_TIME))
      waiter.stepArguments.set(index);
    waiter.samples[index].selector =
        descriptor && (descriptor->flags & TALOS_RT_OBSERVER_MONITOR_INDEX);
  }
  if (!fixed)
    return;
  struct Range {
    uint64_t word, mask;
    uint32_t argument;
  };
  std::vector<Range> ranges;
  // A single $fmonitor site can run repeatedly. Count the other active
  // waits too. Without a clock loop, allow a pair of words, enough
  // for a net and its index or for a scalar that crosses a word boundary.
  size_t limit =
      context->nativeSchedulePlan ? TALOS_RT_MAX_MONITOR_WATCH_WORDS : 2;
  for (const MonitorWaiter &other : context->monitorWaiters)
    if (&other != &waiter && isMonitor(context, other.logical))
      limit -= std::min(limit, other.words.size());
  auto collect = [&](const talos_rt_computed_dependency_v1 &dependency,
                     uint32_t argument) {
    return forEachWord(context, dependency, [&](uint64_t word, uint64_t mask) {
      if (ranges.size() == limit)
        return false;
      ranges.push_back({word, mask, argument});
      return true;
    });
  };
  for (uint32_t index = 0; index != waiter.observers.size(); ++index) {
    const talos_rt_computed_observer_v1 &observer = waiter.observers[index];
    for (uint32_t offset = 0; offset != observer.dependency_count; ++offset)
      if (!collect(waiter.dependencies[observer.dependency_begin + offset],
                   index))
        return;
  }
  // Arguments that share a word share its comparison.
  std::stable_sort(
      ranges.begin(), ranges.end(),
      [](const Range &lhs, const Range &rhs) { return lhs.word < rhs.word; });
  for (const Range &range : ranges) {
    const uint32_t read = static_cast<uint32_t>(waiter.reads.size());
    if (waiter.words.empty() || waiter.words.back().word != range.word)
      waiter.words.push_back({range.word, 0, 0, 0, read, read});
    waiter.words.back().mask |= range.mask;
    waiter.words.back().endRead = read + 1;
    waiter.reads.push_back({range.mask, range.argument});
  }
  waiter.subscribed = false;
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

extern "C" uint32_t talos_rt_v1_monitor_sample(talos_rt_context *context,
                                               uint32_t index,
                                               uint64_t *out_value) {
  if (!out_value)
    return 0;
  *out_value = 0;
  if (!context)
    return 0;
  ContextMutexLock lock(context);
  auto *waiter = talos_rt_monitor_waiter_unlocked(
      context, context->activeLogicalProcessToken);
  if (!waiter || waiter->sampledAt != context->schedulerTime ||
      index >= waiter->samples.size() || !waiter->samples[index].ready)
    return 0;
  *out_value = waiter->samples[index].word;
  return 1;
}

MonitorWaitKind talos_rt_begin_monitor_wait_unlocked(
    talos_rt_context *context, talos_rt_computed_wait_record_v1 &wait,
    const talos_rt_execution_descriptor_v1 *execution, uint64_t logical) {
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
    waiter->sampledAt = context->schedulerTime;
    waiter->waiting = true;
    waiter->dueArguments.clear();
    const StatePlanes planes = currentPlanes(context);
    if (!matches(waiter->observers, observers, wait.observer_count) ||
        !matches(waiter->dependencies, dependencies, wait.dependency_count)) {
      waiter->samples.resize(wait.observer_count);
      waiter->observers.assign(observers, observers + wait.observer_count);
      waiter->dependencies.assign(dependencies,
                                  dependencies + wait.dependency_count);
      collectWords(context, *waiter, execution);
      if (waiter->subscribed && execution)
        collectInputs(context, *waiter, execution);
      waiter->compared = false;
      refreshWords(context, planes, *waiter);
      updateSlotWatches(context);
    } else {
      refreshWords(context, planes, *waiter);
    }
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

void talos_rt_note_monitor_change_unlocked(talos_rt_context *context,
                                           SignalWaitLatch &latch,
                                           uint64_t token, bool designWaiter,
                                           uint64_t stableID,
                                           uint64_t bitWidth) {
  if (latch.allArguments && latch.dueArguments->first == latch.allArguments)
    return;
  talos_rt_computed_wait_record_v1 *wait = nullptr;
  if (designWaiter) {
    if (ScheduledDesignTask *task = findDesignTask(context, token))
      wait = currentComputedWait(*task);
  } else if (ScheduledProcess *process = findScheduledProcess(context, token)) {
    wait = computedWait(*process);
  }
  const auto *observers =
      wait ? computedWaitSpan<talos_rt_computed_observer_v1>(
                 wait, wait->observers_offset, wait->observer_count)
           : nullptr;
  const auto *dependencies =
      wait ? computedWaitSpan<talos_rt_computed_dependency_v1>(
                 wait, wait->dependencies_offset, wait->dependency_count)
           : nullptr;
  if (!observers || !dependencies)
    return;
  for (uint32_t index = 0; index != wait->observer_count; ++index)
    for (uint32_t offset = 0; offset != observers[index].dependency_count;
         ++offset) {
      const talos_rt_computed_dependency_v1 &dependency =
          dependencies[observers[index].dependency_begin + offset];
      if (dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL &&
          rangesOverlap(dependency.stable_id, dependency.width, stableID,
                        bitWidth)) {
        latch.dueArguments->set(index);
        break;
      }
    }
  if (latch.dueArguments->any())
    context->slotWatches.pending |= kMonitorPendingDue;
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
                                findDifferentArguments(context, {}, waiter);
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
    // An evaluation that writes makes a monitor due again.
    context->slotWatches.pending &= ~kMonitorPendingDue;
    const bool newStep = context->monitorStep != context->schedulerTime;
    context->monitorStep = context->schedulerTime;
    // Keeps the storage of these lists.
    std::vector<uint64_t> processes = std::move(context->dueMonitorProcesses);
    std::vector<uint64_t> tasks = std::move(context->dueMonitorTasks);
    processes.clear();
    tasks.clear();
    // `changed` are the arguments that read a word which differs.
    auto take = [&](MonitorWaiter &waiter, bool changed, auto *process,
                    std::vector<uint64_t> &tokens, uint64_t token) {
      SignalWaitLatch *latch = process ? process->signalLatch.get() : nullptr;
      if (waiter.subscribed && latch && latch->dueArguments) {
        addDueArguments(context, planes, waiter, *latch->dueArguments);
        changed = waiter.dueArguments.any();
        // What changed back is no reason to look again.
        if (!changed)
          latch->dueArguments->clear();
      }
      if (newStep)
        waiter.dueArguments.merge(waiter.stepArguments);
      if (!process || !waiter.dueArguments.any())
        return;
      // One display per time step (21.2.3): after a monitor ran in this slot's
      // Postponed region, the slot is done for it.
      if (process->signalTriggered ||
          waiter.sampledAt == context->schedulerTime) {
        waiter.dueArguments.clear();
        if (changed)
          context->slotWatches.pending |= kMonitorPendingDue;
        return;
      }
      waiter.sampledAt = context->schedulerTime;
      for (uint32_t index = 0; index != waiter.samples.size(); ++index) {
        auto &sample = waiter.samples[index];
        sample.reads.clear();
        sample.ready = false;
        if (sample.selector && !waiter.dueArguments.test(index)) {
          sample.ready = true;
          if (waiter.subscribed)
            keepIndexReads(*process, index, sample);
        }
      }
      tokens.push_back(token);
      if (latch && latch->dueArguments)
        latch->dueArguments->clear();
      refreshWords(context, planes, waiter);
    };
    for (MonitorWaiter &waiter : context->monitorWaiters) {
      waiter.dueArguments.clear();
      if (!waiter.waiting || suspended(context, waiter))
        continue;
      bool changed = false;
      if (!waiter.subscribed) {
        changed = findDifferentArguments(context, planes, waiter,
                                         &waiter.dueArguments);
        if (!changed && !(newStep && waiter.stepArguments.any()))
          continue;
      }
      const uint64_t token =
          waiter.logical & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;
      if (token != waiter.logical)
        take(waiter, changed, findLiveScheduledProcess(context, token),
             processes, token);
      else
        take(waiter, changed, findDesignTask(context, token), tasks, token);
    }
    if (processes.empty() && tasks.empty()) {
      context->dueMonitorProcesses = std::move(processes);
      context->dueMonitorTasks = std::move(tasks);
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
        (processes.empty() ||
         talos_rt_evaluate_postponed_processes_unlocked(context, processes)) &&
        (tasks.empty() ||
         talos_rt_evaluate_postponed_design_tasks_unlocked(context, tasks));
    context->activeHomeRegion = homeRegion;
    context->activeExecRegion = execRegion;
    if (!evaluated)
      return false;
    for (uint64_t token : processes) {
      const ScheduledProcess *process =
          findLiveScheduledProcess(context, token);
      triggered |= process && process->signalTriggered;
    }
    for (uint64_t token : tasks) {
      const ScheduledDesignTask *task = findDesignTask(context, token);
      triggered |= task && task->signalTriggered;
    }
    context->dueMonitorProcesses = std::move(processes);
    context->dueMonitorTasks = std::move(tasks);
    return context->schedulerStatus == TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return false;
}
