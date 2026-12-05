// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
//
// Both clocks rise together, so the owners of a and b stage their nonblocking
// updates at the edge at which the change of w registers watches on a and b.
// Their writers publish from the registration on, but the generated code
// commits the updates it staged without publishing them. Each watch still
// receives the change, at its time (IEEE 1800-2023 38.36.1, cbValueChange
// "After value change on some variables", lrm-2023.txt:74046), before the
// slot's Post-NBA point (4.4.3.4, lrm-2023.txt:3632-3635). The twins are
// vpi-watch-staged-nba-bytecode.test, vpi-watch-staged-nba-read.test and
// vpi-watch-staged-nba-periodic.sv.

// CHECK: w=1 t=5
// CHECK-NEXT: w=2 t=15
// CHECK-NEXT: a=2 t=15
// CHECK-NEXT: b=2 t=15
// CHECK-NEXT: w=3 t=25
// CHECK-NEXT: a=3 t=25
// CHECK-NEXT: b=3 t=25
// CHECK-NEXT: final a=3 w=3 b=3
// CHECK-NOT: {{.}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, clk2;
  int a = 0, w = 0, b = 0;
  initial repeat (6) #5 clk = !clk;
  initial repeat (6) #5 clk2 = !clk2;
  always_ff @(posedge clk) a <= a + 1;
  always @(posedge clk2) w = w + 1;
  always_ff @(posedge clk) b <= b + 1;
  initial #32 $finish;
  final $display("final a=%0d w=%0d b=%0d", a, w, b);
endmodule

//--- plugin.c
#include "vpi_user.h"

#include <stdio.h>

static void watch(const char *name);

static PLI_INT32 changed(p_cb_data data) {
  const char *name = vpi_get_str(vpiName, data->obj);
  printf("%s=%d t=%u\n", name, (int)data->value->value.integer,
         data->time->low);
  static int watching;
  if (name[0] == 'w' && data->value->value.integer == 2 && !watching++) {
    watch("top.a");
    watch("top.b");
  }
  return 0;
}

static void watch(const char *name) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data callback = {cbValueChange, changed,
                        vpi_handle_by_name((PLI_BYTE8 *)name, 0), &time, &value};
  vpi_register_cb(&callback);
  s_vpi_error_info error;
  if (vpi_chk_error(&error))
    printf("watch %s refused: %s\n", name, error.message);
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  watch("top.w");
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
