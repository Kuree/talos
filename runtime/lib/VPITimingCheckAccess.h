//===- VPITimingCheckAccess.h - Runtime timing-check inventory --*- C++ -*-===//

#ifndef TALOS_RUNTIME_VPITIMINGCHECKACCESS_H
#define TALOS_RUNTIME_VPITIMINGCHECKACCESS_H

#include "talos/Runtime/Runtime.h"
#include <optional>

std::optional<uint16_t>
talos_rt_cached_vpi_timing_check_flags(const talos_rt_context *,
                                       talos_rt_design_cursor_v1) noexcept;

// The actor and gate share this validated reference in writable images.
std::optional<uint64_t>
talos_rt_cached_vpi_primitive_delay_actor(const talos_rt_context *,
                                          talos_rt_design_cursor_v1) noexcept;
void talos_rt_apply_vpi_primitive_delays(talos_rt_context *, uint64_t codeUnit,
                                         uint64_t &rise, uint64_t &fall,
                                         uint64_t &turnoff);

#endif
