// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/app.c -I%resource_dir/include -o %t/app.so
// RUN: talos -O3 --vpi=full %t/tb.sv %t/app.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim 2>&1 | FileCheck %s --check-prefix=DORMANT --implicit-check-not=talos-range-sync
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim +end 2>&1 | FileCheck %s --check-prefix=DORMANT --check-prefix=END --implicit-check-not=talos-range-sync --implicit-check-not=unexpected
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim +idle 2>&1 | FileCheck %s --check-prefix=IDLE --check-prefix=DORMANT --implicit-check-not=talos-range-sync --implicit-check-not=unexpected
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim +rejected 2>&1 | FileCheck %s --check-prefix=REJECTED --check-prefix=DORMANT --implicit-check-not=talos-range-sync --implicit-check-not=unexpected
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim +callback 2>&1 | FileCheck %s --check-prefix=COUNTED --implicit-check-not=unexpected

// After its startup routines a VPI application runs only through a callback it
// registers (IEEE 1800-2023 38.36, lrm-2023.txt:73967), a system task or
// function it registers (38.37, lrm-2023.txt:74525; 36.9.1,
// lrm-2023.txt:65102-65105) or a context import (35.5.3,
// lrm-2023.txt:64303-64308). Until it registers one that can run during the
// simulation run, the generated writers go uncounted: the runtime builds no
// range sync. A cbEndOfSimulation callback runs after the run, a system task
// the design never calls never runs, and a refused registration registers
// nothing (+end, +idle and +rejected, respectively). A cbAfterDelay callback the
// cbStartOfSimulation routine registers runs during it (+callback; a startup
// routine may register only the reasons of 36.10.2, lrm-2023.txt:65196-65202).
// vpi-range-sync-systf.sv counts a system task the design calls, and
// vpi-range-sync-context-import.sv a callback a context import registers.
// IDLE: idle task admitted
// REJECTED: delay callback refused
// DORMANT: end count=05
// END: end callback ran
// COUNTED: talos-range-sync ranged=

//--- tb.sv
module tb;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk;
  logic [7:0] count = 0;
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  initial #50 begin
    $display("end count=%h", count);
    $finish;
  end
endmodule

//--- app.c
#include "vpi_user.h"
#include <string.h>

static PLI_INT32 nothing(p_cb_data data) { return 0; }
static PLI_INT32 end(p_cb_data data) {
  vpi_printf("end callback ran\n");
  return 0;
}
static PLI_INT32 calltf(PLI_BYTE8 *data) {
  vpi_printf("unexpected idle task call\n");
  return 0;
}

static vpiHandle idle;
static PLI_INT32 report_idle(p_cb_data data) {
  vpi_printf(idle ? "idle task admitted\n" : "unexpected idle task refusal\n");
  return 0;
}

// Registers a cbAfterDelay callback, without a time (refused) when `refused`.
static PLI_INT32 start(p_cb_data data) {
  s_vpi_time time = {.type = vpiSimTime, .low = 20};
  s_cb_data delay = {.reason = cbAfterDelay, .cb_rtn = nothing,
                     .time = data->user_data ? 0 : &time};
  vpiHandle registered = vpi_register_cb(&delay);
  if (!registered != !!data->user_data)
    vpi_printf("unexpected registration result\n");
  else if (!registered)
    vpi_printf("delay callback refused\n");
  return 0;
}

static void install(void) {
  s_vpi_vlog_info info;
  if (!vpi_get_vlog_info(&info))
    return;
  for (int i = 0; i < info.argc; ++i) {
    if (!strcmp(info.argv[i], "+end")) {
      s_cb_data data = {.reason = cbEndOfSimulation, .cb_rtn = end};
      if (!vpi_register_cb(&data))
        vpi_printf("unexpected end callback refusal\n");
    } else if (!strcmp(info.argv[i], "+idle")) {
      s_vpi_systf_data data = {.type = vpiSysTask, .tfname = "$idle",
                               .calltf = calltf};
      idle = vpi_register_systf(&data);
      s_cb_data report = {.reason = cbStartOfSimulation, .cb_rtn = report_idle};
      vpi_register_cb(&report);
    } else if (!strcmp(info.argv[i], "+rejected") ||
               !strcmp(info.argv[i], "+callback")) {
      s_cb_data data = {.reason = cbStartOfSimulation, .cb_rtn = start,
                        .user_data = info.argv[i][1] == 'r' ? "r" : 0};
      if (!vpi_register_cb(&data))
        vpi_printf("unexpected start callback refusal\n");
    }
  }
}

void (*vlog_startup_routines[])(void) = {install, 0};
