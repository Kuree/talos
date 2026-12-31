// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/source.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/top.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --vpi=full %t/top.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// Both a procedural store and a deposit use the bits of the real (9.4.2).
// CHECK: callback 1 8000000000000000
// CHECK-NEXT: callback 2 7ff8000000000001
// CHECK-NEXT: callback 4 7ff8000000000002
// CHECK-NEXT: events 3 3

//--- top.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  real r;
  bit tick;
  int events, bits;
  always @(r) events++;
  always @($realtobits(r)) bits++;
  initial begin
    #1 r = -0.0;
    #1 tick = 1;
    #1 r = $bitstoreal(64'h7ff8000000000001);
    #1 tick = 0;
    #1 $display("events %0d %0d", events, bits);
  end
endmodule

//--- source.c
#include "vpi_user.h"

static PLI_INT32 changed(p_cb_data cb) {
  union { unsigned long long bits; double real; } v;
  v.real = cb->value->value.real;
  vpi_printf("callback %u %llx\n", cb->time->low, v.bits);
  return 0;
}

static PLI_INT32 deposit(p_cb_data cb) {
  union { unsigned long long bits; double real; } v;
  v.bits = 0x7ff8000000000000ULL + cb->time->low / 2;
  s_vpi_value next = {.format = vpiRealVal};
  next.value.real = v.real;
  vpi_put_value(vpi_handle_by_name("top.r", 0), &next, 0, vpiNoDelay);
  return 0;
}

static PLI_INT32 start(p_cb_data cb) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiRealVal}, trigger = {vpiIntVal};
  s_cb_data watch = {cbValueChange, changed,
                     vpi_handle_by_name("top.r", 0), &time, &value};
  vpi_register_cb(&watch);
  watch.cb_rtn = deposit;
  watch.value = &trigger;
  watch.obj = vpi_handle_by_name("top.tick", 0);
  vpi_register_cb(&watch);
  return 0;
}

static void startup(void) {
  s_cb_data cb = {cbStartOfSimulation, start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
