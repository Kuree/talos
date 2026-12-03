// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34: a put on a driven net holds until one of its drivers
// changes value. With the held puts on u1.sum and s1 in place, the runtime
// runs this design's clock edges, and the port connections that copy clk into
// u0 and u1 are runtime processes of the edge's Active region (23.3.3). The
// $past in st's block stops the generated activation at a checkpoint, and its
// continuation finishes the edge. It must not commit the edge's nonblocking
// updates before those port processes run (4.4.2, 4.5): u0's flops then
// sample s0 = (x + y) ^ acc before x, y and acc update, so q0 at 330 holds
// s0 from 320.
// CHECK: t=320 q0=b6 q1=6f s0=bd s1=6f st=01
// CHECK-NEXT: t=330 q0=bd q1=6f s0=82 s1=6f st=01
// CHECK-NEXT: t=340 q0=82 q1=6f s0=af s1=6f st=02

//--- design.sv
module leaf #(parameter logic [7:0] K = 1) (
    input logic clk, input logic rst,
    input logic [7:0] a, input wire [7:0] b,
    output logic [7:0] q, output wire [7:0] s);
  logic [7:0] acc;
  wire [7:0] sum = a + b;
  logic [7:0] mix;
  assign s = sum ^ acc;
  always_comb mix = (sum << 1) ^ (acc >> 2) ^ K;
  always_ff @(posedge clk)
    if (rst) acc <= K;
    else acc <= acc + mix;
  always_ff @(posedge clk)
    if (rst) q <= ~K;
    else q <= s;
endmodule

module top;
  logic clk = 0;
  logic rst = 1;
  logic [7:0] x, y;
  wire [7:0] s0, s1;
  logic [7:0] q0, q1, st = 0;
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
  leaf #(.K(8'h11)) u0(.clk, .rst, .a(x), .b(y), .q(q0), .s(s0));
  leaf #(.K(8'h22)) u1(.clk, .rst, .a(q0), .b(s0), .q(q1), .s(s1));
  always @(posedge clk) if (!rst && $past(q1) == q1) st <= st + 1;
  always @(negedge clk)
    if ($time >= 320)
      $display("t=%0t q0=%h q1=%h s0=%h s1=%h st=%h", $time, q0, q1, s0, s1,
               st);
  initial #343 $finish;
endmodule

//--- plugin.c
#include "vpi_user.h"

static void put(const char *name, PLI_INT32 aval, PLI_INT32 bval,
                PLI_UINT32 delay) {
  s_vpi_vecval vector = {aval, bval};
  s_vpi_value value = {vpiVectorVal};
  value.value.vector = &vector;
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value,
                delay ? &time : 0, delay ? vpiInertialDelay : vpiNoDelay);
}

static PLI_INT32 putSum(p_cb_data data) {
  (void)data;
  put("top.u1.sum", 0x26, 0x23, 0);
  return 0;
}

static PLI_INT32 putS1(p_cb_data data) {
  (void)data;
  put("top.s1", 0x6f, 0, 1);
  return 0;
}

static void after(PLI_UINT32 delay, PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {cbAfterDelay, routine, 0, &time, 0, 0, 0};
  vpi_register_cb(&callback);
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  after(168, putSum);
  after(306, putS1);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
