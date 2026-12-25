// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O0 --vpi=full %t/design.sv %t/plugin.so -o %t/O0
// RUN: %t/O0 | FileCheck %s --match-full-lines
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/O3
// RUN: %t/O3 | FileCheck %s --match-full-lines

// The watch starts between two assignments of one process. Both are scheduled
// when the NBA region begins, so both updates take place before the block that
// waits for the variable runs (IEEE 1800-2023 10.4.2). It ran in between.

// CHECK: a=2
// CHECK-NEXT: a=a
// CHECK-NEXT: wake a 0000000000000000000000001
// CHECK-NEXT: past a

//--- design.sv
module top;
  bit clk, t1, t2, h1, h2;
  bit [1:0] cmd;
  bit [3:0] a;
  bit [99:0] b;
  always #2 clk = ~clk;
  always @(posedge clk) begin
    a <= 2;
    cmd = 3;
    a <= 10;
    t1 = ~t1;
  end
  always_comb h1 = t1;
  always @(h1) t2 = ~t2;
  always_comb h2 = t2;
  always @(h2) b <= 1;
  always @(a) $display("wake %h %h", a, b);
  initial #3 begin
    $display("past %h", a);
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
