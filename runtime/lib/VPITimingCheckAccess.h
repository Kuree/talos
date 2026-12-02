//===- VPITimingCheckAccess.h - Runtime timing-check inventory --*- C++ -*-===//

#ifndef TALOS_RUNTIME_VPITIMINGCHECKACCESS_H
#define TALOS_RUNTIME_VPITIMINGCHECKACCESS_H

#include "talos/Runtime/Runtime.h"
#include <optional>

std::optional<uint16_t>
talos_rt_cached_vpi_timing_check_flags(const talos_rt_context *,
                                       talos_rt_design_cursor_v1) noexcept;

#endif
