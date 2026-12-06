// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim +index=0 | FileCheck %s --check-prefix=CHECK --check-prefix=FOUR
//
// At 15 both clocks rise. The owner of trip, pair and unknown stages two
// nonblocking updates of each through a select whose index (from a plusarg)
// the compiler does not know, and two of fixed and of vec[1] at fixed
// targets; then the change of trigger registers the first watches on the
// five. Each update is its own update event when the NBA region performs it,
// in the order it was executed (IEEE 1800-2023 10.4.2,
// lrm-2023.txt:16255-16258), and each change calls the watch (38.36.1,
// cbValueChange "After value change on some variables", lrm-2023.txt:74046),
// round trips and an X-to-Z transition included. A packed-bit watch removed
// during delivery must be skipped (38.39, lrm-2023.txt:74817-74820), while a
// second watch on the same bit still receives both captured records. The
// two-state twin is vpi-watch-staged-nba-records-2s.test.

// CHECK: registered t=15
// CHECK-NEXT: trip=001 t=15
// CHECK-NEXT: surviving bit=1 t=15
// CHECK-NEXT: trip=000 t=15
// CHECK-NEXT: surviving bit=0 t=15
// CHECK-NEXT: pair=001 t=15
// CHECK-NEXT: pair=010 t=15
// FOUR-NEXT: unknown=00x t=15
// FOUR-NEXT: unknown=00z t=15
// FOUR-NEXT: unknown=000 t=15
// CHECK-NEXT: fixed=1 t=15
// CHECK-NEXT: fixed=0 t=15
// CHECK-NEXT: vec=010 t=15
// CHECK-NEXT: vec=000 t=15
// CHECK-NEXT: final trip=000 pair=010
// CHECK-NOT: {{.}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, clk2, armed, trigger;
  int unsigned index;
  logic [2:0] trip = '0, pair = '0, unknown = '0, vec = '0;
  logic fixed = 0;
  initial begin
    void'($value$plusargs("index=%d", index));
    #11 armed = 1;
  end
  initial repeat (4) #5 clk = !clk;
  initial repeat (4) #5 clk2 = !clk2;
  always @(posedge clk) if (armed) begin
    trip[index[0]] <= 1'b1;
    trip[index[0]] <= 1'b0;
    pair[index[0] +: 2] <= 2'b01;
    pair[index[0] +: 2] <= 2'b10;
    unknown[index[0]] <= 1'bx;
    unknown[index[0]] <= 1'bz;
    unknown[index[0]] <= 1'b0;
    fixed <= 1;
    fixed <= 0;
    vec[1] <= 1;
    vec[1] <= 0;
  end
  always @(posedge clk2) if (armed) trigger = 1;
  initial #22 $finish;
  final $display("final trip=%b pair=%b", trip, pair);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <string.h>

static vpiHandle removed;

static vpiHandle watch_object(vpiHandle object,
                              PLI_INT32 (*routine)(p_cb_data),
                              const char *label) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiBinStrVal};
  s_cb_data callback = {cbValueChange, routine, object, &time, &value, 0,
                        (PLI_BYTE8 *)label};
  vpiHandle result = vpi_register_cb(&callback);
  assert(result);
  return result;
}

static void watch(const char *name, PLI_INT32 (*routine)(p_cb_data)) {
  watch_object(vpi_handle_by_name((PLI_BYTE8 *)name, 0), routine, name);
}

static PLI_INT32 changed(p_cb_data data) {
  const char *name = vpi_get_str(vpiName, data->obj);
  vpi_printf("%s=%s t=%u\n", name, data->value->value.str, data->time->low);
  if (removed && !strcmp(name, "trip")) {
    assert(vpi_remove_cb(removed));
    removed = 0;
  }
  return 0;
}

static PLI_INT32 selected(p_cb_data data) {
  vpi_printf("%s=%s t=%u\n", data->user_data, data->value->value.str,
             data->time->low);
  return 0;
}

static PLI_INT32 triggered(p_cb_data data) {
  watch("top.trip", changed);
  vpiHandle bit = vpi_handle_by_index(vpi_handle_by_name("top.trip", 0), 0);
  assert(bit);
  removed = watch_object(bit, selected, "removed bit");
  watch_object(bit, selected, "surviving bit");
  watch("top.pair", changed);
  watch("top.unknown", changed);
  watch("top.fixed", changed);
  watch("top.vec", changed);
  vpi_printf("registered t=%u\n", data->time->low);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  watch("top.trigger", triggered);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
