// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34: delay modes remove scheduled events "on the object".
// A bit-select and its whole vector are different objects here: neither
// removes the other's events, and the events due in one time slot land in the
// order they were scheduled. The vector's inertial and transport puts leave
// bit 6's event at t=8 in place, and bit 7's inertial put leaves the vector's
// event at t=3. At t=3 the vector's 00 lands before bit 7's 1; at t=5 bit 0's
// 0 lands before the vector's 55. Two handles to the same bit are the same
// object: an inertial put through the second removes the event scheduled
// through the first ("All scheduled events on the object shall be removed
// before this event is scheduled"), so bit 6 changes only at t=8.
// CHECK: t=1 first=0 second=1 vector=1 bit=1
// CHECK-NEXT: t=3 v=80
// CHECK-NEXT: t=5 v=55
// CHECK-NEXT: t=8 v=15

//--- design.sv
module top;
  logic [7:0] v = 8'h0f;
  always @(v) $display("t=%0d v=%h", $time, v);
  initial #10 $finish;
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static vpiHandle put(vpiHandle object, int value, PLI_UINT32 delay,
                     PLI_INT32 mode) {
  s_vpi_value bits = {vpiIntVal, {0}};
  bits.value.integer = value;
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  vpiHandle event =
      vpi_put_value(object, &bits, &time, mode | vpiReturnEvent);
  assert(event && !vpi_chk_error(0));
  return event;
}

static PLI_INT32 schedule(p_cb_data unused) {
  (void)unused;
  vpiHandle v = vpi_handle_by_name("top.v", 0);
  vpiHandle first = put(vpi_handle_by_index(v, 6), 0, 6, vpiInertialDelay);
  vpiHandle second = put(vpi_handle_by_index(v, 6), 0, 7, vpiInertialDelay);
  vpiHandle vector = put(v, 0x00, 2, vpiInertialDelay);
  vpiHandle bit = put(vpi_handle_by_index(v, 7), 1, 2, vpiInertialDelay);
  put(vpi_handle_by_index(v, 0), 0, 4, vpiPureTransportDelay);
  put(v, 0x55, 4, vpiTransportDelay);
  printf("t=1 first=%d second=%d vector=%d bit=%d\n",
         vpi_get(vpiScheduled, first), vpi_get(vpiScheduled, second),
         vpi_get(vpiScheduled, vector), vpi_get(vpiScheduled, bit));
  return 0;
}

static void startup(void) {
  s_vpi_time time = {vpiSimTime, 0, 1, 0};
  s_cb_data callback = {cbAfterDelay, schedule, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
