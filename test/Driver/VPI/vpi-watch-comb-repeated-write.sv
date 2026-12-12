// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
//
// The first always_comb stores p twice, and only a change of a runs it
// (IEEE 1800-2023 9.2.2.2.1, lrm-2023.txt:14101-14106). At 2 only b changes,
// so only the second block is evaluated (4.5, lrm-2023.txt:3797-3799) and p
// keeps its value: its value-change callback (38.36.1, lrm-2023.txt:74046)
// is called only at 4, when a falls.

// CHECK: registered t=1
// CHECK-NEXT: p=0 t=4
// CHECK-NEXT: y=1
// CHECK-NOT: {{.}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  logic a = 1, b = 0, p, y;
  always_comb begin
    p = 0;
    p = a;
  end
  always_comb y = p ^ b;
  initial begin
    #2 b = 1;
    #2 a = 0;
    #2 $display("y=%b", y);
    $finish(0);
  end
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>

static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("p=%s t=%u\n", data->value->value.str, data->time->low);
  return 0;
}

static PLI_INT32 armed(p_cb_data data) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiBinStrVal};
  s_cb_data callback = {cbValueChange, changed,
                        vpi_handle_by_name("top.p", 0), &time, &value};
  vpiHandle registered = callback.obj ? vpi_register_cb(&callback) : 0;
  assert(registered);
  (void)registered;
  vpi_printf("registered t=%u\n", data->time->low);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  static s_vpi_time delay = {vpiSimTime, 0, 1};
  (void)data;
  s_cb_data callback = {cbAfterDelay, armed, 0, &delay};
  vpi_register_cb(&callback);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
