// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim +index=0 | FileCheck %s
//
// As in vpi-watch-staged-nba-live-peer.sv, the first watch on trip is
// registered after trip <= 1, trip <= 0 and pair <= 01 were staged, and the
// publishing barrier delivers each change before it commits the next record
// (IEEE 1800-2023 4.6(b), lrm-2023.txt:3833; 38.36.1, lrm-2023.txt:74046).
// The first trip callback finishes the simulation (vpi_control(vpiFinish),
// 38.4, lrm-2023.txt:71263-71266). As the runtime's own NBA drain, the
// barrier then commits no later record before the final procedures run.

// CHECK: registered t=15
// CHECK-NEXT: trip=001 t=15
// CHECK-NEXT: final trip=001 pair=000
// CHECK-NOT: {{.}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, armed, go, trigger;
  int unsigned index;
  logic [2:0] trip = '0, pair = '0;
  initial begin
    void'($value$plusargs("index=%d", index));
    #11 armed = 1;
  end
  initial repeat (4) #5 clk = !clk;
  always @(posedge clk) if (armed) begin
    trip[index[0]] <= 1'b1;
    trip[index[0]] <= 1'b0;
    pair[index[0] +: 2] <= 2'b01;
    go = 1;
  end
  always @(posedge go) trigger = 1;
  initial #22 $finish;
  final $display("final trip=%b pair=%b", trip, pair);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>

static void watch(vpiHandle object, PLI_INT32 (*routine)(p_cb_data)) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiBinStrVal};
  s_cb_data callback = {cbValueChange, routine, object, &time, &value};
  vpiHandle registered = object ? vpi_register_cb(&callback) : 0;
  assert(registered);
  (void)registered;
}

static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("trip=%s t=%u\n", data->value->value.str, data->time->low);
  vpi_control(vpiFinish, 0);
  return 0;
}

static PLI_INT32 triggered(p_cb_data data) {
  watch(vpi_handle_by_name("top.trip", 0), changed);
  vpi_printf("registered t=%u\n", data->time->low);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  watch(vpi_handle_by_name("top.trigger", 0), triggered);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
