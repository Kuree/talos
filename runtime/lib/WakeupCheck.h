//===- WakeupCheck.h - Every wait has one deliverer -------------*- C++ -*-===//
#ifndef TALOS_RUNTIME_LIB_WAKEUPCHECK_H
#define TALOS_RUNTIME_LIB_WAKEUPCHECK_H

#include "talos/Runtime/Runtime.h"

#include "RuntimeInternal.h"

#include <cstdint>
#include <tuple>
#include <unordered_map>
#include <vector>

// All require context->wakeupCheck (--debug-check-wakeups).
// A process went to sleep on `wait`: remember what it watches.
void talos_rt_note_sleep_unlocked(talos_rt_context *context, uint64_t logical,
                                  uint32_t suspendKind,
                                  const talos_rt_wait_record_v1 *wait);
// A design task begins `wait`, which the runtime serves. It is an error if the
// installed plan lists no event for an entry of a plain wait, or if generated
// code can change what the wait watches without a report, whether or not it
// does so during the wait (1800-2023 9.4.2). A wait with a condition or for a
// computed value is checked for the second only, by its subscriptions.
void talos_rt_check_design_wait_unlocked(talos_rt_context *context,
                                         const ScheduledDesignTask &task);

// An assignment by <= to bits of the static signal `staticState`, which
// `region` commits, is captured. `value` begins at bit `source`.
void talos_rt_note_capture_unlocked(talos_rt_context *context,
                                    uint32_t staticState, int64_t offset,
                                    uint64_t width, uint32_t region,
                                    const uint8_t *value,
                                    const uint8_t *unknown, uint64_t source);

// `region` commits its pending assignments of one root by <=. While this
// lives, it remembers which design tasks wait for the event that the update is,
// also where the value has changed and changed back; finish() reports one that
// the commit has not woken.
class WakeupCheckCommit {
public:
  /// In place of a region: the commit makes one update, merged with no other.
  static constexpr uint32_t kOneUpdate = UINT32_MAX;
  WakeupCheckCommit(talos_rt_context *context, uint32_t root, uint32_t region);
  bool finish();

private:
  template <typename IsDue>
  void watchClocks(const std::vector<uint64_t> &pulsed, const IsDue &isDue);
  struct Watch {
    uint64_t task;
    uint32_t entry;
    // The value changed in between by the mask of the commit; the captures make
    // an event of the entry.
    bool pulsed, due;
    std::vector<WakeupCheck::Bit> before;
  };
  struct ClockWatch {
    std::tuple<uint64_t, uint64_t, uint32_t> clock;
    bool pulsed, due;
    uint64_t events;
    std::vector<WakeupCheck::Bit> before;
  };
  talos_rt_context *context;
  uint32_t staticState = 0;
  std::vector<Watch> watches;
  std::vector<ClockWatch> clocks;
};

// The time slot is over: report every waiter without exactly one deliverer and
// every lost wake-up, set the scheduler status and return false on any.
bool talos_rt_check_wakeups_unlocked(talos_rt_context *context);

// A clock loop no longer writes the copies of its clocks. The processes that
// forward a clock sleep on from the value that their copy has.
void talos_rt_end_clock_copies_unlocked(talos_rt_context *context);

// A write that wakes nobody on purpose (vpiPropagateOff, 38.35): while this
// lives, what the write changes counts as seen by the processes that wait, and
// is no clocking event.
class WakeupCheckSilentWrite {
public:
  WakeupCheckSilentWrite(talos_rt_context *context, bool silent);
  ~WakeupCheckSilentWrite();
  WakeupCheckSilentWrite(const WakeupCheckSilentWrite &) = delete;
  WakeupCheckSilentWrite &operator=(const WakeupCheckSilentWrite &) = delete;

private:
  using Values = std::vector<std::vector<WakeupCheck::Bit>>;
  std::unordered_map<uint64_t, Values> readSleepers() const;

  talos_rt_context *context;
  std::unordered_map<uint64_t, Values> before;
  WakeupCheck::ClockingEvents eventsBefore;
};

// A subscription is about to run `process` for a change that generated fanout
// has published as well. That is an error if fanout owns the wait.
void talos_rt_check_runtime_wake_unlocked(talos_rt_context *context,
                                          const ScheduledProcess &process);

// A change of the static signal `staticState` is about to reach only the waits
// that have a row in the plan. That is an error if the signal has a
// subscription, which this change would not wake (IEEE 1800-2023 9.4.2).
void talos_rt_check_rows_suffice_unlocked(talos_rt_context *context,
                                          uint32_t staticState);

// A drain before an NBA commit returns to the coordinator beneath it, for the
// ready Active activations of generated bodies.
void talos_rt_note_return_for_active_unlocked(talos_rt_context *context);
// The coordinator drains again. It is an error if this has gone on for a
// million returns, in which it has run none of the activations that the
// previous drain returned for, or made them ready again, and the runtime has
// run nothing: the two would call each other forever.
void talos_rt_check_active_consumed_unlocked(talos_rt_context *context);

// The scheduler is about to select, promote or commit. A direct wait has one
// record of its wake, the ready bit, and the scheduler has to know of it. Sets
// the scheduler status and returns false if a process has another record, a bit
// belongs to no process that waits there, or the scheduler does not know.
bool talos_rt_check_ready_bits_unlocked(talos_rt_context *context);

// An accumulator of the runtime holds an update that no barrier will find, as
// its variable is not in the index of pending updates.
bool talos_rt_check_nba_index_unlocked(talos_rt_context *context);

// The runtime has taken the rest of the time step over. Nothing that generated
// code has captured may be left outside of its queue (IEEE 1800-2023 4.6(b)).
talos_rt_status
talos_rt_check_captures_queued_unlocked(talos_rt_context *context);

// Generated code is about to commit the NBAs of `region` itself. An update that
// has to keep its place in the queue of the runtime must have ended that
// (IEEE 1800-2023 4.6(b)).
talos_rt_status talos_rt_check_commit_order_unlocked(talos_rt_context *context,
                                                     uint32_t region);

#endif
