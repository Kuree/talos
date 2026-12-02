// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// A zero-delay vpiInertialDelay put (IEEE 1800-2023 38.34) made from a
// cbReadWriteSynch callback, which runs after the slot's NBA updates
// (Post-NBA, 4.4.3.4), lands later in the same slot, and everything that
// depends on the written variable follows it in that slot: an always_comb
// block, a continuous assignment and a procedure waiting on the always_comb
// result. The design's clock drives an always_ff that copies r at the next
// edge. The callback itself still reads the old value right after the put.
// vpi-put-readwrite-fanout-bytecode.test runs the same checks on bytecode.
// CHECK: c t=0 c=1
// CHECK-NEXT: rw t=5 r=0 q=0
// CHECK-NEXT: after put r=0
// CHECK-NEXT: c t=5 c=8
// CHECK-NEXT: ro t=5 r=7 c=8 w=248 q=0
// CHECK-NEXT: ro t=15 r=7 c=8 w=248 q=7
// CHECK-NEXT: final r=7 c=8 w=248 q=7

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [7:0] r = 0, c, w, q = 0;
  always #5 clk = !clk;
  always_comb c = r + 8'd1;
  assign w = ~r;
  always_ff @(posedge clk) q <= r;
  always @(c) $display("c t=%0t c=%0d", $time, c);
  initial #20 $finish;
  final $display("final r=%0d c=%0d w=%0d q=%0d", r, c, w, q);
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
  printf("ro t=%u r=%d c=%d w=%d q=%d\n", data->time->low, get("top.r"),
         get("top.c"), get("top.w"), get("top.q"));
  return 0;
}

static PLI_INT32 read_write(p_cb_data data) {
  printf("rw t=%u r=%d q=%d\n", data->time->low, get("top.r"), get("top.q"));
  s_vpi_value seven = {vpiIntVal, {0}};
  seven.value.integer = 7;
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  vpi_put_value(vpi_handle_by_name("top.r", 0), &seven, &now,
                vpiInertialDelay);
  assert(!vpi_chk_error(0));
  printf("after put r=%d\n", get("top.r"));
  at(cbReadOnlySynch, 0, read_only);
  return 0;
}

static PLI_INT32 after_delay(p_cb_data unused) {
  (void)unused;
  at(cbReadWriteSynch, 0, read_write);
  return 0;
}

static void startup(void) {
  at(cbAfterDelay, 5, after_delay);
  at(cbReadOnlySynch, 15, read_only);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
