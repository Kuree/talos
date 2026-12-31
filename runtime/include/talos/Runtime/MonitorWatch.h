//===- MonitorWatch.h - Limit of a monitor without subscriptions -*- C -*-===//

#ifndef TALOS_RUNTIME_MONITORWATCH_H
#define TALOS_RUNTIME_MONITORWATCH_H

// Bound the work on each quiet edge across all monitors. Additional
// arguments use ordinary subscriptions (IEEE 1800-2023 21.2.3).
#define TALOS_RT_MAX_MONITOR_WATCH_WORDS 96

// An observer that keeps a selector in a private cell for the following
// strength observer. An unchanged selector remains available for display.
#define TALOS_RT_OBSERVER_MONITOR_INDEX (UINT32_C(1) << 6)

#endif // TALOS_RUNTIME_MONITORWATCH_H
