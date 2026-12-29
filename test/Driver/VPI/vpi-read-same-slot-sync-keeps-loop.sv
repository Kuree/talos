// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim > %t/out 2> %t/diag
// RUN: FileCheck %s < %t/out
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag

// A value change callback of a blocking assignment asks for a cbReadWriteSynch
// in the same time step (IEEE 1800-2023 38.36.2). The clock loop hands that
// step to the runtime and goes on afterwards.

// CHECK: arm 5 q=1
// CHECK-NEXT: timer 7 q=1
// CHECK-NEXT: arm 15 q=2
// CHECK-NEXT: timer 17 q=2
// CHECK-NEXT: final 42 q=4
// DIAG: aot_fallbacks=0
// DIAG-SAME: periodic_preparations={{[2-9]}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  int q;
  always #5 clk = !clk;
  always @(posedge clk) q = q + 1;
  initial #42 $finish;
  final $display("final %0t q=%0d", $time, q);
endmodule

//--- plugin.c
#include "vpi_user.h"

static vpiHandle q;
static int value(void) {
  s_vpi_value v = { .format = vpiIntVal };
  vpi_get_value(q, &v);
  return v.value.integer;
}
static PLI_INT32 timer(p_cb_data d) {
  vpi_printf("timer %u q=%d\n", d->time->low, value());
  return 0;
}
static PLI_INT32 arm(p_cb_data d) {
  vpi_printf("arm %u q=%d\n", d->time->low, value());
  s_vpi_time t = {vpiSimTime, 0, 2};
  s_cb_data c = {cbAfterDelay, timer, 0, &t};
  vpi_register_cb(&c);
  return 0;
}
static PLI_INT32 change(p_cb_data d) {
  if (value() <= 2) {
    s_vpi_time t = {vpiSimTime};
    s_cb_data c = {cbReadWriteSynch, arm, 0, &t};
    vpi_register_cb(&c);
  }
  return 0;
}
static PLI_INT32 start(p_cb_data d) {
  q = vpi_handle_by_name("top.q", 0);
  s_vpi_time t = {vpiSimTime};
  s_vpi_value v = { .format = vpiIntVal };
  s_cb_data c = {cbValueChange, change, q, &t, &v};
  vpi_register_cb(&c);
  return 0;
}
static void init(void) {
  s_cb_data c = {cbStartOfSimulation, start};
  vpi_register_cb(&c);
}
void (*vlog_startup_routines[])(void) = {init, 0};
