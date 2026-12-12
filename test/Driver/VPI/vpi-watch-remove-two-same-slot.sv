// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s --match-full-lines
//
// The clocked block stages both updates before trigger installs the watches.
// The first target callback must still read the old level. After it removes
// all three watches, the updates held behind the staged pair must still commit
// in order (IEEE 1800-2023 4.6(b), 38.15 and 38.39, lrm-2023.txt lines 3833,
// 71845-71849 and 74817-74820).
//
// CHECK: registered t=15
// CHECK-NEXT: target=1 t=15
// CHECK-NEXT: live level=0
// CHECK-NEXT: removed
// CHECK-NEXT: final target=2 level=0
// CHECK-NOT: {{.+}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, armed, go, go2, trigger;
  int target = 0, level = 0;
  initial #11 armed = 1;
  initial repeat (4) #5 clk = !clk;
  always @(posedge clk) if (armed) begin
    target <= 1;
    level <= 1;
    go = 1;
  end
  always @(posedge go) begin
    trigger = 1;
    go2 = 1;
  end
  always @(posedge go2) begin
    target <= 2;
    target <= 2;
    level <= 0;
    level <= 0;
  end
  initial #22 $finish;
  final $display("final target=%0d level=%0d", target, level);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>

enum { Target, Level, Trigger, WatchCount };
static vpiHandle watches[WatchCount];

static vpiHandle watch(const char *name, PLI_INT32 (*routine)(p_cb_data)) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data callback = {cbValueChange, routine,
                        vpi_handle_by_name((PLI_BYTE8 *)name, 0), &time,
                        &value};
  vpiHandle registered = callback.obj ? vpi_register_cb(&callback) : 0;
  assert(registered);
  return registered;
}

static PLI_INT32 report(p_cb_data data) {
  vpi_printf("%s=%d t=%u\n", vpi_get_str(vpiName, data->obj),
             (int)data->value->value.integer, data->time->low);
  return 0;
}

static PLI_INT32 changed(p_cb_data data) {
  report(data);
  s_vpi_value live = {vpiIntVal};
  vpi_get_value(vpi_handle_by_name("top.level", 0), &live);
  vpi_printf("live level=%d\n", live.value.integer);
  for (int i = 0; i < WatchCount; ++i) {
    int removed = vpi_remove_cb(watches[i]);
    assert(removed);
    watches[i] = 0;
  }
  vpi_printf("removed\n");
#ifdef REREGISTER
  watch("top.level", report);
  watch("top.target", report);
#endif
  return 0;
}

static PLI_INT32 triggered(p_cb_data data) {
  watches[Target] = watch("top.target", changed);
  watches[Level] = watch("top.level", changed);
  vpi_printf("registered t=%u\n", data->time->low);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  watches[Trigger] = watch("top.trigger", triggered);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
