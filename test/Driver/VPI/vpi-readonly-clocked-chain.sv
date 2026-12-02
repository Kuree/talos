// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// A cbReadOnlySynch callback runs at the end of its time slot (Postponed,
// IEEE 1800-2023 Table 4-1, 38.36.2), after the slot's NBA updates and all
// the work they cause. Each one here reads a clocked chain: an always_ff
// counter, an always_comb block computed from it, and a continuous assignment
// computed from that, so every read sees the edge's settled values. Each
// callback registers the next one a clock period later.
// CHECK: ro t=5 q=1 c=2 w=3
// CHECK-NEXT: ro t=15 q=2 c=4 w=5
// CHECK-NEXT: ro t=25 q=3 c=6 w=7
// CHECK-NEXT: final q=3 c=6 w=7

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [7:0] q = 0, c, w;
  always #5 clk = !clk;
  always_ff @(posedge clk) q <= q + 8'd1;
  always_comb c = q * 8'd2;
  assign w = c + 8'd1;
  initial #30 $finish;
  final $display("final q=%0d c=%0d w=%0d", q, c, w);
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

static PLI_INT32 read_only(p_cb_data data);

static void at(PLI_UINT32 delay) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {cbReadOnlySynch, read_only, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 read_only(p_cb_data data) {
  printf("ro t=%u q=%d c=%d w=%d\n", data->time->low, get("top.q"),
         get("top.c"), get("top.w"));
  if (data->time->low < 25)
    at(10);
  return 0;
}

static void startup(void) { at(5); }
void (*vlog_startup_routines[])(void) = {startup, 0};
