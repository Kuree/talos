// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim > %t/out 2> %t/diag
// RUN: FileCheck %s < %t/out
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag
//
// A cocotb-style client watches every root it writes: the clock it drives
// with immediate puts from timer callbacks, an input it sets with a zero-delay
// inertial put, and a design register (written by an always_ff) it also
// deposits into. Each put on a watched root takes the exact deposit: its
// writers publish each change (IEEE 1800-2023 38.36.1, lrm-2023.txt:74046),
// so the runtime's copy is current. Each value change reaches its callback
// exactly once, with its value and time, and a read at every callback point
// (cbValueChange; cbAfterDelay, lrm-2023.txt:74378; cbReadWriteSynch and
// cbReadOnlySynch, lrm-2023.txt:74358-74363) returns the current value. A
// vpiNoDelay put sets the value at once; a zero-delay inertial put is a
// scheduled event (38.34, lrm-2023.txt:73558-73565). The design adds the
// deposited q at its next posedge. The bytecode twin is
// vpi-put-watched-root-deposit-bytecode.test.

// CHECK: q=0 t=0 read=0
// CHECK-NEXT: d=1 t=0 read=1
// CHECK-NEXT: clk=1 t=5 read=1
// CHECK-NEXT: q=1 t=5 read=1
// CHECK-NEXT: clk=0 t=10 read=0
// CHECK-NEXT: delay t=12 clk=0 q=1 d=1
// CHECK-NEXT: d=3 t=12 read=3
// CHECK-NEXT: clk=1 t=15 read=1
// CHECK-NEXT: q=4 t=15 read=4
// CHECK-NEXT: rw t=17 clk=1 q=40 d=3
// CHECK-NEXT: q=40 t=17 read=40
// CHECK-NEXT: ro t=17 clk=1 q=40 d=3
// CHECK-NEXT: clk=0 t=20 read=0
// CHECK-NEXT: q=60 t=22 read=60
// CHECK-NEXT: ro t=22 clk=0 q=60 d=3
// CHECK-NEXT: clk=1 t=25 read=1
// CHECK-NEXT: q=63 t=25 read=63
// CHECK-NEXT: delay t=30 clk=1 q=63 d=3
// CHECK-NEXT: clk=0 t=30 read=0
// CHECK-NEXT: clk=1 t=35 read=1
// CHECK-NEXT: q=66 t=35 read=66
// CHECK-NEXT: clk=0 t=40 read=0
// CHECK-NEXT: final q=66 d=3
// CHECK-NOT: {{.}}

// The three watches hold the six subscriptions of the high-water mark. A put
// that took the runtime write instead would restore the design's fanned-out
// subscriptions on top of them.
// DIAG: subscriptions_high_water=6 {{.*}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [7:0] q = 0, d = 1;
  always_ff @(posedge clk) q <= q + d;
  initial #42 $finish;
  final $display("final q=%0d d=%0d", q, d);
endmodule

//--- plugin.c
#include "vpi_user.h"

#include <stdio.h>

static vpiHandle clk, q, d;

static int get(vpiHandle object) {
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(object, &value);
  return value.value.integer;
}

static unsigned now(void) {
  s_vpi_time time = {vpiSimTime};
  vpi_get_time(0, &time);
  return time.low;
}

static void put(vpiHandle object, int value, PLI_INT32 flags) {
  s_vpi_value v = {vpiIntVal};
  v.value.integer = value;
  s_vpi_time zero = {vpiSimTime, 0, 0};
  vpi_put_value(object, &v, &zero, flags);
}

static void at(PLI_INT32 reason, unsigned delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay};
  s_cb_data callback = {reason, routine, 0, &time};
  vpi_register_cb(&callback);
}

static PLI_INT32 changed(p_cb_data data) {
  const char *name = data->obj == clk ? "clk" : data->obj == q ? "q" : "d";
  printf("%s=%d t=%u read=%d\n", name, (int)data->value->value.integer,
         data->time->low, get(data->obj));
  return 0;
}

static void watch(vpiHandle object) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data callback = {cbValueChange, changed, object, &time, &value};
  vpi_register_cb(&callback);
}

static PLI_INT32 report(p_cb_data data) {
  const char *where = data->reason == cbReadWriteSynch  ? "rw"
                      : data->reason == cbReadOnlySynch ? "ro"
                                                        : "delay";
  printf("%s t=%u clk=%d q=%d d=%d\n", where, now(), get(clk), get(q), get(d));
  return 0;
}

// A cocotb Clock: a timer callback toggles the clock with an immediate put.
static PLI_INT32 tick(p_cb_data data) {
  (void)data;
  put(clk, !get(clk), vpiNoDelay);
  if (now() < 40)
    at(cbAfterDelay, 5, tick);
  return 0;
}

static PLI_INT32 putD(p_cb_data data) {
  put(d, 3, vpiInertialDelay);
  return report(data);
}

static PLI_INT32 depositQ(p_cb_data data) {
  put(q, 40, vpiNoDelay);
  return report(data);
}

static PLI_INT32 scheduleQ(p_cb_data data) {
  (void)data;
  put(q, 60, vpiInertialDelay);
  at(cbReadOnlySynch, 0, report);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  clk = vpi_handle_by_name("top.clk", 0);
  q = vpi_handle_by_name("top.q", 0);
  d = vpi_handle_by_name("top.d", 0);
  watch(clk);
  watch(q);
  watch(d);
  at(cbAfterDelay, 5, tick);
  at(cbAfterDelay, 12, putD);
  at(cbReadWriteSynch, 17, depositQ);
  at(cbReadOnlySynch, 17, report);
  at(cbAfterDelay, 22, scheduleQ);
  at(cbAfterDelay, 30, report);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
