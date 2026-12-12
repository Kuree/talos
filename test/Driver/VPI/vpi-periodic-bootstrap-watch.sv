// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/watch.c -I%resource_dir/include -o %t/watch.so
// RUN: talos -O3 --execution-tier=native --vpi=full %t/top.sv %t/watch.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// A clocking block waiter keeps the clock in bootstrap. A timer registers
// the watch before the Active edge at 10 (IEEE 1800-2023, lrm-2023.txt:4026,
// 74042-74048, 74378-74380).
// CHECK: watch 10 0
// CHECK-NEXT: watch 15 1
// CHECK: rises 2

//--- top.sv
module top;
  timeunit 1ns/1ns;
  bit clk, pin;
  int rises;
  always #5 clk = ~clk;
  always @(posedge clk) rises <= rises + 1;
  clocking cb @(posedge clk); input pin; endclocking
  initial forever @(cb) $display("sample %b", cb.pin);
  initial #17 $finish(0);
  final $display("rises %0d", rises);
endmodule

//--- watch.c
#include "sv_vpi_user.h"
#include <assert.h>
#include <stdio.h>

static PLI_INT32 change(p_cb_data cb) {
  printf("watch %u %d\n", cb->time->low, cb->value->value.integer);
  return 0;
}

static PLI_INT32 watch(p_cb_data cb) {
  s_vpi_time time = {.type = vpiSimTime};
  s_vpi_value value = {.format = vpiIntVal};
  s_cb_data data = {.reason = cbValueChange, .cb_rtn = change,
                    .obj = vpi_handle_by_name("top.clk", 0),
                    .time = &time, .value = &value};
  assert(data.obj && vpi_register_cb(&data));
  return 0;
}

static PLI_INT32 start(p_cb_data cb) {
  s_vpi_time time = {.type = vpiSimTime, .low = 10};
  s_cb_data timer = {.reason = cbAfterDelay, .cb_rtn = watch, .time = &time};
  assert(vpi_register_cb(&timer));
  return 0;
}

static void init(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  assert(vpi_register_cb(&cb));
}

void (*vlog_startup_routines[])(void) = {init, 0};
