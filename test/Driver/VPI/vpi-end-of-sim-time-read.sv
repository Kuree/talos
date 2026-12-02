// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// A cbAtEndOfSimTime callback runs in Pre-Postponed (IEEE 1800-2023
// Table 4-1), "after execution of nonblocking events, but before entering the
// read-only phase" (38.36.2). At each clock edge it reads the always_ff
// counter's new value and the always_comb result computed from it, and a
// cbReadOnlySynch registered for the same slot runs after it.
// CHECK: end t=5 q=1 c=11
// CHECK-NEXT: ro t=5 q=1
// CHECK-NEXT: end t=15 q=2 c=12
// CHECK-NEXT: ro t=15 q=2
// CHECK-NEXT: final q=2 c=12

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [7:0] q = 0, c;
  always #5 clk = !clk;
  always_ff @(posedge clk) q <= q + 8'd1;
  always_comb c = q + 8'd10;
  initial #20 $finish;
  final $display("final q=%0d c=%0d", q, c);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static int get(const char *name) {
  s_vpi_value value = {vpiIntVal, {0}};
  vpi_get_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value);
  return value.value.integer;
}

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 read_only(p_cb_data data) {
  printf("ro t=%u q=%d\n", data->time->low, get("top.q"));
  return 0;
}

static PLI_INT32 end_time(p_cb_data data) {
  printf("end t=%u q=%d c=%d\n", data->time->low, get("top.q"),
         get("top.c"));
  return 0;
}

static void startup(void) {
  at(cbReadOnlySynch, 5, read_only);
  at(cbAtEndOfSimTime, 5, end_time);
  at(cbAtEndOfSimTime, 15, end_time);
  at(cbReadOnlySynch, 15, read_only);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
