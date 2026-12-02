// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34: a put scheduled with a delay lands like a nonblocking
// assignment in the NBA region of its time slot (4.4.2.4). en rises at t=24,
// between edges of the free-running clock, and falls at t=35, a rising edge:
// the flop clocked by that edge samples the old en (1), so the count stops
// at 2. vpi-put-inertial-value-change-edge-bytecode.sv makes the put from a
// cbValueChange on the clock.
// CHECK: t=25 count=1
// CHECK-NEXT: t=35 count=2
// CHECK-NEXT: final count=2 en=0

//--- design.sv
module top;
  logic clk = 0, en = 0;
  logic [7:0] count = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) if (en) count <= count + 8'd1;
  always @(count) $display("t=%0d count=%0d", $time, count);
  initial #60 $finish;
  final $display("final count=%0d en=%b", count, en);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>

static void put(int value, PLI_UINT32 delay) {
  s_vpi_value bits = {vpiIntVal, {0}};
  bits.value.integer = value;
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  vpi_put_value(vpi_handle_by_name("top.en", 0), &bits, &time,
                vpiTransportDelay);
  assert(!vpi_chk_error(0));
}

static PLI_INT32 schedule(p_cb_data unused) {
  (void)unused;
  put(1, 23);
  put(0, 34);
  return 0;
}

static void startup(void) {
  s_vpi_time time = {vpiSimTime, 0, 1, 0};
  s_cb_data callback = {cbAfterDelay, schedule, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
