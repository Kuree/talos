// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/before.sv %t/plugin.so -o %t/read
// RUN: %t/read | FileCheck %s --match-full-lines --check-prefix=BEFORE
// RUN: talos -O0 --vpi=full %t/before.sv %t/plugin.so -o %t/full
// RUN: %t/full | FileCheck %s --match-full-lines --check-prefix=BEFORE
// RUN: talos -O3 --vpi=full %t/after.sv %t/plugin.so -o %t/after
// RUN: %t/after | FileCheck %s --match-full-lines --check-prefix=AFTER

// A client watches `cmd`, so that the runtime makes its update, and compiled
// code with a calendar of its own makes those of the other variables. All of
// them take place in the order of the assignments (IEEE 1800-2023 4.6(b),
// 10.4.2): `q` becomes 1 and then 2, and `a` is 0 again after its second
// assignment, although it still held that value when this was executed.
// BEFORE: q=2 changes=1 up=1 down=1 a=00
// BEFORE-NEXT: q=2 changes=2 up=2 down=2 a=00

// A client begins to watch `a` after both of its assignments. It is called at
// each update, before a process that waits for `a` runs (38.36.1).
// AFTER: early 00
// AFTER-NEXT: a=f9
// AFTER-NEXT: a=f5
// AFTER-NEXT: wake f5
// AFTER-NEXT: past f5

//--- before.sv
module top;
  bit clk, wake;
  bit [1:0] cmd;
  bit [7:0] q, a;
  int changes, up, down;
  task nop(); endtask
  always #5 clk = ~clk;
  always @(posedge clk) begin
    q <= 1;
    a <= ~a;
    wake = ~wake;
    cmd <= 1; nop();
  end
  always @(wake) begin
    q <= 2;
    a <= 0;
  end
  always @(q) changes++;
  always @(posedge q[0]) up++;
  always @(negedge q[0]) down++;
  initial begin
    #0;
    repeat (2) begin
      #6 $display("q=%0d changes=%0d up=%0d down=%0d a=%h", q, changes, up,
                  down, a);
      #4;
    end
    $finish(0);
  end
endmodule

//--- after.sv
module top;
  bit s, go, x, q, u, v, seen, clk, kick;
  bit [7:0] a;
  bit [1:0] cmd;
  always_comb begin x=s; u=q ^ go; end
  always_comb begin q=s; v=x; seen=go; end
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
