// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34: a zero-delay vpiInertialDelay put made from the
// last cbReadWriteSynch of a time slot, which runs in Post-NBA (4.4.3.4),
// lands like a nonblocking assignment, in the NBA region of that slot on its
// next pass (4.4.2.4, 4.5). A read in the same callback
// right after the put still sees the old value. The slot then iterates again
// (4.5): always_ff @(posedge clk) runs at t=5 and its own NBA lands before
// the slot's cbReadOnlySynch. A zero-delay put from cbAtEndOfSimTime, which
// runs after the NBA region, also lands in its time slot before
// cbReadOnlySynch: the slot iterates again ("while (any region in [Active ...
// Pre-Postponed] is nonempty)").
// CHECK: rwsync t=5 clk=0
// CHECK-NEXT: after put clk=0 event=1
// CHECK-NEXT: posedge t=5 count=0
// CHECK-NEXT: readonly t=5 clk=1 count=1
// CHECK-NEXT: endtime t=12 late=0
// CHECK-NEXT: readonly t=12 late=1
// CHECK-NEXT: final count=1

//--- design.sv
module top;
  logic clk = 0, late = 0;
  logic [7:0] count = 0;
  always_ff @(posedge clk) begin
    count <= count + 8'd1;
    $display("posedge t=%0t count=%0d", $time, count);
  end
  initial #20 $finish;
  final $display("final count=%0d", count);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static int get(const char *name) {
  s_vpi_value value = {vpiIntVal, {0}};
  vpi_get_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value);
  return value.value.integer;
}

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 read_only(p_cb_data data) {
  printf("readonly t=%u clk=%d count=%d\n", data->time->low, get("top.clk"),
         get("top.count"));
  return 0;
}

static PLI_INT32 late_read_only(p_cb_data data) {
  printf("readonly t=%u late=%d\n", data->time->low, get("top.late"));
  return 0;
}

static PLI_INT32 end_time(p_cb_data data) {
  printf("endtime t=%u late=%d\n", data->time->low, get("top.late"));
  s_vpi_value one = {vpiIntVal, {0}};
  one.value.integer = 1;
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  vpi_put_value(vpi_handle_by_name("top.late", 0), &one, &now,
                vpiInertialDelay);
  assert(!vpi_chk_error(0));
  at(cbReadOnlySynch, 0, late_read_only);
  return 0;
}

static PLI_INT32 read_write(p_cb_data data) {
  printf("rwsync t=%u clk=%d\n", data->time->low, get("top.clk"));
  s_vpi_value one = {vpiIntVal, {0}};
  one.value.integer = 1;
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  vpiHandle event = vpi_put_value(vpi_handle_by_name("top.clk", 0), &one, &now,
                                  vpiInertialDelay | vpiReturnEvent);
  assert(!vpi_chk_error(0));
  printf("after put clk=%d event=%d\n", get("top.clk"),
         event && vpi_get(vpiType, event) == vpiSchedEvent);
  at(cbReadOnlySynch, 0, read_only);
  return 0;
}

static PLI_INT32 after_delay(p_cb_data unused) {
  (void)unused;
  at(cbReadWriteSynch, 0, read_write);
  return 0;
}

static PLI_INT32 at_twelve(p_cb_data unused) {
  (void)unused;
  at(cbAtEndOfSimTime, 0, end_time);
  return 0;
}

static void startup(void) {
  at(cbAfterDelay, 5, after_delay);
  at(cbAfterDelay, 12, at_twelve);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
