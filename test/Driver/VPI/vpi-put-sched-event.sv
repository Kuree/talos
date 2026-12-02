// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34 scheduled events. vpiReturnEvent returns "a handle of
// type vpiSchedEvent to the newly scheduled event", which vpi_get(vpiScheduled)
// tests. vpiCancelEvent removes the event (no put at t=5) and "shall also free
// the handle". "Calling vpi_release_handle() on the handle shall free the
// handle, but shall not affect the event" (the put at t=7 lands). An event
// that occurred (e1) or that a vpiInertialDelay put removed (e4) is no longer
// scheduled, and "It shall not be an error to cancel an event that has already
// occurred." e5 is an inertial put made after e1 and e3 landed, and lands
// itself. A vpiTransportDelay put removes only events "scheduled for times
// later than this event": e6, due at the same time, keeps e5, and both land
// at t=12 in schedule order.
// CHECK: t=1 e1=1 e2=1 e3=1
// CHECK-NEXT: t=1 release e3=1
// CHECK-NEXT: t=1 cancel e2 error=0 handle freed=1
// CHECK-NEXT: t=3 v=1
// CHECK-NEXT: t=7 v=3
// CHECK-NEXT: t=8 e1=0
// CHECK-NEXT: t=8 cancel e1 error=0
// CHECK-NEXT: t=8 e4=1
// CHECK-NEXT: t=8 e4=0 e5=1
// CHECK-NEXT: t=8 cancel e4 error=0
// CHECK-NEXT: t=8 e5=1 e6=1
// CHECK-NEXT: t=12 v=6
// CHECK-NEXT: final v=6

//--- design.sv
module top;
  logic [7:0] v = 0;
  always @(v) $display("t=%0d v=%0d", $time, v);
  initial #20 $finish;
  final $display("final v=%0d", v);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static vpiHandle e1, e4;

static vpiHandle put(int value, PLI_UINT32 delay, PLI_INT32 mode) {
  s_vpi_value bits = {vpiIntVal, {0}};
  bits.value.integer = value;
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  vpiHandle event = vpi_put_value(vpi_handle_by_name("top.v", 0), &bits, &time,
                                  mode | vpiReturnEvent);
  assert(event && !vpi_chk_error(0) &&
         vpi_get(vpiType, event) == vpiSchedEvent);
  return event;
}

static int scheduled(vpiHandle event) { return vpi_get(vpiScheduled, event); }

static int cancel(vpiHandle event) {
  vpi_put_value(event, 0, 0, vpiCancelEvent);
  return vpi_chk_error(0);
}

static PLI_INT32 later(p_cb_data unused) {
  (void)unused;
  printf("t=8 e1=%d\n", scheduled(e1));
  printf("t=8 cancel e1 error=%d\n", cancel(e1));
  e4 = put(4, 2, vpiPureTransportDelay);
  printf("t=8 e4=%d\n", scheduled(e4));
  vpiHandle e5 = put(5, 4, vpiInertialDelay);
  printf("t=8 e4=%d e5=%d\n", scheduled(e4), scheduled(e5));
  printf("t=8 cancel e4 error=%d\n", cancel(e4));
  vpiHandle e6 = put(6, 4, vpiTransportDelay);
  printf("t=8 e5=%d e6=%d\n", scheduled(e5), scheduled(e6));
  return 0;
}

static void at(PLI_UINT32 delay, PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {cbAfterDelay, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 first(p_cb_data unused) {
  (void)unused;
  e1 = put(1, 2, vpiPureTransportDelay);
  vpiHandle e2 = put(2, 4, vpiPureTransportDelay);
  vpiHandle e3 = put(3, 6, vpiPureTransportDelay);
  printf("t=1 e1=%d e2=%d e3=%d\n", scheduled(e1), scheduled(e2),
         scheduled(e3));
  printf("t=1 release e3=%d\n", vpi_release_handle(e3));
  int error = cancel(e2);
  int freed = vpi_get(vpiType, e2) == vpiUndefined && vpi_chk_error(0);
  printf("t=1 cancel e2 error=%d handle freed=%d\n", error, freed);
  at(7, later);
  return 0;
}

static void startup(void) { at(1, first); }
void (*vlog_startup_routines[])(void) = {startup, 0};
