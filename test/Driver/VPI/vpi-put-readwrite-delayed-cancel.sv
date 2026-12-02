// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// Puts (IEEE 1800-2023 38.34) made from a cbReadWriteSynch callback at the
// t=5 clock edge, in a clocked design:
// - a = 3 with a delay of 7 lands at t=12, where a procedure waiting on a
//   sees it, and the always_ff copies it into q at the t=15 edge. Its event
//   is scheduled until it lands.
// - b = 9 with no delay is cancelled at once (vpiCancelEvent), and b = 4 with
//   a delay of 10 is cancelled at t=10, so b never changes.
// - c = 1 with a delay of 10 is removed by a later zero-delay inertial put of
//   c = 2 ("All scheduled events on the object shall be removed before this
//   event is scheduled"), which lands at t=5.
// CHECK: rw t=5 a=0 b=0 c=0 scheduled=1
// CHECK-NEXT: c t=5 c=2
// CHECK-NEXT: ro t=5 a=0 b=0 c=2 q=0
// CHECK-NEXT: cancel t=10
// CHECK-NEXT: a t=12 a=3
// CHECK-NEXT: ro t=15 a=3 b=0 c=2 q=3 scheduled=0
// CHECK-NEXT: final a=3 b=0 c=2 q=3

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [7:0] a = 0, b = 0, c = 0, q = 0;
  always #5 clk = !clk;
  always_ff @(posedge clk) q <= a;
  always @(a) $display("a t=%0t a=%0d", $time, a);
  always @(b) $display("b t=%0t b=%0d", $time, b);
  always @(c) $display("c t=%0t c=%0d", $time, c);
  initial #20 $finish;
  final $display("final a=%0d b=%0d c=%0d q=%0d", a, b, c, q);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static vpiHandle a_event, b_event;

static int get(const char *name) {
  s_vpi_value value = {vpiIntVal, {0}};
  vpi_get_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value);
  return value.value.integer;
}

static vpiHandle put(const char *name, int number, PLI_UINT32 delay,
                     PLI_INT32 mode) {
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = number;
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  vpiHandle event = vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0),
                                  &value, &time, mode | vpiReturnEvent);
  assert(!vpi_chk_error(0) && event);
  return event;
}

static void cancel(vpiHandle event) {
  vpi_put_value(event, 0, 0, vpiCancelEvent);
  assert(!vpi_chk_error(0));
}

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 read_only(p_cb_data data) {
  printf("ro t=%u a=%d b=%d c=%d q=%d", data->time->low, get("top.a"),
         get("top.b"), get("top.c"), get("top.q"));
  if (data->time->low == 15)
    printf(" scheduled=%d", vpi_get(vpiScheduled, a_event));
  printf("\n");
  return 0;
}

static PLI_INT32 cancel_later(p_cb_data data) {
  printf("cancel t=%u\n", data->time->low);
  cancel(b_event);
  return 0;
}

static PLI_INT32 read_write(p_cb_data data) {
  a_event = put("top.a", 3, 7, vpiTransportDelay);
  cancel(put("top.b", 9, 0, vpiInertialDelay));
  b_event = put("top.b", 4, 10, vpiPureTransportDelay);
  put("top.c", 1, 10, vpiPureTransportDelay);
  put("top.c", 2, 0, vpiInertialDelay);
  printf("rw t=%u a=%d b=%d c=%d scheduled=%d\n", data->time->low,
         get("top.a"), get("top.b"), get("top.c"),
         vpi_get(vpiScheduled, a_event));
  at(cbReadOnlySynch, 0, read_only);
  at(cbAfterDelay, 5, cancel_later);
  return 0;
}

static void startup(void) {
  at(cbReadWriteSynch, 5, read_write);
  at(cbReadOnlySynch, 15, read_only);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
