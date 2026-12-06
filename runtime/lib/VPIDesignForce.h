//===- VPIDesignForce.h - Force and release of VPI net selections --*- C++ -*-===//

#ifndef TALOS_RUNTIME_VPI_DESIGN_FORCE_H
#define TALOS_RUNTIME_VPI_DESIGN_FORCE_H

#include "talos/Runtime/Runtime.h"

talos_rt_status talos_rt_force_design_slice(talos_rt_context *context,
                                            talos_rt_design_cursor_v1 cursor,
                                            uint64_t bitOffset,
                                            uint64_t bitWidth,
                                            const uint64_t *value,
                                            const uint64_t *unknown);
talos_rt_status talos_rt_release_design_slice(talos_rt_context *context,
                                              talos_rt_design_cursor_v1 cursor,
                                              uint64_t bitOffset,
                                              uint64_t bitWidth);

#endif
