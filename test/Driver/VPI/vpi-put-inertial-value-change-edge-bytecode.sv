// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34: a zero-delay vpiInertialDelay put made from a
// cbValueChange on a rising clock lands in the NBA region of that time slot
// (4.4.2.4), so the flop clocked by that edge samples the old d, as for a
// nonblocking assignment made at the edge: no race with the flop's process.
// The next edge samples the put's value. The cbValueChange of the landed put
// on d schedules a zero-delay put to e, which lands in the same time slot.
// CHECK: posedge t=5 put d=22
// CHECK-NEXT: readonly t=5 d=22 q=11 e=22
// CHECK-NEXT: posedge t=15 put d=33
// CHECK-NEXT: readonly t=15 d=33 q=22 e=33

//--- design.sv
module top;
  logic clk = 0;
  logic [7:0] d = 8'h11, q = 0, e = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) q <= d;
  initial #20 $finish;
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

static PLI_INT32 read_only(p_cb_data data) {
  printf("readonly t=%u d=%x q=%x e=%x\n", data->time->low, get("top.d"),
         get("top.q"), get("top.e"));
  return 0;
}

static PLI_INT32 d_changed(p_cb_data data) {
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  vpi_put_value(vpi_handle_by_name("top.e", 0), data->value, &now,
                vpiInertialDelay);
  assert(!vpi_chk_error(0));
  return 0;
}

static PLI_INT32 clock_changed(p_cb_data data) {
  if (data->value->value.integer != 1)
    return 0;
  s_vpi_value next = {vpiIntVal, {0}};
  next.value.integer = get("top.d") + 0x11;
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  vpi_put_value(vpi_handle_by_name("top.d", 0), &next, &now, vpiInertialDelay);
  assert(!vpi_chk_error(0));
  printf("posedge t=%u put d=%x\n", data->time->low, next.value.integer);
  s_cb_data callback = {cbReadOnlySynch, read_only, 0, &now, 0, 0, 0};
  assert(vpi_register_cb(&callback));
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_vpi_value value = {vpiIntVal, {0}};
  s_cb_data callback = {cbValueChange, clock_changed,
                        vpi_handle_by_name("top.clk", 0), &time, &value, 0, 0};
  assert(vpi_register_cb(&callback));
  s_cb_data on_d = {cbValueChange, d_changed, vpi_handle_by_name("top.d", 0),
                    &time, &value, 0, 0};
  assert(vpi_register_cb(&on_d));
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
