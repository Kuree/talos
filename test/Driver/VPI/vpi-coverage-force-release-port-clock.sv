// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full --coverage=line %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim --coverage-output=%t/sim.obcov | FileCheck %s

// IEEE 1800-2023 10.6.2, 38.34, 38.36.2: as in
// vpi-lease-force-release-port-clock.sv, v is forced at t=1 and released at
// t=22, and a cbNBASynch callback is pending in the slot at 13. Line coverage
// keeps the runtime's own copy of the state apart from the generated planes
// for the whole run, so nothing rejoins them; the runtime scheduler hands the
// planes back after the release instead. The port u0.clk is a continuous
// assignment from top.clk (23.3.3.2): the hand-back must not bring back its
// value from before the fall at 20, or the rise at 25 is no change and no
// posedge for u0's flop (9.4.2), which then skips one count.
// CHECK: t=10 q=1 v=61
// CHECK-NEXT: t=20 q=2 v=61
// CHECK-NEXT: t=30 q=3 v=62
// CHECK-NEXT: t=40 q=4 v=63

//--- design.sv
module leaf(input logic clk, output logic [7:0] q);
  logic [7:0] c = 0;
  always_ff @(posedge clk) c <= c + 8'd1;
  assign q = c;
endmodule

module top;
  logic clk = 0;
  logic [7:0] v = 0;
  logic [7:0] q0;
  leaf u0(.clk, .q(q0));
  always #5 clk = ~clk;
  always_ff @(posedge clk) v <= v + 8'd1;
  always @(negedge clk) $display("t=%0t q=%0d v=%0d", $time, q0, v);
  initial #40 $finish;
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>

static void put(int value, int flag) {
  s_vpi_value bits = {vpiIntVal, {0}};
  bits.value.integer = value;
  vpi_put_value(vpi_handle_by_name("top.v", 0), &bits, 0, flag);
  assert(!vpi_chk_error(0));
}

static PLI_INT32 nothing(p_cb_data unused) {
  (void)unused;
  return 0;
}

static PLI_INT32 force(p_cb_data unused) {
  (void)unused;
  put(61, vpiForceFlag);
  return 0;
}

static PLI_INT32 watch(p_cb_data unused) {
  (void)unused;
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_cb_data callback = {cbNBASynch, nothing, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
  return 0;
}

static PLI_INT32 release(p_cb_data unused) {
  (void)unused;
  put(0, vpiReleaseFlag);
  return 0;
}

static void after(PLI_UINT32 delay, PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {cbAfterDelay, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static void startup(void) {
  after(1, force);
  after(13, watch);
  after(22, release);
  after(25, nothing);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
