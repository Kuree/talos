//===- VPIGateDelays.h - Delays VPI gives gates without delays -*- C++ -*-===//
#ifndef TALOS_RUNTIME_LIB_VPIGATEDELAYS_H
#define TALOS_RUNTIME_LIB_VPIGATEDELAYS_H

#include "RuntimeInternal.h"

#include <array>
#include <cstdint>

// Give VPI-writable gate `codeUnit`, which has no delay cells, the rise, fall
// and turn-off delays VPI set (IEEE 1800-2023 38.32), and move the processes
// that drive it to bytecode. INVALID_ARGUMENT names no such gate.
talos_rt_status
talos_rt_vpi_gate_set_delays_unlocked(talos_rt_context *context,
                                      uint64_t codeUnit,
                                      const std::array<uint64_t, 3> &delays);
// A value change callback is about to watch state bits [offset, offset +
// width). Move to bytecode the bodies that publish any of them before a site
// drive in the same activation (the exposure records of
// talos_rt_v1_vpi_bind_gate_sites): the callback may give that site's gate
// delays (IEEE 1800-2023 38.36.1, 38.32), which only bytecode checks at each
// drive. Changes nothing unless it returns OK.
talos_rt_status talos_rt_vpi_gate_watch_unlocked(talos_rt_context *context,
                                                 uint64_t offset,
                                                 uint64_t width);
// Move a process just scheduled, or just bound to its AOT actor slot, to
// bytecode when its body is one the runtime moved. Until it moves one, the
// scheduler pays a load.
talos_rt_status
talos_rt_vpi_gate_bind_moved_process_unlocked(talos_rt_context *context,
                                              ScheduledProcess &scheduled);
inline talos_rt_status
talos_rt_vpi_gate_bind_process_unlocked(talos_rt_context *context,
                                        ScheduledProcess &scheduled) {
  return context->vpiGateDelays
             ? talos_rt_vpi_gate_bind_moved_process_unlocked(context, scheduled)
             : TALOS_RT_OK;
}
// Deoptimize an installed native plan whose code drives a gate VPI gave
// delays and that cannot hand single owners to their source processes.
void talos_rt_vpi_gate_route_unlocked(talos_rt_context *context);
// Whether a moved AOT actor writes `root`, or has an unknown footprint: the
// owners that run it stay on their source route.
inline bool talos_rt_vpi_gate_root_written(const talos_rt_context *context,
                                           uint32_t root) {
  return context->vpiGateDelays &&
         context->vpiGateDelays->writtenRoots.count(root);
}
inline bool talos_rt_vpi_gate_unscoped_writer(const talos_rt_context *context) {
  return context->vpiGateDelays && context->vpiGateDelays->unscopedWriter;
}
// Under signal diagnostics, name the routes the delay writes to gates took
// when they were applied, joined by '+': runtime (no native plan runs, or it
// has deoptimized), pin (no plan code drives a written gate, so moving its
// processes is enough), per-owner (the plan transfers the owners that run
// moved processes) or deopt (the plan leaves for the runtime scheduler).
// `deoptimized` reports apart whether the plan deoptimized, for any reason.
// `site_stores` counts the visits of written sites' drives that took the
// inertial path (VPIGateDelayState::siteStores), not the transitions they
// scheduled, and `unwritten_bytecode_stores` the drives of gates without
// delays that ran on bytecode.
void talos_rt_vpi_gate_report_unlocked(const talos_rt_context *context);
// Leave an installed native plan for the runtime scheduler at its next
// boundary (ProcessAOT.cpp).
void talos_rt_request_native_deopt_unlocked(talos_rt_context *context);

#endif
