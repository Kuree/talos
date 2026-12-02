// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34 delay modes. At t=1 each of a, b and c gets the same
// three puts, 1 after 4 ns, 2 after 8 ns and 3 after 6 ns, with
// vpiScaledRealTime delays in the object's time unit ("the indicated time
// shall be in the timescale associated with the object"), not the 1 ps
// precision. a uses vpiInertialDelay: "All scheduled events on the object
// shall be removed before this event is scheduled", so only 3 lands. b uses
// vpiTransportDelay: "All events on the object scheduled for times later than
// this event shall be removed", so the put of 3 at t=7 removes the later 2 at
// t=9 and keeps the earlier 1 at t=5. c uses vpiPureTransportDelay: "No events
// on the object shall be removed", so all three land.
// CHECK: t=5 a=0 b=1 c=1
// CHECK-NEXT: t=7 a=3 b=3 c=3
// CHECK-NEXT: t=9 a=3 b=3 c=2
// CHECK-NEXT: final a=3 b=3 c=2

//--- design.sv
`timescale 1ns/1ps
module top;
  logic [7:0] a = 0, b = 0, c = 0;
  always @(a or b or c) $display("t=%0d a=%0d b=%0d c=%0d", $time, a, b, c);
  initial #20 $finish;
  final $display("final a=%0d b=%0d c=%0d", a, b, c);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>

static void put(const char *name, int value, double delay, PLI_INT32 mode) {
  s_vpi_value bits = {vpiIntVal, {0}};
  bits.value.integer = value;
  s_vpi_time time = {vpiScaledRealTime, 0, 0, delay};
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &bits, &time, mode);
  assert(!vpi_chk_error(0));
}

static PLI_INT32 schedule(p_cb_data unused) {
  (void)unused;
  const char *names[] = {"top.a", "top.b", "top.c"};
  const PLI_INT32 modes[] = {vpiInertialDelay, vpiTransportDelay,
                             vpiPureTransportDelay};
  for (int i = 0; i != 3; ++i) {
    put(names[i], 1, 4.0, modes[i]);
    put(names[i], 2, 8.0, modes[i]);
    put(names[i], 3, 6.0, modes[i]);
  }
  return 0;
}

static void startup(void) {
  s_vpi_time time = {vpiSimTime, 0, 1000, 0};
  s_cb_data callback = {cbAfterDelay, schedule, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
