// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/top.sv %t/plugin.so -o %t/top
// RUN: %t/top | FileCheck %s --match-full-lines
// RUN: %t/top +sleep | FileCheck %s --match-full-lines

// A callback for a time at which the design does nothing puts a value into the
// input of processes that generated code serves (IEEE 1800-2023 38.34,
// 38.36.2). They run in that time step, once, and so do those that they wake,
// also when the runtime has to run the step for a process that waits elsewhere.

// CHECK: 12 in=5 sum=11 runs=2
// CHECK-NEXT: 22 in=9 sum=15 runs=3

//--- top.sv
module top;
  bit clk;
  int in, twice, sum, count, runs, idle;
  always #5 clk = ~clk;
  always_comb twice = in + 1;
  always_comb sum = twice + 5;
  always @(sum) runs++;
  always @(posedge clk) count <= count + sum;
  initial if ($test$plusargs("sleep")) fork begin #1000; idle++; end join_none
  initial begin
    #13 $display("%0d in=%0d sum=%0d runs=%0d", 12, in, sum, runs);
    #10 $display("%0d in=%0d sum=%0d runs=%0d", 22, in, sum, runs);
    $finish(0);
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static PLI_INT32 put(p_cb_data data);

static void after(PLI_INT32 delay) {
  s_vpi_time time = {vpiSimTime, 0, delay};
  s_cb_data data = {cbAfterDelay, put, 0, &time};
  vpi_register_cb(&data);
}

static PLI_INT32 put(p_cb_data data) {
  static int next = 5;
  s_vpi_value value = {vpiIntVal};
  value.value.integer = next;
  next += 4;
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)"top.in", 0), &value, 0,
                vpiNoDelay);
  if (next < 13)
    after(10);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  after(12);
  return 0;
}

static void startup(void) {
  s_cb_data data = {cbStartOfSimulation, start};
  vpi_register_cb(&data);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
