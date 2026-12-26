// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/top.sv %t/plugin.so -o %t/read
// RUN: %t/read | FileCheck %s --match-full-lines
// RUN: talos -O3 --vpi=full %t/top.sv %t/plugin.so -o %t/full
// RUN: %t/full | FileCheck %s --match-full-lines
// RUN: talos -O0 --vpi=full --execution-tier=bytecode %t/top.sv %t/plugin.so -o %t/bytecode
// RUN: %t/bytecode | FileCheck %s --match-full-lines

// A VPI client watches a variable, so that all assignments of the time step
// wait in the queue of the runtime, while generated code still runs processes.
// Such a process assigns the value that a variable already holds, and an
// earlier assignment of the variable is in the queue: the later one still takes
// place (IEEE 1800-2023 4.6(b), 10.4.2). `own` has both assignments in a process
// that the runtime runs.

// CHECK: watched=1
// CHECK-NEXT: 2: 0 0 0 00
// CHECK-NEXT: watched=0
// CHECK-NEXT: 4: 0 0 0 00

//--- top.sv
module top;
  bit clk, wake, watched, narrow, own;
  bit [99:0] wide;
  bit [7:0] part;
  int i = 2, changes;
  always #50 clk = ~clk;
  assert property (@(posedge clk) 1);
  always @(wake) begin
    narrow <= 0;
    wide <= 0;
    part[i +: 3] <= 0;
  end
  always @(narrow or own or wide or part) changes++;
  initial begin
    repeat (2) begin
      #1 watched <= ~watched;
      narrow <= 1;
      wide <= 5;
      part <= 8'h1c;
      own <= 1;
      own <= 0;
      wake = ~wake;
      #1 $display("%0t: %b %b %0d %h", $time, own, narrow, wide, part);
    end
    $finish(0);
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("watched=%d\n", (int)data->value->value.integer);
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  static s_vpi_time time = {vpiSuppressTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data data = {cbValueChange, changed,
                    vpi_handle_by_name((PLI_BYTE8 *)"top.watched", 0), &time,
                    &value};
  vpi_register_cb(&data);
  return 0;
}

static void startup(void) {
  s_cb_data data = {cbStartOfSimulation, start};
  vpi_register_cb(&data);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
