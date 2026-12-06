// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
//
// At 15 the owner of target stages target <= 1, then trigger = 1 registers
// watch A on target. The update commits in the NBA region; its change wakes
// @(posedge committed), whose trigger = 2 registers watch B on the same
// target before the slot's Post-NBA point. A receives the change, which
// happened while it was registered; B, registered after it, does not (IEEE
// 1800-2023 38.36.1, cbValueChange "After value change on some variables",
// lrm-2023.txt:74046). Both receive the change at 25.

// CHECK: registered A at target=0 t=15
// CHECK-NEXT: A target=1 t=15
// CHECK-NEXT: registered B at target=1 t=15
// CHECK-NEXT: A target=2 t=25
// CHECK-NEXT: B target=2 t=25
// CHECK-NEXT: final target=2
// CHECK-NOT: {{.}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, clk2, armed, committed;
  int trigger = 0, target = 0;
  initial #11 armed = 1;
  initial repeat (6) #5 clk = !clk;
  initial repeat (6) #5 clk2 = !clk2;
  always @(posedge clk) if (armed) begin
    if (!committed) begin
      target <= 1;
      committed <= 1;
    end else begin
      target <= 2;
    end
  end
  always @(posedge clk2) if (armed && !committed) trigger = 1;
  always @(posedge committed) trigger = 2;
  initial #32 $finish;
  final $display("final target=%0d", target);
endmodule

//--- plugin.c
#include "vpi_user.h"

static void watch(vpiHandle object, PLI_INT32 (*routine)(p_cb_data),
                  PLI_BYTE8 *label) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data callback = {cbValueChange, routine, object, &time, &value, 0,
                        label};
  if (!vpi_register_cb(&callback))
    vpi_printf("watch %s refused\n", label);
}

static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("%s target=%d t=%u\n", data->user_data,
             (int)data->value->value.integer, data->time->low);
  return 0;
}

static PLI_INT32 triggered(p_cb_data data) {
  vpiHandle target = vpi_handle_by_name("top.target", 0);
  PLI_BYTE8 *label = data->value->value.integer == 1 ? "A" : "B";
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(target, &value);
  watch(target, changed, label);
  vpi_printf("registered %s at target=%d t=%u\n", label,
             (int)value.value.integer, data->time->low);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  watch(vpi_handle_by_name("top.trigger", 0), triggered, "trigger");
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
