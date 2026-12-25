// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O0 --vpi=full %t/design.sv %t/plugin.so -o %t/O0
// RUN: %t/O0 | FileCheck %s --match-full-lines
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/O3
// RUN: %t/O3 | FileCheck %s --match-full-lines

// Generated code has captured both assignments when the watch starts, and a
// deferred assertion hands the time step to the runtime. Both updates take place
// before the block that waits for the variable runs, so it runs once (IEEE
// 1800-2023 10.4.2). It ran in between, at the first value, too.

// CHECK: early 00
// CHECK-NEXT: a=f9
// CHECK-NEXT: a=f5
// CHECK-NEXT: wake f5
// CHECK-NEXT: past f5

//--- design.sv
module top;
  bit s, go, x, q, u, v, seen, clk, kick;
  bit [7:0] a;
  bit [1:0] cmd;
  always_comb begin x=0; if (s) x=1; u=q ^ go; end
  always_comb begin q=0; if (s) q=1; v=x; seen=go; end
  always #2 clk = ~clk;
  always @(posedge clk) begin
    a <= 8'hf9;
    assert #0 (1) else $display("no");
  end
  always @(posedge kick) a[3:0] <= 5;
  always @(a) $display("wake %h", a);
  initial begin
    #2 go = 1;
    #0 kick = 1;
    #0 cmd = 3;
    #0 $display("early %h", a);
    #1 $display("past %h", a);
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
