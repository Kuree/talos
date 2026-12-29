// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim 2> %t/diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag

// A cbValueChange callback on s, which follows the NBA update of q, registers
// a cbReadOnlySynch and a cbReadWriteSynch callback for the current slot when
// s becomes 102 at t=15. Both run in that slot, after its NBA events: the
// cbReadWriteSynch in Post-NBA (4.4.3.4, lrm-2023.txt:3634-3635; 38.36.2,
// lrm-2023.txt:74358-74359) and the cbReadOnlySynch in Postponed (4.4.3.10,
// lrm-2023.txt:3666-3668). The design's clock runs in a generated clock loop
// (DIAG) that does not share the runtime's calendar: after the step that
// committed q, it hands the slot back while those points are due, and then goes
// on. The bytecode twin is vpi-sync-value-change-periodic-bytecode.test.
// CHECK: s t=0 s=100
// CHECK-NEXT: s t=5 s=101
// CHECK-NEXT: s t=15 s=102
// CHECK-NEXT: rw t=15 s=102
// CHECK-NEXT: ro t=15 s=102
// CHECK-NEXT: s t=25 s=103
// CHECK-NEXT: s t=35 s=104
// CHECK-NOT: {{.}}
// DIAG: aot_fallbacks=0
// DIAG-SAME: periodic_preparations=2 periodic_clocks_high_water=

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [7:0] q = 0, s;
  always #5 clk = !clk;
  always_ff @(posedge clk) q <= q + 8'd1;
  always_comb s = q + 8'd100;
  initial #42 $finish;
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <stdio.h>

static vpiHandle s;

static unsigned now(void) {
  s_vpi_time time = {vpiSimTime};
  vpi_get_time(0, &time);
  return time.low;
}

static PLI_INT32 synch(p_cb_data data) {
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(s, &value);
  printf("%s t=%u s=%d\n", data->reason == cbReadWriteSynch ? "rw" : "ro",
         now(), value.value.integer);
  return 0;
}

static void at(PLI_INT32 reason) {
  s_vpi_time zero = {vpiSimTime, 0, 0};
  s_cb_data callback = {reason, synch, 0, &zero};
  vpi_register_cb(&callback);
}

static PLI_INT32 changed(p_cb_data data) {
  printf("s t=%u s=%d\n", data->time->low, data->value->value.integer);
  if (data->value->value.integer == 102) {
    at(cbReadOnlySynch);
    at(cbReadWriteSynch);
  }
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  s = vpi_handle_by_name("top.s", 0);
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data callback = {cbValueChange, changed, s, &time, &value};
  vpi_register_cb(&callback);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
