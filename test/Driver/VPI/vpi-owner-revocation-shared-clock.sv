// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
//
// The assertion makes the generated clock loop share its slots with the
// runtime, and such a loop runs with a transferred owner. The watch on pin
// transfers the body merged from the two clocked processes, so the loop must
// not call the compiled body directly on an edge: each store then reaches its
// callback (IEEE 1800-2023 38.36.1, lrm-2023.txt:74046). The callback clears
// pin, which the next store must change again.

// CHECK: pin=1 t=5
// CHECK-NEXT: pin=0 t=5
// CHECK-NEXT: pin=1 t=15
// CHECK-NEXT: pin=0 t=15
// CHECK-NEXT: pin=1 t=25
// CHECK-NEXT: pin=0 t=25
// The attempt still open at the end is a weak pass (16.12.2), whose action
// runs before the final procedure.
// CHECK-NEXT: edges=3 writes=3 rises=3 falls=3 passes=3
// CHECK-NOT: {{.}}

//--- design.sv
module top;
  bit clk, pin;
  int edges, writes, rises, falls, passes;
  always #5 clk = !clk;
  always @(posedge clk) edges <= edges + 1;
  always @(posedge clk) begin
    pin = 1;
    writes <= writes + 1;
  end
  always @(posedge pin) rises <= rises + 1;
  always @(negedge pin) falls <= falls + 1;
  assert property (@(posedge clk) 1 |=> 1) passes++;
  initial #32 $finish(0);
  final
    $display("edges=%0d writes=%0d rises=%0d falls=%0d passes=%0d", edges,
             writes, rises, falls, passes);
endmodule

//--- plugin.c
#include "vpi_user.h"

#include <stdio.h>

static PLI_INT32 changed(p_cb_data data) {
  printf("pin=%d t=%u\n", (int)data->value->value.integer, data->time->low);
  if (data->value->value.integer) {
    s_vpi_value zero = {vpiIntVal};
    vpi_put_value(data->obj, &zero, 0, vpiNoDelay);
  }
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  (void)data;
  s_cb_data callback = {cbValueChange, changed,
                        vpi_handle_by_name("top.pin", 0), &time, &value};
  vpi_register_cb(&callback);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
