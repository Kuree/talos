//===- WakeupCheck.cpp - Every wait has one deliverer, and it delivers ----===//
//
// A process that waits for a signal is woken either by generated fanout or by
// a runtime subscription, never by both and never by neither. Under
// --debug-check-wakeups the runtime verifies this at the end of every time
// slot that it drains, and compares the watched value with the one the process
// went to sleep on: a waiter that still sleeps although the value changed
// (IEEE 1800-2023 9.4.2) lost its wake-up. The simulation then stops with an
// error.
//
// The wake of a process that generated code serves has one record, its ready
// bit. That each such wake has only this record, that the scheduler knows of it
// and that it belongs to a process that waits there is verified before each
// step of the scheduler.
//
// The runtime also has to see each clocking event that `##0` or a drive may ask
// for later in the time slot, although no process waits for it.
//
// What it cannot judge:
// - of a wait with an iff condition, or one that counts clock occurrences, it
//   verifies the deliverer only, as no value tells whether the event occurred;
// - a wait for an expression that an evaluator computes, and a wait for a named
//   event with a condition or an order, are not checked;
// - a lost wake-up between two processes merged into one generated body;
// - a process that generated code runs although nothing woke it: one whose
//   ready bit is never cleared runs forever and the time slot does not end;
// - a change of bits that a process watches but does not read, as in
//   `assign d = 0 ? a : b`: generated code runs it for the others only, and the
//   plan says which these are;
// - a change back to the old value within a slot, and between 0 and the sign
//   bit alone of 32 or 64 bits, which can be the two zeros of a real.
//
// Generated code reruns a process of its plan without the runtime; in this mode
// each generated body reports the process it leaves asleep.
//
//===----------------------------------------------------------------------===//

#include "WakeupCheck.h"
#include "ProcessObservers.h"
#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "ProcessSignals.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <utility>

using talos::process::currentWait;
using talos::process::kPlainSignalWaitFlags;
using talos::process::waitEntries;

namespace {

using WatchedBit = WakeupCheck::Bit;

/// Whether a wait is a plain change or edge wait: no condition decides the
/// wake-up, and an update of the process itself wakes it like any other.
bool comparable(const talos_rt_wait_record_v1 *wait) {
  return wait && (wait->flags & ~kPlainSignalWaitFlags) == 0;
}

/// Read one bit of a signal. While generated code keeps state planes apart from
/// the runtime's, they hold the current value of each root that no runtime
/// write has left dirty. Nothing is copied here, as the check must not change
/// what it checks.
bool readBit(const talos_rt_context *context, uint64_t handle, uint64_t index,
             WatchedBit &bit) {
  if (!talos_rt_read_signal_bit_unlocked(context, handle, index, bit.first,
                                         bit.second))
    return false;
  const auto *plan = context->nativeSchedulePlan;
  if (!plan || !plan->state_value || context->nativeScheduleDeoptimized ||
      context->stateValue.shared())
    return true;
  talos_rt_stable_handle_v1 decoded;
  if (!talos_rt_stable_handle_decode(handle, &decoded) ||
      decoded.kind == TALOS_RT_STABLE_HANDLE_AUTOMATIC)
    return true;
  uint64_t offset = static_cast<uint64_t>(decoded.offset) + index;
  if (decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC)
    offset += findNativeStaticState(context, decoded.id)->bitOffset;
  auto covers = [&](const auto &roots) {
    return std::any_of(roots.begin(), roots.end(), [&](uint32_t id) {
      const NativeStaticState *root = findNativeStaticState(context, id);
      return root && offset >= root->bitOffset &&
             offset - root->bitOffset < root->bitWidth;
    });
  };
  if (offset >= plan->state_bit_count ||
      covers(context->nativeScheduleTransientDirtyRoots) ||
      covers(context->nativeSchedulePersistentDirtyRoots))
    return true;
  bit = {byteBit(plan->state_value, offset),
         plan->state_unknown && byteBit(plan->state_unknown, offset)};
  return true;
}

/// The wait record has no type. Bits that are the word of a string of this heap
/// stand for its contents, as another string with equal contents is no change.
void normalizeValue(talos_rt_context *context, std::vector<WatchedBit> &bits) {
  uint64_t word = 0;
  for (size_t bit = 0; bit != bits.size(); ++bit)
    word |= uint64_t{bits[bit].first} << bit;
  if (word == 0 || talos_rt_validate_string(context, word) != TALOS_RT_OK)
    return;
  // One bit more than the characters have tells contents from a number.
  bits.assign(1, {true, false});
  for (uint64_t at = 0, end = talos_rt_v1_string_length(word); at != end; ++at)
    for (uint32_t bit = 0, code = talos_rt_v1_string_getc(word, at); bit != 8;
         ++bit)
      bits.push_back({(code >> bit) & 1, false});
}

/// The bits a wait entry watches; none for an entry without a packed signal.
std::vector<WatchedBit> readEntry(talos_rt_context *context,
                                  const talos_rt_wait_entry_v1 &entry) {
  std::vector<WatchedBit> bits;
  if (entry.stable_id == UINT64_MAX ||
      entry.reserved == TALOS_RT_WAIT_WIDTH_MANAGED)
    return bits;
  // An edge of a vector is an edge of its least significant bit (9.4.2).
  uint32_t width = entry.edge == TALOS_RT_WAIT_EDGE_CHANGE ? entry.reserved : 1;
  bits.resize(width);
  for (uint32_t bit = 0; bit != width; ++bit)
    if (!readBit(context, entry.stable_id, bit, bits[bit]))
      return {};
  if (entry.edge == TALOS_RT_WAIT_EDGE_CHANGE && width == 64 &&
      std::none_of(bits.begin(), bits.end(),
                   [](const WatchedBit &bit) { return bit.second; }))
    normalizeValue(context, bits);
  return bits;
}

/// The rows for the bits that the process of a wait reads, if it watches more.
const std::vector<const talos_rt_static_fanout_entry *> *
liveInputs(talos_rt_context *context, const ScheduledProcess &process) {
  WakeupCheck &state = *context->wakeupCheck;
  const auto *rows = context->nativeScheduleFanoutEntries;
  if (state.liveInputsOf != rows) {
    state.liveInputs.clear();
    for (uint64_t at = 0; at != context->nativeScheduleFanoutEntryCount; ++at)
      if (rows[at].reserved & TALOS_RT_FANOUT_LIVE_INPUTS)
        state.liveInputs[{rows[at].actor_slot, rows[at].continuation}]
            .push_back(&rows[at]);
    state.liveInputsOf = rows;
  }
  auto found = state.liveInputs.find(
      {process.aotActorSlot, process.instance->continuation});
  return found == state.liveInputs.end() ? nullptr : &found->second;
}

/// Take the bits that no row covers from `before`: their change wakes nobody.
void ignoreUnreadBits(
    const std::vector<const talos_rt_static_fanout_entry *> &rows,
    const talos_rt_wait_entry_v1 &entry, const std::vector<WatchedBit> &before,
    std::vector<WatchedBit> &after) {
  talos_rt_stable_handle_v1 decoded;
  if (!talos_rt_stable_handle_decode(entry.stable_id, &decoded) ||
      decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC)
    return;
  auto isRead = [&](uint64_t low, uint64_t width) {
    return std::any_of(rows.begin(), rows.end(), [&](const auto *row) {
      return row->static_state == decoded.id && row->low_bit < low + width &&
             low < row->low_bit + row->bit_width;
    });
  };
  uint64_t low = static_cast<uint64_t>(decoded.offset);
  if (!isRead(low, entry.reserved))
    after = before;
  // The contents of a string are no longer bits of the signal.
  if (before.size() != entry.reserved || after.size() != entry.reserved)
    return;
  for (size_t bit = 0; bit != after.size(); ++bit)
    if (!isRead(low + bit, 1))
      after[bit] = before[bit];
}

/// Whether the bits can be one of the two zeros of a real.
bool isRealZero(const std::vector<WatchedBit> &bits) {
  return (bits.size() == 32 || bits.size() == 64) && !bits.back().second &&
         std::none_of(bits.begin(), bits.end() - 1, [](const WatchedBit &bit) {
           return bit.first || bit.second;
         });
}

/// Whether going from `before` to `after` needs an event of kind `edge`,
/// whatever values came in between (9.4.2, Table 9-2).
bool impliesEvent(talos_rt_wait_edge_kind edge,
                  const std::vector<WatchedBit> &before,
                  const std::vector<WatchedBit> &after) {
  if (before.empty() || after.empty() || before == after)
    return false;
  if (edge == TALOS_RT_WAIT_EDGE_CHANGE)
    return true;
  auto level = [](WatchedBit bit) {
    return bit.second ? 1 : bit.first ? 2 : 0;
  };
  int from = level(before[0]), to = level(after[0]);
  return edge == TALOS_RT_WAIT_EDGE_POSEDGE   ? to > from
         : edge == TALOS_RT_WAIT_EDGE_NEGEDGE ? to < from
         : edge == TALOS_RT_WAIT_EDGE_BOTH    ? to != from
                                              : false;
}

/// Visit every process with the wait record it holds, if any.
template <typename Visit>
void forEachWaiter(talos_rt_context *context, Visit &&visit) {
  for (const ScheduledProcess &process : context->scheduledProcesses)
    if (process.instance)
      visit(process, kNativeLogicalProcessTag | process.token,
            currentWait(process), &process);
  for (const ScheduledDesignTask &task : context->scheduledDesignTasks)
    if (!task.terminated)
      visit(task, task.id, designTaskWait(task), nullptr);
}

} // namespace

/// What each tracked clocking event sees now.
static WakeupCheck::ClockingEvents
readClockingEvents(talos_rt_context *context) {
  WakeupCheck::ClockingEvents values;
  if (context->clockOccurrences)
    for (const auto &[key, tracker] :
         context->clockOccurrences->clockingOutputs)
      if (tracker && key.bitWidth <= UINT32_MAX)
        values[{key.stableID, key.bitWidth, key.edge}] =
            readEntry(context, {key.stableID, key.edge,
                                static_cast<uint32_t>(key.bitWidth)});
  return values;
}

WakeupCheckSilentWrite::WakeupCheckSilentWrite(talos_rt_context *context,
                                               bool silent)
    : context(silent && context->wakeupCheck ? context : nullptr) {
  if (!this->context)
    return;
  before = readSleepers();
  eventsBefore = readClockingEvents(context);
}

WakeupCheckSilentWrite::~WakeupCheckSilentWrite() {
  if (!context)
    return;
  auto &asleep = context->wakeupCheck->asleep;
  for (auto &[logical, values] : readSleepers()) {
    auto old = before.find(logical);
    auto noted = asleep.find(logical);
    if (old == before.end() || noted == asleep.end() ||
        old->second.size() != values.size() ||
        noted->second.size() != values.size())
      continue;
    // A change that was lost before this write stays one.
    for (size_t index = 0; index != values.size(); ++index)
      if (noted->second[index] == old->second[index])
        noted->second[index] = values[index];
  }
  auto &events = context->wakeupCheck->clockingEvents;
  for (auto &[key, now] : readClockingEvents(context))
    if (auto noted = events.find(key), old = eventsBefore.find(key);
        noted != events.end() && old != eventsBefore.end() &&
        noted->second == old->second)
      noted->second = std::move(now);
}

std::unordered_map<uint64_t, std::vector<std::vector<WakeupCheck::Bit>>>
WakeupCheckSilentWrite::readSleepers() const {
  std::unordered_map<uint64_t, std::vector<std::vector<WakeupCheck::Bit>>> all;
  forEachWaiter(context, [&](const auto &, uint64_t logical,
                             const talos_rt_wait_record_v1 *wait,
                             const ScheduledProcess *) {
    if (!wait || !context->wakeupCheck->asleep.count(logical))
      return;
    auto &values = all[logical];
    for (uint32_t index = 0; index != wait->count; ++index)
      values.push_back(readEntry(context, waitEntries(wait)[index]));
  });
  return all;
}

void talos_rt_note_sleep_unlocked(talos_rt_context *context, uint64_t logical,
                                  uint32_t suspendKind,
                                  const talos_rt_wait_record_v1 *wait) {
  auto &asleep = context->wakeupCheck->asleep;
  if ((suspendKind != TALOS_RT_SUSPEND_CHANGE &&
       suspendKind != TALOS_RT_SUSPEND_EDGE) ||
      !comparable(wait)) {
    asleep.erase(logical);
    return;
  }
  std::vector<std::vector<WatchedBit>> values;
  for (uint32_t index = 0; index != wait->count; ++index)
    values.push_back(readEntry(context, waitEntries(wait)[index]));
  asleep[logical] = std::move(values);
}

void talos_rt_end_clock_copies_unlocked(talos_rt_context *context) {
  WakeupCheck &state = *context->wakeupCheck;
  const auto *plan = context->nativeSchedulePlan;
  // The table belongs to the caller, which returns whatever happens here.
  const uint32_t count = std::exchange(state.aliasCount, 0);
  for (uint32_t index = 0; plan && index != count; ++index) {
    const auto &alias = state.aliases[index];
    if (state.aliasViews ||
        alias.forwarding_actor_slot >=
            context->nativeScheduleActorTokens.size() ||
        alias.source_bit_offset >= plan->state_bit_count ||
        alias.target_bit_offset >= plan->state_bit_count ||
        byteBit(plan->state_value, alias.source_bit_offset) !=
            byteBit(plan->state_value, alias.target_bit_offset))
      continue;
    const ScheduledProcess *process = findScheduledProcess(
        context,
        context->nativeScheduleActorTokens[alias.forwarding_actor_slot]);
    if (process && process->instance &&
        process->instance->continuation == alias.forwarding_continuation &&
        !signalWaitWoken(*process))
      talos_rt_note_sleep_unlocked(context,
                                   kNativeLogicalProcessTag | process->token,
                                   process->suspendKind, currentWait(*process));
  }
}

void talos_rt_check_runtime_wake_unlocked(talos_rt_context *context,
                                          const ScheduledProcess &process) {
  if (context->wakeupCheck->reported ||
      !talos_rt_static_fanout_owns_wait_unlocked(context, process))
    return;
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64 " process %" PRIu64
               " is woken twice for one change\n",
               context->schedulerTime, process.token);
  context->wakeupCheck->reported = true;
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
}

void talos_rt_check_rows_suffice_unlocked(talos_rt_context *context,
                                          uint32_t staticState) {
  if (context->wakeupCheck->reported ||
      !staticSignalObjectWatched(context, staticState))
    return;
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64
               " a change of signal %" PRIu32
               " does not reach its subscriptions\n",
               context->schedulerTime, staticState);
  context->wakeupCheck->reported = true;
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
}

/// The ready Active activations of generated bodies, by word of each set.
static std::vector<uint64_t> readyActiveWords(const talos_rt_context *context) {
  std::vector<uint64_t> words;
  for (const GeneratedActiveSet &set : context->nativeScheduleActiveSets)
    for (size_t word = 0; word != set.active.size(); ++word)
      words.push_back(set.kernel->ingress_mask[word] & set.active[word]);
  return words;
}

void talos_rt_note_return_for_active_unlocked(talos_rt_context *context) {
  context->wakeupCheck->returnedFor = readyActiveWords(context);
}

void talos_rt_check_active_consumed_unlocked(talos_rt_context *context) {
  WakeupCheck &state = *context->wakeupCheck;
  std::vector<uint64_t> before = std::exchange(state.returnedFor, {});
  if (before.empty() || state.reported)
    return;
  const std::pair progress{context->schedulerTime,
                           context->schedulerSlotProgress};
  if (std::exchange(state.idleSince, progress) != progress)
    state.idleReturns = 0;
  std::vector<uint64_t> now = readyActiveWords(context);
  for (size_t word = 0; word != before.size(); ++word)
    if (word >= now.size() || (before[word] & ~now[word])) {
      state.idleReturns = 0;
      return;
    }
  // The words don't tell a bit that is still set from one that is set again.
  constexpr uint64_t limit = 1000000;
  if (++state.idleReturns < limit)
    return;
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64
               " the compiled schedule runs none of its ready processes\n",
               context->schedulerTime);
  state.reported = true;
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
}

static bool reportProcess(talos_rt_context *context, uint64_t token,
                          const char *what) {
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64 " process %" PRIu64
               " %s\n",
               context->schedulerTime, token, what);
  context->wakeupCheck->reported = true;
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
  return false;
}

bool talos_rt_check_ready_bits_unlocked(talos_rt_context *context) {
  const auto *plan = context->nativeSchedulePlan;
  if (context->wakeupCheck->reported)
    return false;
  if (!plan || !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL))
    return true;
  if (!talos_rt_check_nba_index_unlocked(context))
    return false;
  collectReadyBits(context);
  const bool unknown = !context->nativeScheduleClockIngressPending &&
                       generatedActivePending(context);
  // The runtime runs this time step with marks.
  const bool marks = context->nativeScheduleDeoptimized ||
                     context->runtimeStepTime == context->schedulerTime;
  for (uint32_t bit = 0; bit != context->readyBits.size(); ++bit) {
    const ReadyBit &entry = context->readyBits[bit];
    const bool ready = isReady(context, bit);
    uint64_t elsewhere = 0;
    bool waits = false;
    for (auto wait : entry.waits) {
      const ScheduledProcess *process = processAtWait(context, wait);
      if (process && ready && unknown)
        return reportProcess(context, process->token,
                             "is ready, and the scheduler does not know it");
      if (process && entry.hasRow && !marks && process->signalTriggered &&
          !process->explicitlySuspended &&
          talos_rt_static_fanout_owns_wait_unlocked(context, *process))
        return reportProcess(context, process->token,
                             "has a second record of its wake");
      waits |= process != nullptr;
      if (const auto *actor = context->nativeScheduleActors[wait.first];
          !process && actor)
        if (const size_t index =
                context->nativeScheduleActorIndices[wait.first];
            index < context->scheduledProcesses.size() &&
            context->scheduledProcesses[index].instance == actor &&
            !context->scheduledProcesses[index].atActiveHandoff())
          elsewhere = context->scheduledProcesses[index].token;
    }
    if (ready && entry.hasRow && !waits && elsewhere)
      return reportProcess(
          context, elsewhere,
          "is ready at an event control where it doesn't wait");
  }
  if (!unknown)
    return true;
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64
               " the scheduler does not know of a ready process\n",
               context->schedulerTime);
  context->wakeupCheck->reported = true;
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
  return false;
}

bool talos_rt_check_nba_index_unlocked(talos_rt_context *context) {
  const auto *plan = context->nativeSchedulePlan;
  if (context->wakeupCheck->reported)
    return false;
  if (!plan || !plan->nba_dirty_roots || !plan->nba_dirty_summary)
    return true;
  size_t pending = 0;
  for (uint32_t root = 0; root != context->staticNBAAccumulators.size();
       ++root) {
    if (!context->staticNBAAccumulators[root].valid)
      continue;
    ++pending;
    const uint32_t word = root / 64;
    if (word < plan->nba_dirty_word_count &&
        plan->nba_dirty_roots[word] >> (root % 64) & 1 &&
        plan->nba_dirty_summary[word / 64] >> (word % 64) & 1)
      continue;
    std::fprintf(stderr,
                 "talos: internal error: at time %" PRIu64
                 " an assignment of signal %" PRIu32
                 " is pending, and no barrier will find it\n",
                 context->schedulerTime,
                 context->nativeScheduleNBARoots[root].static_state);
    context->wakeupCheck->reported = true;
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
    return false;
  }
  if (pending == context->staticNBAPendingAccumulatorCount)
    return true;
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64
               " the number of pending assignments is wrong\n",
               context->schedulerTime);
  context->wakeupCheck->reported = true;
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
  return false;
}

talos_rt_status
talos_rt_check_captures_queued_unlocked(talos_rt_context *context) {
  if (!talos_rt_check_nba_index_unlocked(context))
    return context->schedulerStatus;
  const bool staged = std::any_of(
      context->staticNBAAccumulators.begin(),
      context->staticNBAAccumulators.end(), [](const auto &accumulator) {
        return accumulator.valid &&
               accumulator.execRegion == TALOS_RT_REGION_NBA;
      });
  if (context->wakeupCheck->reported ||
      (!staged &&
       (nextDueNativeNBABarrierRegionUnlocked(context, true) == UINT32_MAX ||
        nextDueNativeNBABarrierRegionUnlocked(context, false) != UINT32_MAX)))
    return TALOS_RT_OK;
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64
               " an assignment from before the hand-over is not in the queue\n",
               context->schedulerTime);
  context->wakeupCheck->reported = true;
  return context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
}

talos_rt_status talos_rt_check_commit_order_unlocked(talos_rt_context *context,
                                                     uint32_t region) {
  const auto *plan = context->nativeSchedulePlan;
  const uint32_t signal = context->wakeupCheck->unorderedUpdate;
  if (region != TALOS_RT_REGION_NBA || !plan || signal == UINT32_MAX ||
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) ||
      context->wakeupCheck->reported ||
      nextDueNativeNBABarrierRegionUnlocked(context, true) !=
          TALOS_RT_REGION_NBA)
    return TALOS_RT_OK;
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64
               " an assignment of signal %" PRIu32
               " takes place after later ones\n",
               context->schedulerTime, signal);
  context->wakeupCheck->reported = true;
  return context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
}

/// Whether the runtime saw each clocking event of this time slot. `##0`, a
/// drive without skew and a wait for the block ask it later in the slot (IEEE
/// 1800-2023 14.10, 14.11, 14.16), and no process waits for the event then.
static bool checkClockingEvents(talos_rt_context *context) {
  if (!context->clockOccurrences)
    return true;
  bool sound = true;
  const auto &trackers = context->clockOccurrences->clockingOutputs;
  auto &noted = context->wakeupCheck->clockingEvents;
  for (auto &[key, now] : readClockingEvents(context)) {
    const auto [id, width, edge] = key;
    const ClockOccurrenceSubscription *tracker = trackers.at({id, width, edge});
    const bool seen = tracker->clockingOutputSeen &&
                      tracker->lastClockingOutputTime == context->schedulerTime;
    auto [before, first] = noted.try_emplace(key, now);
    if (!first && !seen && impliesEvent(edge, before->second, now)) {
      sound = false;
      std::fprintf(stderr,
                   "talos: internal error: at time %" PRIu64
                   " a clocking event of signal %" PRIu64 " was not recorded\n",
                   context->schedulerTime,
                   (id & ~TALOS_RT_STABLE_HANDLE_TAG_MASK) >> 32);
    }
    before->second = std::move(now);
  }
  return sound;
}

bool talos_rt_check_wakeups_unlocked(talos_rt_context *context) {
  // One report is enough: a generated clock loop can run on for some slots.
  if (context->wakeupCheck->reported)
    return false;
  // The slot goes on after the cold part of a generated body has run.
  if (context->nativeScheduleCheckpointCallback)
    return true;
  bool sound = true;
  auto fail = [&](uint64_t logical, const char *what) {
    sound = false;
    std::fprintf(stderr,
                 "talos: internal error: at time %" PRIu64 " process %" PRIu64
                 "%s %s\n",
                 context->schedulerTime, logical & ~kNativeLogicalProcessTag,
                 logical & kNativeLogicalProcessTag ? "" : " (bytecode)", what);
  };
  auto check = [&](const auto &scheduled, uint64_t logical,
                   const talos_rt_wait_record_v1 *wait,
                   const ScheduledProcess *process) {
    if (scheduled.started && !scheduled.explicitlySuspended && wait &&
        scheduled.suspendKind == TALOS_RT_SUSPEND_EVENT && wait->flags == 0 &&
        scheduled.waitGenerations.size() == wait->count) {
      for (uint32_t index = 0; index != wait->count; ++index) {
        auto event = context->events.find(waitEntries(wait)[index].stable_id);
        if ((event == context->events.end() ? 0 : event->second.generation) !=
            scheduled.waitGenerations[index])
          return fail(logical, "sleeps through an event it waits for");
      }
      return;
    }
    if (!scheduled.started || scheduled.explicitlySuspended ||
        (scheduled.suspendKind != TALOS_RT_SUSPEND_CHANGE &&
         scheduled.suspendKind != TALOS_RT_SUSPEND_EDGE) ||
        !wait || signalWaitWoken(scheduled))
      return;
    bool design = !(logical & kNativeLogicalProcessTag);
    bool generated =
        process && talos_rt_static_fanout_owns_wait_unlocked(context, *process);
    bool subscribed = !scheduled.signalSubscriptions.empty();
    if (subscribed && generated)
      return fail(logical, "has two deliverers for one wait");
    // A null virtual interface or handle selects nothing to wait for.
    bool watches = false;
    for (uint32_t index = 0; index != wait->count; ++index)
      watches |= waitEntries(wait)[index].stable_id != UINT64_MAX;
    if (!subscribed && !generated && watches)
      return fail(logical, "waits for a signal that nobody reports to it");
    auto found = context->wakeupCheck->asleep.find(logical);
    if (!comparable(wait) || found == context->wakeupCheck->asleep.end() ||
        found->second.size() != wait->count)
      return;
    // The periodic loop writes a copy of its clock itself. The process that
    // forwards the clock sleeps meanwhile, but the copy has to follow.
    const WakeupCheck &state = *context->wakeupCheck;
    const auto *end = state.aliases + state.aliasCount;
    const auto *alias =
        process ? std::find_if(state.aliases, end,
                               [&](const auto &candidate) {
                                 return candidate.forwarding_actor_slot ==
                                            process->aotActorSlot &&
                                        candidate.forwarding_continuation ==
                                            process->instance->continuation;
                               })
                : end;
    if (alias != end) {
      const auto *plan = context->nativeSchedulePlan;
      auto read = [&](uint64_t bit) {
        return WatchedBit{byteBit(plan->state_value, bit),
                          plan->state_unknown &&
                              byteBit(plan->state_unknown, bit)};
      };
      // A copy that is forced, assigned or held at a VPI put does not follow
      // (IEEE 1800-2023 10.6.1, 10.6.2, 38.34).
      const uint64_t target = alias->target_bit_offset;
      auto masked = [&](const std::vector<uint64_t> &mask) {
        return target / 64 < mask.size() &&
               (mask[target / 64] >> (target % 64) & 1);
      };
      const bool overridden = masked(context->forceMask) ||
                              masked(context->assignMask) ||
                              (!context->netDepositHolds.empty() &&
                               masked(context->netDepositWatchMask));
      if (!state.aliasViews && !overridden &&
          read(alias->source_bit_offset) != read(target))
        return fail(logical, "is replaced by a copy that is not up to date");
      talos_rt_note_sleep_unlocked(context, logical, scheduled.suspendKind,
                                   wait);
      return;
    }
    const auto *inputs = generated ? liveInputs(context, *process) : nullptr;
    // It rightly sleeps on after any other change, which is where the next one
    // starts: a wait for a falling edge sleeps through the rising one.
    for (uint32_t index = 0; index != wait->count; ++index) {
      std::vector<WatchedBit> now =
          readEntry(context, waitEntries(wait)[index]);
      std::vector<WatchedBit> read = now;
      if (inputs)
        ignoreUnreadBits(*inputs, waitEntries(wait)[index],
                         found->second[index], read);
      const auto edge = waitEntries(wait)[index].edge;
      // The two zeros of a real are equal. All bits decide here: a value that
      // differs from zero in a bit that nothing reads is no zero.
      const bool sameZero = edge == TALOS_RT_WAIT_EDGE_CHANGE &&
                            isRealZero(found->second[index]) && isRealZero(now);
      if (!sameZero && impliesEvent(edge, found->second[index], read))
        return fail(logical, "sleeps through a change it waits for");
      found->second[index] = std::move(now);
    }
  };
  forEachWaiter(context, check);
  sound &= checkClockingEvents(context);
  context->wakeupCheck->reported = !sound;
  if (!sound)
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
  return sound;
}

extern "C" talos_rt_status
talos_rt_v1_context_check_wakeups(talos_rt_context *context) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    context->wakeupCheck.reset(new WakeupCheck);
    context->postponedSlotHooks |= kWakeupCheckSlotHook;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
}

extern "C" void talos_rt_v1_context_note_nba_left_out(talos_rt_context *context,
                                                      uint32_t staticState) {
  ContextMutexLock lock(context);
  if (!context->wakeupCheck || context->wakeupCheck->reported)
    return;
  const uint32_t root = StaticNBARootLookup{context, staticState}.find();
  bool pending = root < context->staticNBAAccumulators.size() &&
                 context->staticNBAAccumulators[root].valid;
  for (const ScheduledNBA &update : context->scheduledNBAs) {
    uint32_t id = 0;
    int64_t offset = 0;
    pending |= update.dueTime == context->schedulerTime &&
               update.execRegion == TALOS_RT_REGION_NBA &&
               !update.retainedAutomaticID &&
               decodeNativeStatic(update.bitOffset, id, offset) &&
               id == staticState;
  }
  if (!pending)
    return;
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64
               " an assignment of signal %" PRIu32
               " is left out, although an earlier one is pending\n",
               context->schedulerTime, staticState);
  context->wakeupCheck->reported = true;
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
}

extern "C" void talos_rt_v1_context_note_generated_sleep(
    talos_rt_context *context, uint32_t actorSlot, uint32_t continuation,
    uint32_t asleep) {
  ContextMutexLock lock(context);
  // Its bodies ask only for what generated code has captured, not for what
  // waits in the queue.
  if (context->wakeupCheck && !context->wakeupCheck->reported &&
      context->nativeSchedulePlan &&
      context->runtimeStepTime == context->schedulerTime) {
    std::fprintf(stderr,
                 "talos: internal error: at time %" PRIu64
                 " the compiled schedule runs a process in a time step that "
                 "the runtime has taken over\n",
                 context->schedulerTime);
    context->wakeupCheck->reported = true;
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
  }
  if (!context->wakeupCheck ||
      actorSlot >= context->nativeScheduleActorTokens.size())
    return;
  uint64_t token = context->nativeScheduleActorTokens[actorSlot];
  const ScheduledProcess *process = findScheduledProcess(context, token);
  const talos_rt_wait_record_v1 *wait =
      asleep && process && process->instance &&
              process->instance->continuation == continuation
          ? currentWait(*process)
          : nullptr;
  TALOS_RT_TRY {
    if (wait)
      talos_rt_note_sleep_unlocked(context, kNativeLogicalProcessTag | token,
                                   process->suspendKind, wait);
    else
      context->wakeupCheck->asleep.erase(kNativeLogicalProcessTag | token);
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
}
