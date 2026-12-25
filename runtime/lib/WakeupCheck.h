//===- WakeupCheck.h - Every wait has one deliverer -------------*- C++ -*-===//
#ifndef TALOS_RUNTIME_LIB_WAKEUPCHECK_H
#define TALOS_RUNTIME_LIB_WAKEUPCHECK_H

#include "talos/Runtime/Runtime.h"

#include "RuntimeInternal.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

// All require context->wakeupCheck (--debug-check-wakeups).
// A process went to sleep on `wait`: remember what it watches.
void talos_rt_note_sleep_unlocked(talos_rt_context *context, uint64_t logical,
                                  uint32_t suspendKind,
                                  const talos_rt_wait_record_v1 *wait);
// The time slot is over: report every waiter without exactly one deliverer and
// every lost wake-up, set the scheduler status and return false on any.
bool talos_rt_check_wakeups_unlocked(talos_rt_context *context);

// A clock loop no longer writes the copies of its clocks. The processes that
// forward a clock sleep on from the value that their copy has.
void talos_rt_end_clock_copies_unlocked(talos_rt_context *context);

// A write that wakes nobody on purpose (vpiPropagateOff, 38.35): while this
// lives, what the write changes counts as seen by the processes that wait.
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
// The coordinator drains again. It is an error if it has run none of the
// activations that the previous drain returned for: the two would call each
// other forever.
void talos_rt_check_active_consumed_unlocked(talos_rt_context *context);

#endif
