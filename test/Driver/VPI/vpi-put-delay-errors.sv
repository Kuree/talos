// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34: "The delay time before the value is set shall be
// stored in an s_vpi_time structure". A delay mode without a simulation or
// scaled real time, a delay past the end of simulation time and a negative
// scaled delay (even one that rounds to 0) are errors that schedule nothing.
// Once the Postponed region is reached "it is illegal to write values to any
// net or variable or to schedule an event in any previous region within the
// current time slot" (4.4.2.9): from cbReadOnlySynch a put due in the
// current time slot is refused, and one due in a later slot is scheduled and
// lands (t=3). A put still pending
// when the simulation finishes is dropped.
// CHECK: null time error=a VPI write with a delay mode needs a simulation or scaled real time delay
// CHECK-NEXT: suppressed time error=a VPI write with a delay mode needs a simulation or scaled real time delay
// CHECK-NEXT: overflow error=VPI write delay overflows simulation time
// CHECK-NEXT: negative error=VPI write delay is outside simulation time range
// CHECK-NEXT: after finish error=none
// CHECK-NEXT: read-only now error=VPI writes are forbidden in the Postponed region
// CHECK-NEXT: read-only later error=none
// CHECK-NEXT: t=3 v=2
// CHECK-NEXT: final v=2

//--- design.sv
`timescale 1ns / 1ns
module top;
  logic [7:0] v = 0;
  always @(v) $display("t=%0d v=%0d", $time, v);
  initial #10 $finish;
  final $display("final v=%0d", v);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static void put(const char *what, p_vpi_time time, int value) {
  s_vpi_value bits = {vpiIntVal, {0}};
  bits.value.integer = value;
  vpi_put_value(vpi_handle_by_name("top.v", 0), &bits, time, vpiInertialDelay);
  s_vpi_error_info info;
  printf("%s error=%s\n", what,
         vpi_chk_error(&info) && info.message ? info.message : "none");
}

static PLI_INT32 read_only(p_cb_data unused) {
  (void)unused;
  s_vpi_time now = {vpiSimTime, 0, 0, 0}, later = {vpiSimTime, 0, 2, 0};
  put("read-only now", &now, 1);
  put("read-only later", &later, 2);
  return 0;
}

static PLI_INT32 first(p_cb_data unused) {
  (void)unused;
  put("null time", 0, 9);
  s_vpi_time suppressed = {vpiSuppressTime, 0, 1, 0};
  put("suppressed time", &suppressed, 9);
  s_vpi_time overflow = {vpiSimTime, 0xffffffff, 0xffffffff, 0};
  put("overflow", &overflow, 9);
  s_vpi_time negative = {vpiScaledRealTime, 0, 0, -0.4};
  put("negative", &negative, 9);
  s_vpi_time beyond = {vpiSimTime, 0, 100, 0};
  put("after finish", &beyond, 9);
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  s_cb_data callback = {cbReadOnlySynch, read_only, 0, &now, 0, 0, 0};
  assert(vpi_register_cb(&callback));
  return 0;
}

static void startup(void) {
  s_vpi_time time = {vpiSimTime, 0, 1, 0};
  s_cb_data callback = {cbAfterDelay, first, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
