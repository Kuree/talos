// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34, 21.2.1.3: at t=12 a put gives src four Z bits, and a
// transport-delayed put due at 16 keeps the runtime scheduler running across
// the rising edge at 15. The flop takes the Z bits there, and the display at
// every later falling edge prints them as z (6.3.1). The runtime's NBA commit
// must report that change of knownness: the display's two-state copy would
// otherwise keep running and print 0 for each Z bit.
// CHECK: t=10 r=11
// CHECK-NEXT: t=20 r=zf
// CHECK-NEXT: t=30 r=zf
// CHECK-NEXT: t=40 r=zf

//--- design.sv
module top;
  logic clk = 0;
  logic [7:0] src = 8'h11, r = 0, dummy = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) r <= src;
  always @(negedge clk) $display("t=%0d r=%h", $time, r);
  initial #40 $finish;
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>

static void put(const char *name, PLI_INT32 aval, PLI_INT32 bval, int flag,
                PLI_UINT32 delay) {
  s_vpi_vecval vector = {aval, bval};
  s_vpi_value value = {vpiVectorVal, {0}};
  value.value.vector = &vector;
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value,
                flag == vpiNoDelay ? 0 : &time, flag);
  assert(!vpi_chk_error(0));
}

static PLI_INT32 at12(p_cb_data unused) {
  (void)unused;
  put("top.src", 0x0f, 0xf0, vpiNoDelay, 0);
  put("top.dummy", 1, 0, vpiTransportDelay, 4);
  return 0;
}

static void startup(void) {
  s_vpi_time time = {vpiSimTime, 0, 12, 0};
  s_cb_data callback = {cbAfterDelay, at12, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
