// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// cbReadWriteSynch runs in Post-NBA (IEEE 1800-2023 4.4.3.4), after the
// design's NBA updates at a clock edge and before the reactive region set,
// where a program's code runs (24.3.1). At each edge the callback reads the
// always_ff counter q already updated, and r, which the program copies from q
// in the Reactive region, still holding the previous edge's copy. The slot's
// cbReadOnlySynch sees the program's copy.
// CHECK: rw t=5 q=1 r=0
// CHECK-NEXT: ro t=5 q=1 r=1
// CHECK-NEXT: rw t=15 q=2 r=1
// CHECK-NEXT: ro t=15 q=2 r=2

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  int q, r;
  always #5 clk = !clk;
  always_ff @(posedge clk) q <= q + 1;
  initial #22 $finish;
endmodule

program p;
  timeunit 1ns; timeprecision 1ns;
  initial forever @(posedge top.clk) top.r = top.q;
endprogram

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

static PLI_INT32 read_write(p_cb_data data) {
  printf("rw t=%u q=%d r=%d\n", data->time->low, get("top.q"), get("top.r"));
  return 0;
}

static PLI_INT32 read_only(p_cb_data data) {
  printf("ro t=%u q=%d r=%d\n", data->time->low, get("top.q"), get("top.r"));
  return 0;
}

static void startup(void) {
  at(cbReadWriteSynch, 5, read_write);
  at(cbReadOnlySynch, 5, read_only);
  at(cbReadWriteSynch, 15, read_write);
  at(cbReadOnlySynch, 15, read_only);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
