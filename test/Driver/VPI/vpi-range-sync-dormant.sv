// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/app.c -I%resource_dir/include -o %t/app.so
// RUN: talos -O3 --vpi=full %t/tb.sv %t/app.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim 2>&1 | FileCheck %s --check-prefix=DORMANT --implicit-check-not=talos-range-sync
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim +callback 2>&1 | FileCheck %s --check-prefix=COUNTED
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim +systf 2>&1 | FileCheck %s --check-prefix=COUNTED

// After its startup routines a VPI application runs only through a callback it
// registers (IEEE 1800-2023 38.36, lrm-2023.txt:73967), a system task or
// function it registers (38.37, lrm-2023.txt:74525; 36.9.1,
// lrm-2023.txt:65102-65105) or a context import (35.5.3,
// lrm-2023.txt:64303-64308). Until it registers one, or the design calls a
// context import, nothing can separate the planes and the generated writers
// go uncounted: the runtime builds no range sync.
// DORMANT: end count=05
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
static PLI_INT32 calltf(PLI_BYTE8 *data) { return 0; }

static void install(void) {
  s_vpi_vlog_info info;
  if (!vpi_get_vlog_info(&info))
    return;
  for (int i = 0; i < info.argc; ++i) {
    if (!strcmp(info.argv[i], "+callback")) {
      s_cb_data data = {.reason = cbEndOfSimulation, .cb_rtn = nothing};
      vpi_register_cb(&data);
    } else if (!strcmp(info.argv[i], "+systf")) {
      s_vpi_systf_data data = {.type = vpiSysTask, .tfname = "$idle",
                               .calltf = calltf};
      vpi_register_systf(&data);
    }
  }
}

void (*vlog_startup_routines[])(void) = {install, 0};
