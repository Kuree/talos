// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim > %t/out 2> %t/diag
// RUN: FileCheck %s < %t/out
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag
//
// A generated clock loop drives the owner of q and seen. A watch on them
// transfers that owner to its source route, which publishes each change
// (IEEE 1800-2023 38.36.1, lrm-2023.txt:74046) and queues its nonblocking
// updates with the runtime. The exclusive loop commits only generated
// updates, so the runtime runs each slot while the owner is transferred; each
// change then reaches its callback once, at its time. The bytecode twin is
// vpi-owner-revocation-periodic-bytecode.test.

// CHECK: q=2 t=15 q=2 seen=0
// CHECK-NEXT: seen=1 t=15 q=2 seen=1
// CHECK-NEXT: q=3 t=25 q=3 seen=1
// CHECK-NEXT: seen=2 t=25 q=3 seen=2
// CHECK-NEXT: q=4 t=35 q=4 seen=2
// CHECK-NEXT: seen=3 t=35 q=4 seen=3
// CHECK-NEXT: final q=6 seen=5
// CHECK-NOT: {{.}}

// DIAG: talos-owner-transfer owner=0 reason=watch time=12
// DIAG-NEXT: talos-periodic-reject=dirty-environment
// DIAG: talos-owner-rejoin owner=0 reason=unwatch time=37

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  int q = 0, seen = 0;
  always #5 clk = !clk;
  always_ff @(posedge clk) q <= q + 1;
  always_ff @(posedge clk) seen <= q;
  initial #62 $finish;
  final $display("final q=%0d seen=%0d", q, seen);
endmodule

//--- plugin.c
#include "vpi_user.h"

#include <stdio.h>

static vpiHandle q, seen, watches[2];

static int get(vpiHandle object) {
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(object, &value);
  return value.value.integer;
}

static void at(unsigned delay, PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay};
  s_cb_data callback = {cbAfterDelay, routine, 0, &time};
  vpi_register_cb(&callback);
}

static PLI_INT32 changed(p_cb_data data) {
  printf("%s=%d t=%u q=%d seen=%d\n", data->obj == q ? "q" : "seen",
         (int)data->value->value.integer, data->time->low, get(q), get(seen));
  return 0;
}

static vpiHandle watch(vpiHandle object) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data callback = {cbValueChange, changed, object, &time, &value};
  return vpi_register_cb(&callback);
}

static PLI_INT32 startWatching(p_cb_data data) {
  (void)data;
  watches[0] = watch(q);
  watches[1] = watch(seen);
  return 0;
}

static PLI_INT32 stopWatching(p_cb_data data) {
  (void)data;
  vpi_remove_cb(watches[0]);
  vpi_remove_cb(watches[1]);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  q = vpi_handle_by_name("top.q", 0);
  seen = vpi_handle_by_name("top.seen", 0);
  at(12, startWatching);
  at(37, stopWatching);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
