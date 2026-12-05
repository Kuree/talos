// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: timeout 600 %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: timeout 600 talos -O3 --vpi=full --execution-tier=native %t/design.sv %t/plugin.so -o %t/sim
// RUN: timeout 300 %t/sim > %t/output
// RUN: FileCheck %s < %t/output

// Only changes to the resolved net are observable (IEEE 1800-2023 38.36.1,
// lines 74040–74048). A deposit survives until a contribution changes
// (38.34, lines 73592–73595).
// CHECK-NOT: {{.}}
// CHECK: 2 clock=1
// CHECK-NEXT: SV clock=1
// CHECK-NEXT: 3 net=x
// CHECK-NEXT: SV net=x
// CHECK-NEXT: 4 clock=0
// CHECK-NEXT: SV clock=0
// CHECK-NEXT: 5 net=1
// CHECK-NEXT: SV net=1
// CHECK-NEXT: 6 clock=1
// CHECK-NEXT: SV clock=1
// CHECK-NEXT: 7 net=z
// CHECK-NEXT: SV net=z
// CHECK-NEXT: 8 clock=0
// CHECK-NEXT: SV clock=0
// CHECK-NEXT: 9 net=0
// CHECK-NEXT: SV net=0
// CHECK-NEXT: 11 net=1
// CHECK-NEXT: SV net=1
// CHECK-NEXT: SV deposit=1
// CHECK-NEXT: 14 net=x
// CHECK-NEXT: SV net=x
// CHECK-NEXT: 15 net=z
// CHECK-NEXT: SV net=z
// CHECK-NEXT: SV force=z
// CHECK-NEXT: 18 net=0
// CHECK-NEXT: SV net=0
// CHECK-NEXT: 19 net=1
// CHECK-NEXT: SV net=1
// CHECK-NEXT: edges=4
// CHECK-NOT: {{.}}

//--- design.sv
`timescale 1ns/1ns
module top(input wire clock);
  logic a = 0, b = 1'bz;
  wire observed = a;
  assign observed = b;

  always @(clock) $display("SV clock=%b", clock);
  always @(observed)
    if ($time > 1) $display("SV net=%b", observed);

  initial begin
    #2 b = 0;  // Second driver agrees, so the resolved value stays the same.
    #1 b = 1;
    #2 a = 1'bz;
    #2 b = 1'bz;
    #2 a = 0;
    #3 a = 0;  // The held deposit must survive an unchanged contribution.
    #1 $display("SV deposit=%b", observed);
    #1 b = 1;
    #2 a = 1'bz;
    #1 b = 0;
    $display("SV force=%b", observed);
    #2 b = 1;
    #1 $finish;
  end
endmodule

//--- plugin.c
#include <stdlib.h>
#include <vpi_user.h>

static vpiHandle clock, net;
static int ticks, edges;

static void fail(const char *operation) {
  s_vpi_error_info error = {0};
  vpi_chk_error(&error);
  vpi_printf("%s: %s\n", operation, error.message ? error.message : "failed");
  exit(1);
}

static PLI_INT32 changed(p_cb_data cb) {
  const PLI_INT32 sample = cb->value->value.scalar;
  s_vpi_value value = {.format = vpiScalarVal};
  vpi_get_value(cb->obj, &value);
  if (vpi_chk_error(0) || value.value.scalar != sample)
    fail("callback readback");
  if (cb->obj == clock)
    ++edges;
  vpi_printf("%u %s=%c\n", cb->time->low, cb->user_data, "01zx"[sample]);
  return 0;
}

static void put(vpiHandle object, PLI_INT32 scalar, PLI_INT32 flag) {
  s_vpi_value value = {.format = vpiScalarVal, .value.scalar = scalar};
  vpi_put_value(object, &value, 0, flag);
  if (vpi_chk_error(0))
    fail("put");
}

static void after(unsigned delay, PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {.type = vpiSimTime, .low = delay};
  s_cb_data cb = {.reason = cbAfterDelay, .cb_rtn = routine, .time = &time};
  if (!vpi_register_cb(&cb))
    fail("after delay");
}

static PLI_INT32 tick(p_cb_data cb) {
  put(clock, ++ticks % 2 ? vpi1 : vpi0, vpiNoDelay);
  if (ticks < 4)
    after(2, tick);
  return 0;
}

static PLI_INT32 deposit(p_cb_data cb) {
  put(net, vpi1, vpiNoDelay);
  return 0;
}

static PLI_INT32 force_net(p_cb_data cb) {
  put(net, vpiZ, vpiForceFlag);
  return 0;
}

static PLI_INT32 release_net(p_cb_data cb) {
  put(net, vpiZ, vpiReleaseFlag);
  return 0;
}

static void watch(vpiHandle object, char *name) {
  if (!object || vpi_get(vpiType, object) != vpiNet)
    fail(name);
  s_vpi_time time = {.type = vpiSimTime};
  s_vpi_value value = {.format = vpiScalarVal};
  s_cb_data cb = {.reason = cbValueChange, .cb_rtn = changed, .obj = object,
                  .time = &time, .value = &value, .user_data = name};
  if (!vpi_register_cb(&cb))
    fail(name);
}

static PLI_INT32 start_watches(p_cb_data cb) {
  watch(net, "net");
  after(1, tick);
  after(10, deposit);
  after(14, force_net);
  after(17, release_net);
  return 0;
}

static PLI_INT32 start(p_cb_data cb) {
  clock = vpi_handle_by_name("top.clock", 0);
  net = vpi_handle_by_name("top.observed", 0);
  watch(clock, "clock");
  after(1, start_watches);
  return 0;
}

static PLI_INT32 finish(p_cb_data cb) {
  vpi_printf("edges=%d\n", edges);
  return 0;
}

static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  s_cb_data end = {.reason = cbEndOfSimulation, .cb_rtn = finish};
  if (!vpi_register_cb(&cb) || !vpi_register_cb(&end))
    fail("setup");
}

void (*vlog_startup_routines[])(void) = {setup, 0};
