// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// The wire sees the real's representation (IEEE 1800-2023 4.9.1, 20.5).
// CHECK: mirror 8000000000000000 at 1
// CHECK-NOT: mirror

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  real q;
  wire [63:0] mirror = $realtobits(q);
  initial begin
    #1 q <= -0.0;
    #1 q <= -0.0;
    #1 $finish(0);
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static PLI_INT32 changed(p_cb_data cb) {
  vpi_printf("mirror %s at %u\n", cb->value->value.str, cb->time->low);
  return 0;
}

static PLI_INT32 start(p_cb_data cb) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiHexStrVal};
  s_cb_data watch = {cbValueChange, changed,
                     vpi_handle_by_name("top.mirror", 0), &time, &value};
  vpi_register_cb(&watch);
  return 0;
}

static void startup(void) {
  s_cb_data cb = {cbStartOfSimulation, start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
