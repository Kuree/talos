// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/app.c -I%resource_dir/include -o %t/app.so
// RUN: talos -O3 --vpi=full %t/tb.sv %t/app.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim 2>&1 | FileCheck %s

// The design calls the system task the application registers, so its calltf
// runs inside a generated writer during the run (IEEE 1800-2023 36.9.1,
// lrm-2023.txt:65102-65105): the runtime counts the generated writers in a
// range sync. vpi-range-sync-dormant.sv leaves a task never called uncounted.
// CHECK: bound task ran
// CHECK-NEXT: tick count=02
// CHECK: talos-range-sync ranged=

//--- tb.sv
module tb;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk;
  logic [7:0] count = 0;
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  initial #20 begin
    $tick;
    $display("tick count=%h", count);
    #10 $finish;
  end
endmodule

//--- app.c
#include "vpi_user.h"
#include <assert.h>

static PLI_INT32 calltf(PLI_BYTE8 *data) {
  vpi_printf("bound task ran\n");
  return 0;
}

static void install(void) {
  s_vpi_systf_data data = {.type = vpiSysTask, .tfname = "$tick",
                           .calltf = calltf};
  assert(vpi_register_systf(&data));
}

void (*vlog_startup_routines[])(void) = {install, 0};
