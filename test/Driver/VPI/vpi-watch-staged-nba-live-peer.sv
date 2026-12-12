// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim +index=0 | FileCheck %s
//
// At 15 the clocked owner stages trip <= 1, trip <= 0, pair <= 01 and
// pair <= 10 through a select whose index the compiler does not know, then go
// wakes the owner whose trigger = 1 registers the first watch on trip, so the
// coordinator commits those records through its publishing barrier.
// Nonblocking assignments are performed in the order executed (IEEE 1800-2023
// 4.6(b), lrm-2023.txt:3833), and a value-change callback is executed
// immediately when its change occurs (4.10, lrm-2023.txt:4002-4005; 38.36.1
// cbValueChange, lrm-2023.txt:74046). So a live read of pair in each trip
// callback sees neither pair update, and a watch on pair that the first trip
// callback registers receives both of them.

// CHECK: registered t=15
// CHECK-NEXT: trip=001 pair=000 t=15
// CHECK-NEXT: trip=000 pair=000 t=15
// CHECK-NEXT: pair=001 t=15
// CHECK-NEXT: pair=010 t=15
// CHECK-NEXT: final trip=000 pair=010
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
    pair[index[0] +: 2] <= 2'b10;
    go = 1;
  end
  always @(posedge go) trigger = 1;
  initial #22 $finish;
  final $display("final trip=%b pair=%b", trip, pair);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>

static vpiHandle pair;
static int first = 1;

static void watch(vpiHandle object, PLI_INT32 (*routine)(p_cb_data)) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiBinStrVal};
  s_cb_data callback = {cbValueChange, routine, object, &time, &value};
  vpiHandle registered = object ? vpi_register_cb(&callback) : 0;
  assert(registered);
  (void)registered;
}

static PLI_INT32 paired(p_cb_data data) {
  vpi_printf("pair=%s t=%u\n", data->value->value.str, data->time->low);
  return 0;
}

static PLI_INT32 changed(p_cb_data data) {
  s_vpi_value live = {vpiBinStrVal};
  vpi_get_value(pair, &live);
  vpi_printf("trip=%s pair=%s t=%u\n", data->value->value.str,
             live.value.str, data->time->low);
  if (first) {
    first = 0;
    watch(pair, paired);
  }
  return 0;
}

static PLI_INT32 triggered(p_cb_data data) {
  watch(vpi_handle_by_name("top.trip", 0), changed);
  vpi_printf("registered t=%u\n", data->time->low);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  pair = vpi_handle_by_name("top.pair", 0);
  watch(vpi_handle_by_name("top.trigger", 0), triggered);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
