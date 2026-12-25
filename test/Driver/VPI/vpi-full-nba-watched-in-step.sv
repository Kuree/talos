// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/handoff.sv %t/plugin.so -o %t/handoff
// RUN: %t/handoff | FileCheck %s --match-full-lines
// RUN: talos -O3 --vpi=full %t/schedule.sv %t/plugin.so -o %t/schedule
// RUN: %t/schedule | FileCheck %s --match-full-lines

// Generated code has captured the first assignment when the watch makes the
// runtime schedule the second one. They take place in the order of execution,
// also when the design then leaves the generated schedule (handoff.sv), and
// wake the block that waits for the variable once (IEEE 1800-2023 4.6(b),
// 10.4.2). The older value came last, or the block ran twice.

// CHECK: early 00
// CHECK-NEXT: a=f9
// CHECK-NEXT: a=5a
// CHECK-NEXT: past 5a cnt=1

//--- handoff.sv
module top;
  bit s, go, x, q, u, v, seen, clk, trigger, kick;
  bit [7:0] a;
  bit [1:0] cmd;
  int cnt;
  always_comb begin x=0; if (s) x=1; u=q ^ go; end
  always_comb begin q=0; if (s) q=1; v=x; seen=go; end
  always #2 clk = ~clk;
  always @(posedge clk) begin
    a <= 8'hf9;
    trigger = 1;
  end
  always @(a) cnt++;
  always @(posedge trigger) begin
    cmd = 3;
    kick = 1;
  end
  always @(posedge kick) a <= 8'h5a;
  initial begin
    #2;
    #0 go = 1;
    #0 $display("early %h", a);
    #1 $display("past %h cnt=%0d", a, cnt);
    $finish(0);
  end
endmodule

//--- schedule.sv
module top;
  bit s, go, x, q, u, v, seen, clk, trigger, kick;
  bit [7:0] a;
  bit [1:0] cmd;
  int cnt;
  always_comb begin x=0; if (s) x=1; u=q ^ go; end
  always_comb begin q=0; if (s) q=1; v=x; seen=go; end
  always #2 clk = ~clk;
  always @(posedge clk) begin
    a <= 8'hf9;
    trigger = 1;
  end
  always @(a) cnt++;
  always @(posedge trigger) begin
    cmd = 3;
    kick = 1;
  end
  always @(posedge kick) a <= 8'h5a;
  initial begin
    #2;
    #0 $display("early %h", a);
    #1 $display("past %h cnt=%0d", a, cnt);
    $finish(0);
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static vpiHandle target;

static void watch(vpiHandle object, PLI_INT32 (*routine)(p_cb_data)) {
  static s_vpi_time time = {vpiSuppressTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data data = {cbValueChange, routine, object, &time, &value};
  vpi_register_cb(&data);
}

static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("a=%x\n", data->value->value.integer);
  return 0;
}

static PLI_INT32 command(p_cb_data data) {
  if (data->value->value.integer == 3)
    watch(target, changed);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  target = vpi_handle_by_name((PLI_BYTE8 *)"top.a", 0);
  watch(vpi_handle_by_name((PLI_BYTE8 *)"top.cmd", 0), command);
  return 0;
}

static void startup(void) {
  s_cb_data data = {cbStartOfSimulation, start};
  vpi_register_cb(&data);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
