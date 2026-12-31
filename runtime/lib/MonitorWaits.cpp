//===- MonitorWaits.cpp - What the $monitor and $fmonitor tasks wait for --===//
//
// IEEE 1800-2023 4.4.2.9, 21.2.3, 21.3.2: at the end of a time step in which
// something that its arguments read has changed, a monitor evaluates all of
// them once, and displays them if a value differs from the last line. The
// runtime only finds out that the monitor is due. The process of the monitor
// evaluates, compares and displays.
//
// The runtime keeps the words of the design state that the arguments read
// (MonitorWord). The monitor is due when one of them differs from what it was
// at the last evaluation, so a signal that changed and changed back is no
// change. A monitor that reads only a few static signals subscribes to nothing.
// The generated clock loop makes these comparisons itself
// (talos_rt_slot_watches_v1) and calls the runtime for a difference. Any other
// monitor subscribes to what it reads, and a change tells that the words need a
// look, or that an object or event, whose earlier state is not kept, has
// changed (SignalWaitLatch::monitorChange).
//
// The rest depends on the evaluation, which reports it
// (talos_rt_v1_monitor_read): the signal that a virtual interface selects, the
// nets whose strength is shown, which can change alone (21.2.1.4), sampled
// values, which follow a variable a step later (16.5.1), values that may differ
// in each time step, such as `x + $time`, the random states of processes, which
// each time step compares (18.13.4), and the samples of clocking events, whose
// samplers tell of a new value (14.13, 16.9.3).
//
//===----------------------------------------------------------------------===//

#include "MonitorWaits.h"

#include "ComputedWaits.h"
#include "DesignBytecodeNets.h"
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

// The planes that hold the current value of the drivers of the nets that the
// arguments of `waiter` show with their strength. Without a clock loop
// generated code gives the runtime only the resolved values of nets.
StatePlanes strengthPlanes(talos_rt_context *context,
                           const MonitorWaiter &waiter) {
  if ((waiter.logical & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) &&
      !directStateReadPlanUnlocked(context) && context->nativeStateValue &&
      context->nativeStateBitCount == context->execution->state_bit_count)
    return {context->nativeStateValue, context->nativeStateUnknown};
  return currentPlanes(context);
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
                 const std::vector<MonitorWord> &words) {
  return std::any_of(words.begin(), words.end(), [&](const MonitorWord &word) {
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

// Takes the current words as those of the last evaluation, also in the
// comparisons of the generated loop.
void refreshWordList(talos_rt_context *context, const StatePlanes &planes,
                     std::vector<MonitorWord> &words, bool compared,
                     size_t &next) {
  for (MonitorWord &word : words) {
    const StateWord current = readStateWord(context, planes, word.word);
    word.value = current.value;
    word.unknown = current.unknown;
    if (!compared)
      continue;
    context->slotWatchEntries[next++].expected = current.value & word.mask;
    if (context->slotWatchPlanes == 2)
      context->slotWatchEntries[next++].expected = current.unknown & word.mask;
  }
}

// The random state of the thread `logical`. A process that no handle names any
// more has none (IEEE 1800-2023 18.13.4, 35.5.1.5).
talos_rt_random_state_v1 readRandomState(talos_rt_context *context,
                                         uint64_t logical) {
  const talos_rt_random_state_v1 *state =
      talos_rt_process_random_state_unlocked(
          context, talos_rt_dpi_host_thread(context, logical));
  return state ? *state : talos_rt_random_state_v1{};
}

bool randomStatesDiffer(talos_rt_context *context,
                        const MonitorWaiter &waiter) {
  return std::any_of(waiter.randomStates.begin(), waiter.randomStates.end(),
                     [&](const MonitorRandomState &random) {
                       const auto now =
                           readRandomState(context, random.logical);
                       return now.state != random.state.state ||
                              now.increment != random.state.increment;
                     });
}

void refreshWords(talos_rt_context *context, const StatePlanes &planes,
                  MonitorWaiter &waiter) {
  size_t next = waiter.firstEntry;
  if (!waiter.delayedWords.empty())
    refreshWordList(context, planes, waiter.delayedWords, waiter.compared,
                    next);
  if (!waiter.words.empty())
    refreshWordList(context, planes, waiter.words,
                    waiter.compared && !waiter.subscribed, next);
  if (!waiter.sampledWords.empty())
    refreshWordList(context, planes, waiter.sampledWords, false, next);
  if (!waiter.strengthWords.empty())
    refreshWordList(context, strengthPlanes(context, waiter),
                    waiter.strengthWords, waiter.compared, next);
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
    if (waiter.readsTime || waiter.comparesStrengths ||
        !waiter.randomStates.empty())
      slot.pending |= kMonitorPendingStep;
    const SignalWaitLatch *latch =
        waiter.subscribed ? latchOf(context, waiter.logical) : nullptr;
    if (waiter.dueNow || waiter.dueAfter != UINT64_MAX ||
        (latch && latch->monitorChange > MonitorChange::None))
      slot.pending |= kMonitorPendingDue;
    if (!planes.value) {
      if (!waiter.strengthWords.empty() || !waiter.delayedWords.empty() ||
          (!waiter.subscribed && !waiter.words.empty()))
        slot.pending |= kMonitorPendingRead;
      continue;
    }
    waiter.compared = true;
    waiter.firstEntry = entries.size();
    auto compare = [&](const std::vector<MonitorWord> &words,
                       const StatePlanes &planes) {
      for (const MonitorWord &word : words) {
        const uint64_t offset = word.word * 8;
        entries.push_back(
            {planes.value + offset, word.mask, word.value & word.mask});
        // A plane that holds two states has no unknown bits to compare.
        if (context->slotWatchPlanes == 2)
          entries.push_back(
              {(planes.unknown ? planes.unknown : planes.value) + offset,
               planes.unknown ? word.mask : 0, word.unknown & word.mask});
      }
    };
    compare(waiter.delayedWords, planes);
    if (!waiter.subscribed)
      compare(waiter.words, planes);
    if (!waiter.strengthWords.empty())
      compare(waiter.strengthWords, strengthPlanes(context, waiter));
  }
  slot.count = static_cast<uint32_t>(entries.size());
  slot.entries = entries.data();
}

bool isMonitor(const talos_rt_context *context, uint64_t logical) {
  return context->monitorLogicalProcessToken == logical ||
         (!context->fileMonitors.empty() &&
          context->fileMonitors.count(logical) != 0);
}

// The bits of the state that `handle` and `bits` name, as one mask for each
// word. Calls `take` with them. Returns false if they are no signal of the
// design state.
template <typename Take>
bool forEachWord(talos_rt_context *context, uint64_t handle, uint64_t bits,
                 Take take) {
  talos_rt_stable_handle_v1 decoded;
  if (!talos_rt_stable_handle_decode(handle, &decoded) || decoded.offset < 0 ||
      decoded.kind == TALOS_RT_STABLE_HANDLE_AUTOMATIC)
    return false;
  uint64_t begin = static_cast<uint64_t>(decoded.offset);
  if (decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC) {
    const NativeStaticState *state = findNativeStaticState(context, decoded.id);
    if (!state)
      return false;
    begin += state->bitOffset;
  }
  const uint64_t stateBits = context->execution->state_bit_count;
  if (bits == 0 || begin >= stateBits || bits > stateBits - begin)
    return false;
  const uint64_t end = begin + bits;
  for (uint64_t word = begin / 64; word * 64 < end; ++word) {
    const uint64_t low = std::max(begin, word * 64) - word * 64;
    const uint64_t high = std::min(end - word * 64, uint64_t{64});
    const uint64_t mask =
        (high == 64 ? ~uint64_t{0} : (uint64_t{1} << high) - 1) &
        (~uint64_t{0} << low);
    take(word, mask);
  }
  return true;
}

// Makes one word of those with the same place.
void mergeWords(std::vector<MonitorWord> &words) {
  std::sort(words.begin(), words.end(),
            [](const MonitorWord &lhs, const MonitorWord &rhs) {
              return lhs.word < rhs.word;
            });
  size_t count = 0;
  for (const MonitorWord &word : words)
    if (count != 0 && words[count - 1].word == word.word)
      words[count - 1].mask |= word.mask;
    else
      words[count++] = word;
  words.resize(count);
}

// The strengths of the net bits that the arguments of `waiter` show, from the
// state that its process reads.
std::vector<uint16_t> readStrengths(talos_rt_context *context,
                                    const MonitorWaiter &waiter) {
  const bool native = waiter.logical & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;
  std::vector<uint16_t> strengths;
  for (uint64_t bit : waiter.strengthBits)
    if (talos_rt_status status = talos_rt_design_net_strength(
            context, bit, &strengths.emplace_back(), native);
        status != TALOS_RT_OK) {
      context->schedulerStatus = status;
      break;
    }
  return strengths;
}

// Collects the bits of the net that `read` names, and the words that decide
// their strengths: those of the net and of its drivers. What switches pass on
// depends on more, so the strengths behind them are compared in each time step.
// A force, which adds a drive, makes the monitor due (setForceBits), and so
// does a strength that arrives after the delay of its net.
talos_rt_status collectStrength(talos_rt_context *context,
                                MonitorWaiter &waiter,
                                const MonitorRead &read) {
  std::vector<uint64_t> &bits = waiter.strengthBits;
  const size_t first = bits.size();
  if (!forEachWord(context, read.handle, read.width,
                   [&](uint64_t word, uint64_t mask) {
                     waiter.strengthWords.push_back({word, mask, 0, 0});
                     for (; mask; mask &= mask - 1)
                       bits.push_back(word * 64 + __builtin_ctzll(mask));
                   }))
    return TALOS_RT_INVALID_HANDLE;
  std::vector<talos_rt_net_driver_bit> drivers;
  std::vector<talos_rt_net_switch> switches;
  for (size_t index = first; index != bits.size(); ++index) {
    if (talos_rt_status status =
            talos_rt_design_net_drivers(context, bits[index], drivers);
        status != TALOS_RT_OK) {
      bits.resize(first);
      return status;
    }
    if (talos_rt_status status =
            talos_rt_design_net_switches(context, bits[index], switches);
        status != TALOS_RT_OK) {
      bits.resize(first);
      return status;
    }
    waiter.comparesStrengths |= !switches.empty();
    for (const talos_rt_net_driver_bit &driver : drivers)
      waiter.strengthWords.push_back({driver.readOffset / 64,
                                      uint64_t{1} << (driver.readOffset % 64),
                                      0, 0});
  }
  return TALOS_RT_OK;
}

// Collects what the arguments of the wait read, as its first observer and the
// reports of the evaluation name it. The second observer names every signal
// that a virtual interface may select, for the subscriptions. Leaves `waiter`
// subscribed unless all of it is static signals (as MonitorWatchAnalysis has it
// at compile time).
void collectWords(talos_rt_context *context, MonitorWaiter &waiter) {
  waiter.words.clear();
  waiter.sampledWords.clear();
  waiter.delayedWords.clear();
  waiter.strengthWords.clear();
  waiter.strengthBits.clear();
  waiter.randomStates.clear();
  waiter.readsTime = waiter.comparesStrengths = waiter.hasSampledObject = false;
  bool known = true;
  auto collectInto = [&](std::vector<MonitorWord> &target, uint64_t handle,
                         uint64_t width) {
    known &=
        forEachWord(context, handle, width, [&](uint64_t word, uint64_t mask) {
          target.push_back({word, mask, 0, 0});
        });
  };
  if (!waiter.observers.empty()) {
    const talos_rt_computed_observer_v1 &observer = waiter.observers.front();
    for (uint32_t offset = 0; offset != observer.dependency_count; ++offset) {
      const talos_rt_computed_dependency_v1 &dependency =
          waiter.dependencies[observer.dependency_begin + offset];
      if (dependency.kind == TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL)
        collectInto(waiter.words, dependency.stable_id, dependency.width);
    }
  }
  for (const MonitorRead &read : waiter.reads) {
    if (read.kind == TALOS_RT_MONITOR_READ_SIGNAL)
      collectInto(waiter.words, read.handle, read.width);
    else if (read.kind == TALOS_RT_MONITOR_READ_SAMPLED) {
      if (read.width != 0) {
        collectInto(waiter.words, read.handle, read.width);
        collectInto(waiter.sampledWords, read.handle, read.width);
      } else if (read.handle == 0) {
        waiter.hasSampledObject = true;
      }
    } else if (read.kind == TALOS_RT_MONITOR_READ_DELAYED)
      collectInto(waiter.delayedWords, read.handle, read.width);
    else if (read.kind == TALOS_RT_MONITOR_READ_STRENGTH)
      if (talos_rt_status status = collectStrength(context, waiter, read);
          status != TALOS_RT_OK)
        context->schedulerStatus = status;
    if (read.kind == TALOS_RT_MONITOR_READ_RANDOM)
      waiter.randomStates.push_back({read.handle, {}});
    waiter.readsTime |= read.kind == TALOS_RT_MONITOR_READ_TIME;
  }
  mergeWords(waiter.words);
  mergeWords(waiter.sampledWords);
  mergeWords(waiter.delayedWords);
  mergeWords(waiter.strengthWords);
  waiter.comparesWords = known;
  // A single $fmonitor site can run repeatedly. Count the other active
  // waits too. Without a clock loop, allow a pair of words, enough
  // for a net and its index or for a scalar that crosses a word boundary.
  size_t limit =
      context->nativeSchedulePlan ? TALOS_RT_MAX_MONITOR_WATCH_WORDS : 2;
  for (const MonitorWaiter &other : context->monitorWaiters)
    if (&other != &waiter && !other.subscribed &&
        isMonitor(context, other.logical))
      limit -= std::min(limit, other.words.size());
  waiter.subscribed =
      !known || waiter.words.size() > limit ||
      std::any_of(waiter.dependencies.begin(), waiter.dependencies.end(),
                  [](const talos_rt_computed_dependency_v1 &dependency) {
                    return dependency.kind !=
                           TALOS_RT_OBSERVER_DEPENDENCY_SIGNAL;
                  });
}

// Whether the last tick changed the sample of `age` in `history`. A place
// without a sample holds the default value.
bool samplesDiffer(const SampledHistoryState &history, uint64_t age) {
  // The ring no longer has the sample that the tick replaced.
  if (age + 1 >= history.depth)
    return true;
  const size_t current =
      (history.next + 2 * history.depth - 1 - age) % history.depth;
  const size_t before = (current + history.depth - 1) % history.depth;
  auto differ = [&](const std::vector<uint8_t> &plane) {
    const size_t bytes = plane.size() / history.depth;
    return !plane.empty() &&
           std::memcmp(plane.data() + current * bytes,
                       plane.data() + before * bytes, bytes) != 0;
  };
  return differ(history.value) || differ(history.unknown);
}

// Whether a sampled value may already differ from its Preponed snapshot on
// initial registration, $monitoron, or a changed read set (16.5.1).
bool initialSampledFollows(talos_rt_context *context, const StatePlanes &planes,
                           const MonitorWaiter &waiter) {
  bool follow = false, hasDynamicSite = false;
  for (const MonitorRead &read : waiter.reads) {
    if (read.kind == TALOS_RT_MONITOR_READ_PAST) {
      auto found = context->clockedSampleHistories.find(read.handle);
      follow |= found != context->clockedSampleHistories.end() &&
                found->second.updateTime == context->schedulerTime &&
                samplesDiffer(found->second, read.width);
      continue;
    }
    if (read.kind != TALOS_RT_MONITOR_READ_SAMPLED &&
        read.kind != TALOS_RT_MONITOR_READ_DELAYED)
      continue;
    if (read.width == 0) {
      if (read.handle != 0) {
        hasDynamicSite = true;
        auto found = context->clockedSampleHistories.find(read.handle);
        if (found != context->clockedSampleHistories.end()) {
          const SampledHistoryState &h = found->second;
          // Only updates after the two seeds report a live operand
          // change. Equal results still owe the next step (16.5.1, 21.2.3).
          follow |= h.count > h.depth && h.updateTime == context->schedulerTime;
        }
      }
      continue;
    }
    forEachWord(
        context, read.handle, read.width, [&](uint64_t word, uint64_t mask) {
          const unsigned low = __builtin_ctzll(mask);
          const unsigned width = 64 - __builtin_clzll(mask) - low;
          StateWord sampled;
          if (talos_rt_status status = talos_rt_v1_sampled_read(
                  context,
                  talos_rt_canonical_state_handle_unlocked(
                      context, word * 64 + low, width),
                  width, reinterpret_cast<uint8_t *>(&sampled.value),
                  reinterpret_cast<uint8_t *>(&sampled.unknown));
              status != TALOS_RT_OK)
            context->schedulerStatus = status;
          const StateWord current = readStateWord(context, planes, word);
          if (width == 64 && low == 0 && context->sampledCapturePlan) {
            for (const auto &slot :
                 context->sampledCapturePlan->containerSlots) {
              if (!slot.snapshotObject ||
                  talos_rt_managed_word_from_object(slot.snapshotObject) !=
                      sampled.value)
                continue;
              talos_rt_managed_word_v1 root = talos_rt_v1_gc_candidate_root(
                  context, current.value, TALOS_RT_MANAGED_ROOT_KIND_CONTAINER);
              talos_rt_object_v1 *live =
                  root ? talos_rt_object_from_managed_word(root) : nullptr;
              uint64_t epoch = 0;
              bool hasNested = false, isEmpty = false;
              if (!live ||
                  talos_rt_managed_object_identity(live) != slot.liveIdentity ||
                  !talos_rt_container_snapshot_info(live, epoch, hasNested,
                                                    isEmpty) ||
                  epoch != slot.liveEpoch || (hasNested && !isEmpty))
                follow = true;
              return;
            }
          }
          follow |= (((current.value & mask) >> low) ^ sampled.value) != 0 ||
                    (((current.unknown & mask) >> low) ^ sampled.unknown) != 0;
        });
  }
  return follow || (waiter.hasSampledObject && waiter.sampledWords.empty() &&
                    !hasDynamicSite);
}

// Whether `waiter` holds the observers and dependencies of `wait`. Fixed
// record-size comparisons inline instead of calling libc memcmp.
template <typename Record>
bool matches(const std::vector<Record> &kept, const Record *records,
             uint32_t count) {
  if (kept.size() != count)
    return false;
  for (uint32_t i = 0; i != count; ++i)
    if (std::memcmp(&kept[i], &records[i], sizeof(Record)) != 0)
      return false;
  return true;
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

// Wakes the monitor `logical`, which evaluates its arguments.
void wakeMonitor(talos_rt_context *context, uint64_t logical) {
  auto wake = [&](auto *process, talos_rt_computed_wait_record_v1 *wait) {
    if (!wait || process->signalTriggered)
      return;
    resumeFromWait(context, *process, *wait);
    wakeWaiter(context, *process);
  };
  if (logical & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) {
    ScheduledProcess *process = findLiveScheduledProcess(
        context, logical & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG);
    wake(process, process ? computedWait(*process) : nullptr);
  } else {
    ScheduledDesignTask *task = findDesignTask(context, logical);
    wake(task, task ? currentComputedWait(*task) : nullptr);
  }
}

} // namespace

// Finds the record of a monitor. The monitors that wake together wait again in
// the order of the records, so the search goes on from the last one found.
MonitorWaiter *talos_rt_monitor_waiter_unlocked(talos_rt_context *context,
                                                uint64_t logical) {
  auto &waiters = context->monitorWaiters;
  const size_t count = waiters.size();
  if (count == 1)
    return waiters[0].logical == logical ? &waiters[0] : nullptr;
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

extern "C" uint32_t talos_rt_v1_monitor_changed(talos_rt_context *context) {
  if (!context)
    return 0;
  ContextMutexLock lock(context);
  const MonitorWaiter *waiter = talos_rt_monitor_waiter_unlocked(
      context, context->activeLogicalProcessToken);
  return waiter && waiter->changed;
}

extern "C" uint64_t *talos_rt_v1_monitor_values(talos_rt_context *context,
                                                uint64_t words) {
  if (!context)
    return nullptr;
  ContextMutexLock lock(context);
  const uint64_t logical = context->activeLogicalProcessToken;
  TALOS_RT_TRY {
    MonitorWaiter *waiter = talos_rt_monitor_waiter_unlocked(context, logical);
    if (!waiter) {
      // The first evaluation precedes the first wait (21.2.3).
      waiter = &context->monitorWaiters.emplace_back();
      waiter->logical = logical;
      ++context->runningMonitors;
    }
    if (words > waiter->values.max_size())
      talos_rt_out_of_memory();
    if (words > waiter->values.size())
      waiter->values.resize(words);
    return waiter->values.data();
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    return nullptr;
  }
}

extern "C" uint32_t talos_rt_v1_monitor_same(uint64_t *values, uint64_t offset,
                                             const void *plane,
                                             uint32_t width) {
  if (!values || !plane)
    return 0;
  auto *saved = reinterpret_cast<uint8_t *>(values + offset);
  const auto *source = static_cast<const uint8_t *>(plane);
  // Native planes may end in a partial byte. Its padding is not a value.
  const uint32_t bytes = width / 8;
  bool same = std::memcmp(saved, source, bytes) == 0;
  if (!same)
    std::memcpy(saved, source, bytes);
  if (unsigned tail = width % 8) {
    uint8_t last = source[bytes] & ((1u << tail) - 1);
    if (saved[bytes] != last) {
      saved[bytes] = last;
      same = false;
    }
  }
  return same;
}

extern "C" void talos_rt_v1_monitor_read(talos_rt_context *context,
                                         uint32_t kind, uint64_t handle,
                                         uint64_t width) {
  if (!context || (kind != TALOS_RT_MONITOR_READ_TIME && handle == UINT64_MAX))
    return;
  ContextMutexLock lock(context);
  const uint64_t logical = context->activeLogicalProcessToken;
  if (!isMonitor(context, logical))
    return;
  auto &reads = context->monitorReads;
  const bool fresh = std::exchange(context->monitorReader, logical) != logical;
  if (fresh)
    reads.clear();
  const MonitorRead read{kind, handle, width};
  if (!fresh && std::find(reads.begin(), reads.end(), read) != reads.end())
    return;
  TALOS_RT_TRY { reads.push_back(read); }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
}

MonitorWaitKind talos_rt_begin_monitor_wait_unlocked(
    talos_rt_context *context, talos_rt_computed_wait_record_v1 &wait,
    uint64_t logical, const ComputedWaitExtraReads &extras) {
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
    const bool initial = !std::exchange(waiter->changed, false);
    waiter->dueNow = false;
    if (std::exchange(context->monitorReader, UINT64_MAX) != logical)
      context->monitorReads.clear();
    const StatePlanes planes = currentPlanes(context);
    const bool same =
        waiter->reads == context->monitorReads &&
        matches(waiter->observers, observers, wait.observer_count) &&
        matches(waiter->dependencies, dependencies, wait.dependency_count);
    if (!same) {
      waiter->reads.swap(context->monitorReads);
      waiter->observers.assign(observers, observers + wait.observer_count);
      waiter->dependencies.assign(dependencies,
                                  dependencies + wait.dependency_count);
      collectWords(context, *waiter);
      waiter->compared = false;
    }
    context->monitorReads.clear();
    // What the evaluation itself wrote is no change.
    refreshWords(context, planes, *waiter);
    for (MonitorRandomState &random : waiter->randomStates)
      random.state = readRandomState(context, random.logical);
    if (!waiter->strengthBits.empty())
      waiter->strengths = readStrengths(context, *waiter);
    else if (!same)
      waiter->strengths.clear();
    if (waiter->subscribed)
      if (SignalWaitLatch *latch = latchOf(context, logical))
        latch->monitorChange = MonitorChange::None;
    // Preserve an evaluation already owed for the next step from a change in
    // this step; clear any earlier dueAfter now satisfied by this evaluation.
    if (waiter->dueAfter != context->schedulerTime)
      waiter->dueAfter = UINT64_MAX;
    // The state of an event ends with its time step (15.5.3), and sampled
    // values may already differ from Preponed on initial registration or a
    // changed read set (16.5.1).
    if ((waiter->subscribed && readsTriggeredEvent(context, wait, extras)) ||
        ((initial || !same) && !waiter->reads.empty() &&
         initialSampledFollows(context, planes, *waiter)))
      waiter->dueAfter = context->schedulerTime;
    if (waiter->dueAfter != UINT64_MAX)
      context->slotWatches.pending |= kMonitorPendingDue;
    if (!same)
      updateSlotWatches(context);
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

void talos_rt_notify_clocked_sample_monitors_unlocked(
    talos_rt_context *context, uint64_t siteID,
    const SampledHistoryState &history) {
  for (MonitorWaiter &waiter : context->monitorWaiters) {
    if (!waiter.waiting)
      continue;
    bool now = false, next = false;
    for (const MonitorRead &read : waiter.reads) {
      if (read.handle != siteID)
        continue;
      if (read.kind == TALOS_RT_MONITOR_READ_SAMPLED && read.width == 0) {
        // A change of a sampled variable makes both this step and the next time
        // step due (16.5.1, 21.2.3). Its sampler first fills the ring.
        const bool changed = history.count > history.depth;
        now |= changed;
        next |= changed;
      } else if (read.kind == TALOS_RT_MONITOR_READ_CLOCKED ||
                 read.kind == TALOS_RT_MONITOR_READ_PAST) {
        // The last sample of a clocking event shows at once (14.13), a past
        // one in the next time step (16.9.3).
        const bool differs = samplesDiffer(history, read.width);
        now |= differs && read.kind == TALOS_RT_MONITOR_READ_CLOCKED;
        next |= differs && read.kind == TALOS_RT_MONITOR_READ_PAST;
      }
    }
    if (next) {
      // An evaluation that is already owed for this step still runs in it.
      now |= waiter.dueAfter != UINT64_MAX &&
             waiter.dueAfter != context->schedulerTime;
      waiter.dueAfter = context->schedulerTime;
    }
    waiter.dueNow |= now;
    if (now || next)
      context->slotWatches.pending |= kMonitorPendingDue;
  }
}

bool anyWatchDiffers(talos_rt_context *context, const StatePlanes &planes) {
  if (context->slotWatches.pending & kMonitorPendingRead)
    return std::any_of(
        context->monitorWaiters.begin(), context->monitorWaiters.end(),
        [&](const MonitorWaiter &waiter) {
          return !suspended(context, waiter) &&
                 (wordsDiffer(context, planes, waiter.words) ||
                  wordsDiffer(context, planes, waiter.delayedWords) ||
                  (!waiter.strengthWords.empty() &&
                   wordsDiffer(context, strengthPlanes(context, waiter),
                               waiter.strengthWords)));
        });
  for (const talos_rt_slot_watch_v1 &entry : context->slotWatchEntries) {
    uint64_t word;
    std::memcpy(&word, entry.address, sizeof(word));
    if (((word ^ entry.expected) & entry.mask) != 0)
      return true;
  }
  return false;
}

bool talos_rt_monitor_due_unlocked(talos_rt_context *context) {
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
    return anyWatchDiffers(context, {});
  if (context->slotWatchEntries.empty())
    return false;
  if (context->slotWatchPlane != currentPlanes(context).value)
    return true;
  return anyWatchDiffers(context, {});
}

bool talos_rt_evaluate_postponed_observers_unlocked(talos_rt_context *context,
                                                    bool &triggered) {
  triggered = false;
  if (!context)
    return false;
  TALOS_RT_TRY {
    if (context->runningMonitors)
      dropEndedMonitors(context);
    if (context->monitorWaiters.empty()) {
      if ((context->postponedSlotHooks & kMonitorSlotHook) != 0) {
        context->postponedSlotHooks &= ~kMonitorSlotHook;
        context->postponedHooksDisarmed = true;
      }
      return true;
    }
    const StatePlanes planes = currentPlanes(context);
    if ((context->slotWatches.pending & kMonitorPendingRead) ||
        context->slotWatchPlane != planes.value)
      updateSlotWatches(context);
    // Among others a force or a net delay, which can change a strength alone.
    const bool noted = (context->slotWatches.pending & kMonitorPendingDue) != 0;
    const bool newStep = context->monitorStep != context->schedulerTime;
    if (!noted &&
        !((context->slotWatches.pending & kMonitorPendingStep) && newStep) &&
        !anyWatchDiffers(context, planes))
      return true;
    context->slotWatches.pending &= ~kMonitorPendingDue;
    context->monitorStep = context->schedulerTime;
    for (MonitorWaiter &waiter : context->monitorWaiters) {
      if (!waiter.waiting || suspended(context, waiter))
        continue;
      const bool evaluated = waiter.evaluatedAt == context->schedulerTime;
      if (evaluated && waiter.dueAfter == context->schedulerTime) {
        context->slotWatches.pending |= kMonitorPendingDue;
        continue;
      }
      SignalWaitLatch *latch =
          waiter.subscribed ? latchOf(context, waiter.logical) : nullptr;
      const MonitorChange change =
          latch ? latch->monitorChange : MonitorChange::None;
      bool changed = waiter.dueNow || change == MonitorChange::Object;
      bool sampledChanged =
          change == MonitorChange::Object && waiter.hasSampledObject;
      if (!sampledChanged && !waiter.sampledWords.empty() &&
          (!waiter.subscribed || change > MonitorChange::None) &&
          wordsDiffer(context, planes, waiter.sampledWords)) {
        changed = true;
        sampledChanged = true;
      }
      if (!changed && (!waiter.subscribed || change == MonitorChange::Signal)) {
        changed =
            !waiter.comparesWords || wordsDiffer(context, planes, waiter.words);
        if (!changed && latch)
          latch->monitorChange = MonitorChange::None;
      }
      if (!changed && !waiter.strengthBits.empty() &&
          (noted || waiter.comparesStrengths ||
           wordsDiffer(context, strengthPlanes(context, waiter),
                       waiter.strengthWords))) {
        changed = readStrengths(context, waiter) != waiter.strengths;
        if (!changed)
          refreshWords(context, planes, waiter);
      }
      changed |= !changed && randomStatesDiffer(context, waiter);
      // A delayed value changes in the next time step only (16.9.3). An
      // evaluation already owed for this step still runs now.
      if (wordsDiffer(context, planes, waiter.delayedWords)) {
        size_t next = waiter.firstEntry;
        refreshWordList(context, planes, waiter.delayedWords, waiter.compared,
                        next);
        changed |= waiter.dueAfter != UINT64_MAX &&
                   waiter.dueAfter != context->schedulerTime;
        waiter.dueAfter = context->schedulerTime;
      }
      // A change of a sampled source makes both this step and the next time
      // step due (16.5.1, 21.2.3). Because `changed` is true, an evaluation
      // already owed for this step still runs now.
      if (sampledChanged)
        waiter.dueAfter = context->schedulerTime;
      // One display per time step (21.2.3). What an evaluation in this step
      // changes is for the next one.
      if ((evaluated && changed) || waiter.dueAfter == context->schedulerTime)
        context->slotWatches.pending |= kMonitorPendingDue;
      if (evaluated)
        continue;
      const bool followUp = waiter.dueAfter != UINT64_MAX &&
                            waiter.dueAfter != context->schedulerTime;
      if (!changed && !followUp && !(newStep && waiter.readsTime))
        continue;
      if (followUp)
        waiter.dueAfter = UINT64_MAX;
      waiter.dueNow = false;
      waiter.evaluatedAt = context->schedulerTime;
      waiter.changed = true;
      wakeMonitor(context, waiter.logical);
      triggered = true;
    }
    return context->schedulerStatus == TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  return false;
}
