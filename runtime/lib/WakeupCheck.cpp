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
// - a change back to the old value within a slot, unless the runtime merges the
//   assignments by <= that make it and a design task or a clocking block waits
//   for it. Those are noted when they are captured, one by one, so that a
//   change shows which the code that merges them has lost;
// - a change between 0 and the top bit alone of an automatic variable of 32 or
//   64 bits, which can be the two zeros of a real: only static signals say
//   where they hold reals;
// - each single write by a batch, a clock loop or a store of generated code:
// the
//   plan lists the signals that these change without a report, and a wait for
//   one of them is an error;
// - which writer loses an event that the compiled schedule does not list: the
//   plan names only the writers that leave a report out.
//
// Generated code reruns a process of its plan without the runtime; in this mode
// each generated body reports the process it leaves asleep.
//
//===----------------------------------------------------------------------===//

#include "WakeupCheck.h"
#include "GeneratedNBAStorage.h"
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

/// Resolve the whole range once when all its bits live in the canonical
/// planes. Automatic storage and an active plan with a separate image keep
/// the per-bit lookup, including its check for dirty roots.
template <typename Visit>
bool visitPackedBits(const talos_rt_context *context, uint64_t handle,
                     uint32_t width, bool toBits, Visit visit) {
  const auto *plan = context->nativeSchedulePlan;
  if (plan && plan->state_value && !context->nativeScheduleDeoptimized &&
      !context->stateValue.shared())
    return false;
  talos_rt_stable_handle_v1 decoded;
  if (!talos_rt_stable_handle_decode(handle, &decoded) || decoded.offset < 0)
    return false;
  uint64_t low = decoded.offset;
  if (decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC) {
    const auto *state = findNativeStaticState(context, decoded.id);
    if (!state || low > state->bitWidth || width > state->bitWidth - low ||
        low > UINT64_MAX - state->bitOffset)
      return false;
    low += state->bitOffset;
  } else if (decoded.kind != TALOS_RT_STABLE_HANDLE_GLOBAL)
    return false;
  const uint64_t end = low + width;
  if (end < low || end > context->stateValue.size() * uint64_t{64} ||
      end > context->stateUnknown.size() * uint64_t{64})
    return false;
  for (uint64_t at = low; at < end;) {
    uint64_t value = context->stateValue[at / 64];
    uint64_t unknown = context->stateUnknown[at / 64];
    if (toBits) {
      value &= ~unknown;
      unknown = 0;
    }
    unsigned first = at % 64;
    unsigned stop = std::min<uint64_t>(64, first + (end - at));
    for (unsigned bit = first; bit != stop; ++bit, ++at)
      if (!visit(at - low,
                 WatchedBit{(value >> bit) & 1, (unknown >> bit) & 1}))
        return false;
  }
  return true;
}

/// The bits a wait entry watches; none for an entry without a packed signal.
std::vector<WatchedBit> readEntry(talos_rt_context *context,
                                  const talos_rt_wait_entry_v1 &entry) {
  std::vector<WatchedBit> bits;
  if (entry.stable_id == UINT64_MAX ||
      entry.reserved == TALOS_RT_WAIT_WIDTH_MANAGED)
    return bits;
  // An edge of a vector is an edge of its least significant bit (9.4.2).
  uint32_t width = talos_rt_is_change_wait(entry.edge) ? entry.reserved : 1;
  bits.resize(width);
  bool toBits = entry.edge == TALOS_RT_WAIT_CHANGE_TO_BITS;
  if (!visitPackedBits(context, entry.stable_id, width, toBits,
                       [&](size_t bit, WatchedBit value) {
                         bits[bit] = value;
                         return true;
                       })) {
    for (uint32_t bit = 0; bit != width; ++bit) {
      if (!readBit(context, entry.stable_id, bit, bits[bit]))
        return {};
      if (toBits && bits[bit].second)
        bits[bit] = {false, false};
    }
  }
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
  if (!isRead(low, entry.reserved)) {
    after = before;
    return;
  }
  // The contents of a string are no longer bits of the signal.
  if (before.size() != entry.reserved || after.size() != entry.reserved)
    return;
  for (size_t bit = 0; bit != after.size(); ++bit)
    if (after[bit] != before[bit] && !isRead(low + bit, 1))
      after[bit] = before[bit];
}

/// Whether an entry watches one real. Of an automatic variable the kind is not
/// known, and any 32 or 64 bits count as one.
bool watchesReal(const talos_rt_context *context,
                 const talos_rt_wait_entry_v1 &entry) {
  talos_rt_stable_handle_v1 decoded;
  if ((entry.reserved != 32 && entry.reserved != 64) ||
      !talos_rt_stable_handle_decode(entry.stable_id, &decoded))
    return false;
  if (decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC)
    return decoded.kind == TALOS_RT_STABLE_HANDLE_AUTOMATIC;
  const auto found = context->wakeupCheck->reals.find(decoded.id);
  if (found == context->wakeupCheck->reals.end() || decoded.offset < 0)
    return false;
  const uint64_t at = static_cast<uint64_t>(decoded.offset);
  return std::any_of(found->second.begin(), found->second.end(),
                     [&](const WakeupCheck::Reals &reals) {
                       return reals.width == entry.reserved &&
                              at >= reals.begin &&
                              (at - reals.begin) % reals.width == 0 &&
                              (at - reals.begin) / reals.width < reals.count;
                     });
}

/// Whether the bits of a real are one of its two zeros.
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
  if (talos_rt_is_change_wait(edge))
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

/// Reports a design task whose wait generated code does not serve.
static void reportDesignWait(talos_rt_context *context,
                             const ScheduledDesignTask &task,
                             uint32_t staticState, const char *what) {
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64 " process %" PRIu64
               " (bytecode function %" PRIu32 ", continuation %" PRIu32
               ") waits for signal %" PRIu32 ", %s\n",
               context->schedulerTime, task.id, task.function,
               task.continuation, staticState, what);
  context->wakeupCheck->reported = true;
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
}

static uint32_t unreportedPaths(const talos_rt_native_schedule_plan *plan,
                                uint32_t staticState) {
  if (!plan->unreported_write_count)
    return 0;
  const auto *end = plan->unreported_writes + plan->unreported_write_count;
  const auto *row = std::lower_bound(
      plan->unreported_writes, end, staticState,
      [](const auto &row, uint32_t state) { return row.static_state < state; });
  return row != end && row->static_state == staticState ? row->paths : 0;
}

/// How generated code changes a signal although this wait may miss it.
static const char *unreportedWrite(const talos_rt_context *context,
                                   uint32_t staticState, bool change,
                                   uint32_t excluded = 0) {
  const uint32_t paths =
      unreportedPaths(context->nativeSchedulePlan, staticState) & ~excluded;
  if (paths & TALOS_RT_UNREPORTED_STORE)
    return "which a compiled process writes without a report";
  if (paths & TALOS_RT_UNREPORTED_CLOCK)
    return "a clock that the compiled loop writes without a report";
  if (paths & TALOS_RT_UNREPORTED_CLOCK_COPY)
    return "a copy of a clock that the compiled loop writes without a report";
  if (paths & TALOS_RT_UNREPORTED_BATCH)
    return "which a compiled batch of <= writes without a report";
  if (paths & TALOS_RT_UNREPORTED_ORDERED)
    return "which the compiled queue of <= writes without a report";
  if (paths & TALOS_RT_UNREPORTED_MERGE_LOSSY)
    return "of which compiled code merges several <= without the values "
           "between them";
  if (!change && paths & TALOS_RT_UNREPORTED_MERGE)
    return "of which compiled code merges several <= without their edges";
  return nullptr;
}

/// The same for a native process that the runtime wakes. The compiled loop does
/// not begin while a process has a subscription on one of its clocks.
static const char *unreportedWrite(const talos_rt_context *context,
                                   const SignalSubscription &subscription) {
  const auto *plan = context->nativeSchedulePlan;
  talos_rt_stable_handle_v1 decoded;
  if (!plan || context->nativeScheduleDeoptimized ||
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL) ||
      !talos_rt_stable_handle_decode(subscription.stableID, &decoded) ||
      decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC)
    return nullptr;
  return unreportedWrite(
      context, decoded.id, talos_rt_is_change_wait(subscription.edge),
      TALOS_RT_UNREPORTED_CLOCK | TALOS_RT_UNREPORTED_CLOCK_COPY);
}

void talos_rt_check_design_wait_unlocked(talos_rt_context *context,
                                         const ScheduledDesignTask &task) {
  const auto *plan = context->nativeSchedulePlan;
  if (context->wakeupCheck->reported || !plan ||
      context->nativeScheduleDeoptimized ||
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL))
    return;
  auto check = [&](uint64_t handle, uint32_t edge) {
    talos_rt_stable_handle_v1 decoded;
    if (!talos_rt_stable_handle_decode(handle, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC)
      return true;
    const char *path =
        unreportedWrite(context, decoded.id, talos_rt_is_change_wait(edge));
    if (path)
      reportDesignWait(context, task, decoded.id, path);
    return path == nullptr;
  };
  auto listed = [&](const talos_rt_wait_entry_v1 &entry) {
    talos_rt_stable_handle_v1 decoded;
    if (!talos_rt_stable_handle_decode(entry.stable_id, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
        watchedRangeCovers(context, entry))
      return true;
    reportDesignWait(context, task, decoded.id,
                     "for an event that the compiled schedule does not list");
    return false;
  };
  const talos_rt_wait_record_v1 *wait = designTaskWait(task);
  if ((task.suspendKind != TALOS_RT_SUSPEND_CHANGE &&
       task.suspendKind != TALOS_RT_SUSPEND_EDGE) ||
      !comparable(wait)) {
    for (const auto &subscription : task.signalSubscriptions) {
      // The condition of an iff has an entry without a subscription: it is
      // only read when the event happens (9.4.2.3).
      if (!subscription)
        continue;
      if (!check(subscription->stableID, subscription->edge))
        return;
      // What a computed wait reads is no event of its own.
      if (subscription->target == SignalSubscription::DesignDirectWait &&
          !listed({subscription->stableID, subscription->edge,
                   static_cast<uint32_t>(subscription->bitWidth)}))
        return;
    }
    // A wait that counts its events has its subscriptions elsewhere.
    if (context->clockOccurrences)
      if (auto counted = context->clockOccurrences->subscriptions.find(task.id);
          counted != context->clockOccurrences->subscriptions.end())
        for (const auto &subscription : counted->second)
          if (!check(subscription->stableID, subscription->edge))
            return;
    return;
  }
  for (uint32_t index = 0; index != wait->count; ++index) {
    const talos_rt_wait_entry_v1 &entry = waitEntries(wait)[index];
    if (entry.reserved != TALOS_RT_WAIT_WIDTH_MANAGED &&
        (!check(entry.stable_id, entry.edge) || !listed(entry)))
      return;
  }
}

/// The bits of a root that the updates which `region` is about to commit change
/// and change back. A bit that a force or a procedural assign holds does not
/// change (10.6.1, 10.6.2).
static std::vector<uint64_t> pulsedBits(const talos_rt_context *context,
                                        uint32_t root, uint32_t region) {
  const talos_rt_static_nba_root &plan = context->nativeScheduleNBARoots[root];
  const size_t words = (plan.bit_width + 63) / 64;
  std::vector<uint64_t> pulsed(words), written(words);
  const auto &staged = context->staticNBAAccumulators[root];
  if (staged.valid && staged.execRegion == region)
    for (size_t word = 0; word != std::min(words, staged.transient.size());
         ++word) {
      pulsed[word] = staged.transient[word];
      written[word] = staged.writeMask[word];
    }
  // What generated code leaves in its records after a commit is no update.
  const GeneratedNBAStorage generated(plan.generated_accumulator,
                                      context->twoState());
  if (generated && generated->exec_region == region &&
      plan.bit_width <= TALOS_RT_GENERATED_NBA_MAX_BITS &&
      generatedNBAStagePending(context, root))
    for (size_t word = 0; word != words; ++word) {
      pulsed[word] |= generated->transient[word];
      written[word] |= generated->write_mask[word];
    }
  for (size_t word = 0; word != words; ++word)
    pulsed[word] &= written[word];
  if (region == TALOS_RT_REGION_NBA)
    for (uint64_t at = 0; at != plan.generated_slot_count; ++at) {
      const talos_rt_generated_nba_slot &slot = plan.generated_slots[at];
      if (slot.bit_width & TALOS_RT_NBA_SLOT_WHOLE_CHANGE &&
          *slot.valid == TALOS_RT_NBA_WHOLE_REWRITTEN)
        for (size_t word = 0; word != words; ++word)
          pulsed[word] |= slot.transition[word];
    }
  const NativeStaticState *state =
      findNativeStaticState(context, plan.static_state);
  for (uint64_t bit = 0; bit != plan.bit_width; ++bit) {
    auto holds = [&](const std::vector<uint64_t> &mask) {
      const uint64_t at = state->bitOffset + bit;
      return at / 64 < mask.size() && (mask[at / 64] >> (at % 64) & 1);
    };
    if (!state || holds(context->forceMask) || holds(context->assignMask))
      pulsed[bit / 64] &= ~(uint64_t{1} << (bit % 64));
  }
  return pulsed;
}

/// Whether one of the updates that are merged changed what an entry watches.
static bool changesBetween(const std::vector<uint64_t> &pulsed,
                           const talos_rt_wait_entry_v1 &entry, uint64_t low,
                           const std::vector<WatchedBit> &before, bool real) {
  // The transient mask reports raw changes only. A converted pulse needs
  // the actual captured values (6.11.2, 7.3.1).
  if (entry.edge == TALOS_RT_WAIT_CHANGE_TO_BITS)
    return false;
  // Two strings with equal contents are no change, whatever their handles.
  const bool change = talos_rt_is_change_wait(entry.edge);
  if (change && before.size() != entry.reserved)
    return false;
  // An edge of a vector is an edge of its least significant bit (9.4.2).
  uint64_t width = change ? entry.reserved : 1;
  // Neither is one zero of a real after the other.
  if (change && real && isRealZero(before))
    --width;
  for (uint64_t bit = low; bit < low + width && bit / 64 < pulsed.size(); ++bit)
    if (pulsed[bit / 64] >> (bit % 64) & 1)
      return true;
  return false;
}

/// Whether a commit that takes an entry from `before` to `after` makes an event
/// of its kind. `changed` says that the value also changed in between.
static bool commitImpliesEvent(uint32_t edge, bool changed, bool real,
                               const std::vector<WatchedBit> &before,
                               const std::vector<WatchedBit> &after) {
  if (edge == TALOS_RT_WAIT_EDGE_CHANGE)
    // The two zeros of a real are equal.
    return changed || (!(real && isRealZero(before) && isRealZero(after)) &&
                       impliesEvent(TALOS_RT_WAIT_EDGE_CHANGE, before, after));
  if (impliesEvent(static_cast<talos_rt_wait_edge_kind>(edge), before, after))
    return true;
  // From 0 or 1 to another value and back there is an edge each way. From 0 to
  // 1 or from x the value in between decides, which the commit does not keep.
  return changed && !before.empty() && before == after && !before[0].second;
}

/// The order of 0, x or z, and 1: an edge goes up or down in it (9.4.2, Table
/// 9-2).
static int edgeLevel(bool value, bool unknown) {
  return unknown ? 1 : value ? 2 : 0;
}

/// An assignment by <= to bits of the static signal `staticState`, which
/// `region` commits, is captured. `value` begins at bit `source`.
static void noteCapture(talos_rt_context *context, uint32_t staticState,
                        int64_t offset, uint64_t width, uint32_t region,
                        const uint8_t *value, const uint8_t *unknown,
                        uint64_t source) {
  // The end of a commit by generated code is known with this calendar only.
  const auto *plan = context->nativeSchedulePlan;
  const NativeStaticState *state = findNativeStaticState(context, staticState);
  if (context->wakeupCheck->reported || !state || !plan ||
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL))
    return;
  WakeupCheck::Capture &capture =
      context->wakeupCheck->captures[{region, staticState}];
  if (capture.written.empty() || capture.time != context->schedulerTime) {
    capture = {};
    capture.time = context->schedulerTime;
    for (auto *plane : {&capture.written, &capture.first, &capture.firstUnknown,
                        &capture.value, &capture.unknown, &capture.changed,
                        &capture.rose, &capture.fell})
      plane->resize((state->bitWidth + 63) / 64);
  }
  for (uint64_t bit = offset < 0 ? uint64_t{0} - uint64_t(offset) : 0;
       bit < width; ++bit) {
    const uint64_t at = static_cast<uint64_t>(offset) + bit;
    if (at >= state->bitWidth)
      break;
    const size_t word = at / 64;
    const uint64_t mask = uint64_t{1} << (at % 64);
    const bool one = byteBit(value, source + bit);
    const bool x =
        unknown && !context->twoState() && byteBit(unknown, source + bit);
    auto put = [mask](uint64_t &plane, bool set) {
      plane = set ? plane | mask : plane & ~mask;
    };
    if (capture.written[word] & mask) {
      const bool oldOne = capture.value[word] & mask;
      const bool oldX = capture.unknown[word] & mask;
      const int from = edgeLevel(oldOne, oldX), to = edgeLevel(one, x);
      if (one != oldOne || x != oldX)
        capture.changed[word] |= mask;
      // A bit member sees a pulse only if a known one appears or
      // disappears, even between two unknown values (6.11.2, 7.3.1).
      if ((one && !x) != (oldOne && !oldX)) {
        if (capture.convertedChanged.empty())
          capture.convertedChanged.resize(capture.written.size());
        capture.convertedChanged[word] |= mask;
      }
      if (to > from)
        capture.rose[word] |= mask;
      if (to < from)
        capture.fell[word] |= mask;
    } else {
      capture.written[word] |= mask;
      put(capture.first[word], one);
      put(capture.firstUnknown[word], x);
    }
    put(capture.value[word], one);
    put(capture.unknown[word], x);
  }
}

/// The captures that a commit in `region` merges into its one update of a
/// signal, or null. Those that wait in the queue take place one by one after
/// it, so which of the captures it takes is not known then.
static const WakeupCheck::Capture *
mergedCaptures(const talos_rt_context *context, uint32_t staticState,
               uint32_t region) {
  const auto found = context->wakeupCheck->captures.find({region, staticState});
  if (found == context->wakeupCheck->captures.end() ||
      found->second.time != context->schedulerTime)
    return nullptr;
  for (const ScheduledNBA &update : context->scheduledNBAs) {
    uint32_t id = 0;
    int64_t offset = 0;
    if (!update.cancelled && update.dueTime == context->schedulerTime &&
        update.execRegion == region && !update.retainedAutomaticID &&
        decodeNativeStatic(update.bitOffset, id, offset) && id == staticState)
      return nullptr;
  }
  return &found->second;
}

/// Whether the captures, one after the other, make an event of an entry that
/// watches the value `before` at bit `low` of the signal.
static bool capturesImplyEvent(const talos_rt_context *context,
                               uint32_t staticState,
                               const WakeupCheck::Capture &capture,
                               const talos_rt_wait_entry_v1 &entry,
                               uint64_t low,
                               const std::vector<WatchedBit> &before) {
  const bool change = talos_rt_is_change_wait(entry.edge);
  // The contents of a string are no bits of the signal.
  if (before.empty() || (change && before.size() != entry.reserved))
    return false;
  uint64_t width = change ? entry.reserved : 1;
  if (change && watchesReal(context, entry) && isRealZero(before))
    --width;
  const uint64_t root = findNativeStaticState(context, staticState)->bitOffset;
  for (uint64_t bit = 0; bit != width; ++bit) {
    const uint64_t at = low + bit;
    const size_t word = at / 64;
    const uint64_t mask = uint64_t{1} << (at % 64);
    if (word >= capture.written.size() || !(capture.written[word] & mask))
      continue;
    // A force or a procedural assign holds the bit (10.6.1, 10.6.2).
    auto holds = [plane = root + at](const std::vector<uint64_t> &held) {
      return plane / 64 < held.size() && (held[plane / 64] >> (plane % 64) & 1);
    };
    if (holds(context->forceMask) || holds(context->assignMask))
      continue;
    const bool one = capture.first[word] & mask;
    const bool x = capture.firstUnknown[word] & mask;
    if (entry.edge == TALOS_RT_WAIT_CHANGE_TO_BITS) {
      if (before[bit].first != (one && !x) ||
          (!capture.convertedChanged.empty() &&
           (capture.convertedChanged[word] & mask)))
        return true;
      continue;
    }
    const int from = edgeLevel(before[bit].first, before[bit].second);
    const int to = edgeLevel(one, x);
    const bool rose = to > from || (capture.rose[word] & mask);
    const bool fell = to < from || (capture.fell[word] & mask);
    if (change ? before[bit] != WatchedBit{one, x} ||
                     (capture.changed[word] & mask)
        : entry.edge == TALOS_RT_WAIT_EDGE_POSEDGE ? rose
        : entry.edge == TALOS_RT_WAIT_EDGE_NEGEDGE ? fell
        : entry.edge == TALOS_RT_WAIT_EDGE_BOTH    ? rose || fell
                                                   : false)
      return true;
  }
  return false;
}

WakeupCheckCommit::WakeupCheckCommit(talos_rt_context *context, uint32_t root,
                                     uint32_t region)
    : context(context->wakeupCheck && !context->wakeupCheck->reported
                  ? context
                  : nullptr) {
  if (!this->context)
    return;
  staticState = context->nativeScheduleNBARoots[root].static_state;
  const std::vector<uint64_t> pulsed = pulsedBits(context, root, region);
  // The captures are a record of their own, so that a mask which the staging
  // code has lost shows as well.
  const WakeupCheck::Capture *captured =
      mergedCaptures(context, staticState, region);
  auto isDue = [&](const talos_rt_wait_entry_v1 &entry, uint64_t low,
                   const std::vector<WatchedBit> &before) {
    return captured && capturesImplyEvent(context, staticState, *captured,
                                          entry, low, before);
  };
  for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
    const talos_rt_wait_record_v1 *wait = designTaskWait(task);
    if (task.terminated || task.explicitlySuspended || signalWaitWoken(task) ||
        (task.suspendKind != TALOS_RT_SUSPEND_CHANGE &&
         task.suspendKind != TALOS_RT_SUSPEND_EDGE) ||
        !comparable(wait))
      continue;
    for (uint32_t index = 0; index != wait->count; ++index) {
      const talos_rt_wait_entry_v1 &entry = waitEntries(wait)[index];
      talos_rt_stable_handle_v1 decoded;
      if (!talos_rt_stable_handle_decode(entry.stable_id, &decoded) ||
          decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
          decoded.id != staticState || decoded.offset < 0)
        continue;
      Watch watch{task.id, index, false, false, readEntry(context, entry)};
      if (watch.before.empty())
        continue;
      const uint64_t low = static_cast<uint64_t>(decoded.offset);
      const bool numericReal =
          (wait->flags & TALOS_RT_WAIT_REAL_BITS) == 0 &&
          watchesReal(context, entry);
      watch.pulsed = changesBetween(pulsed, entry, low, watch.before,
                                    numericReal);
      watch.due = isDue(entry, low, watch.before);
      watches.push_back(std::move(watch));
    }
  }
  if (context->clockOccurrences)
    watchClocks(pulsed, isDue);
  // This commit takes all of its region; the updates of the queue follow one
  // by one. What waits for another region stays: a drive with a delay of zero
  // is committed in Active, before the NBA region (4.4.2, 10.3.3).
  context->wakeupCheck->captures.erase(
      {region == kOneUpdate ? uint32_t{TALOS_RT_REGION_NBA} : region,
       staticState});
}

template <typename IsDue>
void WakeupCheckCommit::watchClocks(const std::vector<uint64_t> &pulsed,
                                    const IsDue &isDue) {
  for (const auto &[key, tracker] :
       context->clockOccurrences->clockingOutputs) {
    talos_rt_stable_handle_v1 decoded;
    if (!tracker || key.bitWidth > UINT32_MAX ||
        !talos_rt_stable_handle_decode(key.stableID, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
        decoded.id != staticState || decoded.offset < 0)
      continue;
    const talos_rt_wait_entry_v1 entry{key.stableID, key.edge,
                                       static_cast<uint32_t>(key.bitWidth)};
    ClockWatch watch{{key.stableID, key.bitWidth, key.edge},
                     false,
                     false,
                     readEntry(context, entry)};
    const uint64_t low = static_cast<uint64_t>(decoded.offset);
    watch.pulsed = changesBetween(pulsed, entry, low, watch.before,
                                  watchesReal(context, entry));
    watch.due = isDue(entry, low, watch.before);
    clocks.push_back(std::move(watch));
  }
}

bool WakeupCheckCommit::finish() {
  if (!context)
    return true;
  for (const Watch &watch : watches) {
    auto found = context->scheduledDesignTaskIndices.find(watch.task);
    if (found == context->scheduledDesignTaskIndices.end())
      continue;
    const auto &task = context->scheduledDesignTasks[found->second];
    if (signalWaitWoken(task))
      continue;
    const talos_rt_wait_record_v1 *wait = designTaskWait(task);
    const auto &entry = waitEntries(wait)[watch.entry];
    const bool numericReal =
        (wait->flags & TALOS_RT_WAIT_REAL_BITS) == 0 &&
        watchesReal(context, entry);
    if (watch.due ||
        commitImpliesEvent(entry.edge, watch.pulsed, numericReal, watch.before,
                           readEntry(context, entry))) {
      reportDesignWait(context, task, staticState,
                       "and a <= to it did not wake the process");
      return false;
    }
  }
  // `##0`, `@(cb)` and drives ask for a clocking event later in the time slot
  // (14.10, 14.11, 14.16).
  for (const ClockWatch &watch : clocks) {
    const auto [id, width, edge] = watch.clock;
    const auto &trackers = context->clockOccurrences->clockingOutputs;
    const auto found = trackers.find({id, width, edge});
    const talos_rt_wait_entry_v1 entry{id, edge, static_cast<uint32_t>(width)};
    // These ask whether one occurred in this time step and whether the Observed
    // region has passed since, not how many there were.
    if (found == trackers.end() ||
        (found->second->clockingOutputSeen &&
         found->second->lastClockingOutputTime == context->schedulerTime &&
         found->second->lastClockingOutputEpoch ==
             context->observedRegionEpoch) ||
        !(watch.due ||
          commitImpliesEvent(edge, watch.pulsed, watchesReal(context, entry),
                             watch.before, readEntry(context, entry))))
      continue;
    std::fprintf(stderr,
                 "talos: internal error: at time %" PRIu64
                 " a <= to signal %" PRIu32
                 " made a clocking event that was not recorded\n",
                 context->schedulerTime, staticState);
    context->wakeupCheck->reported = true;
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
    return false;
  }
  return true;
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
  // IEEE 1800-2023 9.2.3, 20.2: $finish ends normal scheduling immediately;
  // any ready bit left in the interrupted time slot will not run.
  if (!plan || !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) ||
      context->schedulerRunningFinals ||
      context->schedulerFinishRequested.load(std::memory_order_relaxed))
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

static bool reportNBARoot(talos_rt_context *context, uint32_t state,
                          const char *what) {
  std::fprintf(stderr,
               "talos: internal error: at time %" PRIu64 " signal %" PRIu32
               " %s\n",
               context->schedulerTime, state, what);
  context->wakeupCheck->reported = true;
  context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
  return false;
}

bool talos_rt_check_nba_roots_unlocked(
    talos_rt_context *context, const talos_rt_native_schedule_plan *plan) {
  if (!plan->nba_generated_roots)
    return true;
  const auto *bridge = plan->nba_ordered_bridge;
  for (uint32_t i = 0; i != plan->nba_root_count; ++i) {
    const auto &root = plan->nba_roots[i];
    if (plan->nba_generated_roots[i])
      continue;
    if (root.generated_accumulator || root.generated_slot_count ||
        (bridge && bridge->roots && bridge->roots[i]))
      return reportNBARoot(context, root.static_state,
                           "has a generated NBA capture marked runtime-only");
    if (unreportedPaths(plan, root.static_state) &
        (TALOS_RT_UNREPORTED_BATCH | TALOS_RT_UNREPORTED_ORDERED))
      return reportNBARoot(context, root.static_state,
                           "has a generated NBA commit marked runtime-only");
  }
  return true;
}

extern "C" void talos_rt_v1_static_nba_check_batch(talos_rt_context *context,
                                                   uint32_t word,
                                                   uint64_t roots) {
  // The generated batch is about to consume precisely these dirty bits.
  // A runtime accumulator still needs its bit for the canonical barrier
  // (IEEE 1800-2023 4.6(b), 10.4.2).
  if (!context || !context->wakeupCheck ||
      !context->staticNBAAccumulatorsPending)
    return;
  while (roots) {
    uint64_t root = uint64_t{word} * 64 + __builtin_ctzll(roots);
    if (root < context->staticNBAAccumulators.size() &&
        context->staticNBAAccumulators[root].valid) {
      reportNBARoot(context, context->nativeScheduleNBARoots[root].static_state,
                    "has a pending runtime NBA in a generated batch");
      return;
    }
    roots &= roots - 1;
  }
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
    const bool sameZero =
        edge == TALOS_RT_WAIT_EDGE_CHANGE &&
        watchesReal(context, {id, edge, static_cast<uint32_t>(width)}) &&
        isRealZero(before->second) && isRealZero(now);
    if (!first && !seen && !sameZero && impliesEvent(edge, before->second, now)) {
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

/// Whether generated code reports each write of the signals that no wait record
/// names: the clocks of clocking blocks, of waits that count events, and of
/// covergroups and sampled values. A clocking event can leave the value as it
/// was, or be the second one of its time slot, so checkClockingEvents doesn't
/// see each loss.
static bool checkEventIndexes(talos_rt_context *context) {
  const auto *plan = context->nativeSchedulePlan;
  if (!plan || context->nativeScheduleDeoptimized ||
      !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL))
    return true;
  auto check = [&](const SignalSubscriptionBucketKey &key, bool change,
                   const char *what) {
    if (key.kind != TALOS_RT_STABLE_HANDLE_STATIC)
      return true;
    const char *path = unreportedWrite(context, key.id, change);
    if (path)
      std::fprintf(stderr,
                   "talos: internal error: at time %" PRIu64
                   " %s signal %" PRIu32 ", %s\n",
                   context->schedulerTime, what, key.id, path);
    return path == nullptr;
  };
  if (context->clockOccurrences)
    for (const auto &[key, bucket] :
         context->clockOccurrences->subscriptionBuckets)
      for (const ClockOccurrenceBucketEntry &entry : bucket)
        if (!check(key, talos_rt_is_change_wait(entry.subscription->edge),
                   entry.subscription->waiterToken
                       ? "a wait counts the events of"
                       : "a clocking block has the clock"))
          return false;
  if (context->exactEvents)
    for (const auto &[key, bucket] : context->exactEvents->subscriptionBuckets)
      for (const ExactEventBucketEntry &entry : bucket) {
        auto *record = reinterpret_cast<talos_rt_computed_wait_record_v1 *>(
            entry.clause->registration->eventPlan.data());
        const auto *clauses =
            talos::process::computedWaitSpan<talos_rt_computed_clause_v1>(
                record, record->clauses_offset, record->clause_count);
        if (!check(key,
                   clauses[entry.clause->clauseIndex].edge ==
                       TALOS_RT_WAIT_EDGE_CHANGE,
                   "a sampling event reads"))
          return false;
      }
  return true;
}

bool talos_rt_check_wakeups_unlocked(talos_rt_context *context) {
  // One report is enough: a generated clock loop can run on for some slots.
  if (context->wakeupCheck->reported)
    return false;
  // The slot goes on after the cold part of a generated body has run, and
  // $finish aborts the interrupted slot before remaining waiters run (9.2.3).
  if (context->nativeScheduleCheckpointCallback ||
      context->schedulerRunningFinals ||
      context->schedulerFinishRequested.load(std::memory_order_relaxed))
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
    // A null virtual interface or handle selects nothing to wait for. An
    // empty container without storage has the token 0, and nothing can fill
    // it when its variable isn't watched as well (IEEE 1800-2023 7.10).
    bool watches = false;
    for (uint32_t index = 0; index != wait->count; ++index) {
      const auto &entry = waitEntries(wait)[index];
      watches |= entry.stable_id != UINT64_MAX &&
                 (entry.reserved != TALOS_RT_WAIT_WIDTH_MANAGED ||
                  entry.stable_id != 0);
    }
    if (!subscribed && !generated && watches)
      return fail(logical, "waits for a signal that nobody reports to it");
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
    // The runtime serves this wait, so generated code has to report the writes.
    // Those of a design task are looked at when they begin.
    if (process && alias == end)
      for (const auto &subscription : scheduled.signalSubscriptions)
        if (const char *path = subscription
                                   ? unreportedWrite(context, *subscription)
                                   : nullptr) {
          const std::string what =
              "is woken by the runtime for a signal, " + std::string(path);
          return fail(logical, what.c_str());
        }
    auto found = context->wakeupCheck->asleep.find(logical);
    if (!comparable(wait) || found == context->wakeupCheck->asleep.end() ||
        found->second.size() != wait->count)
      return;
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
      const auto &entry = waitEntries(wait)[index];
      const auto &before = found->second[index];
      // A wide change wait often keeps exactly its previous snapshot.
      // Compare both planes in place. A 64-bit value may need string
      // normalization, so leave it to readEntry.
      if (talos_rt_is_change_wait(entry.edge) && entry.reserved != 64 &&
          entry.reserved == before.size() && !before.empty() &&
          visitPackedBits(context, entry.stable_id, entry.reserved,
                          entry.edge == TALOS_RT_WAIT_CHANGE_TO_BITS,
                          [&](size_t bit, WatchedBit value) {
                            return value == before[bit];
                          }))
        continue;
      std::vector<WatchedBit> now = readEntry(context, entry);
      std::vector<WatchedBit> read = now;
      if (inputs)
        ignoreUnreadBits(*inputs, waitEntries(wait)[index],
                         found->second[index], read);
      const auto edge = waitEntries(wait)[index].edge;
      // The two zeros of a real are equal. All bits decide here: a value that
      // differs from zero in a bit that nothing reads is no zero. A wait that
      // observes real bits ($realtobits or continuous real copy) must wake.
      const bool sameZero = edge == TALOS_RT_WAIT_EDGE_CHANGE &&
                            (wait->flags & TALOS_RT_WAIT_REAL_BITS) == 0 &&
                            watchesReal(context, waitEntries(wait)[index]) &&
                            isRealZero(found->second[index]) && isRealZero(now);
      if (!sameZero && impliesEvent(edge, found->second[index], read))
        return fail(logical, "sleeps through a change it waits for");
      found->second[index] = std::move(now);
    }
  };
  forEachWaiter(context, check);
  // The class of each wait, taken anew from its record, and the count of the
  // waits that are not proven, on which the compiled commits rely.
  uint64_t unproven = 0;
  const bool planned = context->nativeSchedulePlan != nullptr;
  for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
    // A process that has ended waits for nothing, and its entry stays for a
    // while.
    if (task.terminated)
      continue;
    unproven += task.unprovenWait;
    if (!planned || !task.started)
      continue;
    // A process that has suspended itself (9.7) waits for nothing. The class of
    // its last wait stays until the next one begins.
    if (task.explicitlySuspended && task.suspendKind == TALOS_RT_SUSPEND_NONE)
      continue;
    const bool proven =
        designWaitProven(context, task.suspendKind, designTaskWait(task));
    if (!proven && !task.unprovenWait)
      fail(task.id, "counts as served by the compiled schedule, and isn't");
    if (proven && task.unprovenWait)
      fail(task.id, "is served by the compiled schedule, and doesn't count as "
                    "such");
    // The compiled schedule can have changed since the wait began.
    if (!task.explicitlySuspended && !signalWaitWoken(task)) {
      talos_rt_check_design_wait_unlocked(context, task);
      sound &= !context->wakeupCheck->reported;
    }
  }
  // A process that runs keeps the class of the wait that it left.
  for (const auto *scope = context->runningDesignTasks; scope;
       scope = scope->outer)
    unproven += scope->task.unprovenWait;
  if (unproven != context->unprovenDesignTasks)
    fail(0, "is missing in the count of waits that the compiled schedule "
            "does not serve, or counts twice");
  // Generated code tests these flags in place of the whole environment, so a
  // wait that begins later would go unseen (9.4.2).
  auto raised = [](const uint32_t *flag) { return flag && *flag; };
  if (planned && hasDesignTask(context) &&
      (raised(context->nativeSchedulePlan->specialization_fast) ||
       raised(context->nativeStateSpecializationFast)))
    fail(0, "is hidden from compiled code, which counts on having no design "
            "task");
  sound &= checkClockingEvents(context) && checkEventIndexes(context);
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

extern "C" void talos_rt_v1_context_note_reals(talos_rt_context *context,
                                               uint64_t handle,
                                               uint32_t bitWidth,
                                               uint64_t count) {
  ContextMutexLock lock(context);
  talos_rt_stable_handle_v1 decoded;
  if (context->wakeupCheck && talos_rt_stable_handle_decode(handle, &decoded) &&
      decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC && decoded.offset >= 0)
    context->wakeupCheck->reals[decoded.id].push_back(
        {static_cast<uint64_t>(decoded.offset), bitWidth, count});
}

extern "C" void talos_rt_v1_context_note_nba_capture(
    talos_rt_context *context, uint64_t baseHandle, uint64_t baseWidth,
    int64_t low, uint32_t valid, uint32_t region, uint64_t bitWidth,
    const uint8_t *value, const uint8_t *unknown) {
  ContextMutexLock lock(context);
  talos_rt_stable_handle_v1 decoded;
  const int64_t limit = static_cast<int64_t>(baseWidth);
  const int64_t width = static_cast<int64_t>(bitWidth);
  if (!context->wakeupCheck || !valid || low >= limit || low <= -width ||
      !talos_rt_stable_handle_decode(baseHandle, &decoded) ||
      decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC)
    return;
  if (region == UINT32_MAX)
    region = talos_rt_commit_region(
        context->activeHomeRegion == UINT32_MAX
            ? static_cast<uint32_t>(TALOS_RT_REGION_ACTIVE)
            : context->activeHomeRegion);
  // The bits beside the selected part take no value (11.5.1).
  const int64_t skipped = std::max<int64_t>(0, -low);
  const int64_t end = std::min(width, limit - low);
  noteCapture(context, decoded.id, decoded.offset + low + skipped,
              end - skipped, region, value, unknown, skipped);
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

extern "C" void talos_rt_v1_context_note_nba_end(talos_rt_context *context,
                                                 uint32_t region) {
  ContextMutexLock lock(context);
  if (!context->wakeupCheck)
    return;
  auto &captures = context->wakeupCheck->captures;
  captures.erase(captures.lower_bound({region, 0}),
                 captures.upper_bound({region, UINT32_MAX}));
}

/// Runs one commit of the queue of <=, whose update is not merged with another,
/// and looks for a design task that it should have woken.
template <typename Commit>
static talos_rt_status commitChecked(talos_rt_context *context, uint32_t root,
                                     Commit &&commit) {
  if (!context || !context->wakeupCheck ||
      root >= context->nativeScheduleNBARootCount)
    return commit();
  WakeupCheckCommit check(context, root, WakeupCheckCommit::kOneUpdate);
  const talos_rt_status status = commit();
  if (status == TALOS_RT_OK && !check.finish())
    return context->schedulerStatus;
  return status;
}

extern "C" talos_rt_status talos_rt_v1_static_nba_commit_ordered_checked(
    talos_rt_context *context, uint32_t root, int64_t offset, uint64_t width,
    uint64_t value, uint64_t unknown) {
  return commitChecked(context, root, [&] {
    return talos_rt_v1_static_nba_commit_ordered(context, root, offset, width,
                                                 value, unknown);
  });
}

extern "C" talos_rt_status talos_rt_v1_static_nba_commit_wide_ordered_checked(
    talos_rt_context *context, uint32_t root, uint64_t width,
    const void *records, uint32_t available) {
  return commitChecked(context, root, [&] {
    return talos_rt_v1_static_nba_commit_wide_ordered(context, root, width,
                                                      records, available);
  });
}
