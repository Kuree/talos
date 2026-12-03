// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 9.2.1: an initial procedure executes once and its activity
// ceases when its statement finishes. The force at t=21 (38.34, vpiForceFlag)
// hands the generated schedule to the runtime, which runs `initial #22 rst =
// 0` to its end. The finished procedure must leave no wake at 22 in the
// generated schedule: the next checkpoint found that deadline due for an
// empty slot and ended the run with status 12 (invalid continuation). The
// context import keeps cz's process on the runtime calendar (35.5.3).
// CHECK: t=10 q0=ee s0=03 cz=12
// CHECK-NEXT: t=20 q0=ee s0=03 cz=12
// CHECK-NEXT: t=30 q0=b2 s0=04 cz=18
// CHECK-NEXT: t=40 q0=b2 s0=0f cz=5a
// CHECK-NEXT: t=50 q0=b2 s0=10 cz=60
// CHECK-NEXT: t=60 q0=b2 s0=1f cz=ba

//--- design.sv
module top;
  import "DPI-C" context function int f(input int arg);
  logic clk = 0;
  logic rst = 1;
  logic [7:0] x, y, q0, cz;
  wire [7:0] s0 = x + y;
  always #5 clk = !clk;
  initial #22 rst = 0;
  always_ff @(posedge clk)
    if (rst) begin
      x <= 8'h01;
      y <= 8'h02;
    end else begin
      x <= x + 8'h03;
      y <= y ^ {x[6:0], x[7]};
    end
  always_ff @(posedge clk)
    if (rst) q0 <= 8'hee;
    else q0 <= s0;
  always_comb cz = s0 + 8'(f(32'(s0)));
  always @(negedge clk)
    if ($time <= 60)
      $display("t=%0t q0=%h s0=%h cz=%h", $time, q0, s0, cz);
  initial #63 $finish;
endmodule

//--- plugin.c
#include "vpi_user.h"
static PLI_INT32 forceQ(p_cb_data data) {
  (void)data;
  s_vpi_vecval vector = {0xb2, 0};
  s_vpi_value value = {vpiVectorVal};
  value.value.vector = &vector;
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)"top.q0", 0), &value, 0,
                vpiForceFlag);
  return 0;
}
static PLI_INT32 start(p_cb_data data) {
  (void)data;
  s_vpi_time time = {vpiSimTime, 0, 21, 0};
  s_cb_data callback = {cbAfterDelay, forceQ, 0, &time, 0, 0, 0};
  vpi_register_cb(&callback);
  return 0;
}
static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  vpi_register_cb(&callback);
}
void (*vlog_startup_routines[])(void) = {startup, 0};

int f(int arg) { return (arg * 5) & 0xff; }
