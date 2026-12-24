//===- WakeupCheck.h - Every wait has one deliverer -------------*- C++ -*-===//
#ifndef TALOS_RUNTIME_LIB_WAKEUPCHECK_H
#define TALOS_RUNTIME_LIB_WAKEUPCHECK_H

#include "talos/Runtime/Runtime.h"

#include "RuntimeInternal.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

// Both require context->wakeupCheck (--debug-check-wakeups).
// A process went to sleep on `wait`: remember what it watches.
void talos_rt_note_sleep_unlocked(talos_rt_context *context, uint64_t logical,
                                  uint32_t suspendKind,
                                  const talos_rt_wait_record_v1 *wait);
// The time slot is over: report every waiter without exactly one deliverer and
// every lost wake-up, set the scheduler status and return false on any.
bool talos_rt_check_wakeups_unlocked(talos_rt_context *context);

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

// Whether generated fanout delivers the wake-up of the process's signal wait.
bool talos_rt_generated_wait_unlocked(const talos_rt_context *context,
                                      const ScheduledProcess &process);
// Whether the next publication gives the process's signal wait a runtime
// subscription if generated fanout cannot deliver it then.
bool talos_rt_restores_wait_unlocked(const talos_rt_context *context,
                                     const ScheduledProcess &process);

#endif
