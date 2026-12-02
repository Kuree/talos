// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.34: a scheduled put lands as a vpiNoDelay put of its
// value would at that time. Puts made at t=1 land at t=3 on a forced variable
// and a forced net, which ignore them: a force overrides the variable "until a
// release procedural statement is executed" and the net's drivers likewise
// (10.6.2). At the releases at t=5 the variable "shall maintain its current
// value until the next procedural assignment" and the net "shall immediately
// be assigned the value determined by the drivers of the net"; the puts that
// landed during the force left nothing behind. The puts that land at t=8
// change both. Bytecode resolves the forced net on another path:
// vpi-put-delayed-forced-bytecode.test.
// CHECK: t=4 v=55 w=55
// CHECK-NEXT: t=6 v=55 w=11
// CHECK-NEXT: t=9 v=66 w=77

//--- design.sv
module top;
  logic [7:0] v = 8'h11, r = 8'h11;
  wire [7:0] w = r;
  initial begin
    force v = 8'h55;
    force w = 8'h55;
    #4 $display("t=4 v=%h w=%h", v, w);
    #1 release v;
    release w;
    #1 $display("t=6 v=%h w=%h", v, w);
    #3 $display("t=9 v=%h w=%h", v, w);
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>

static void put(const char *name, int value, PLI_UINT32 delay) {
  s_vpi_value bits = {vpiIntVal, {0}};
  bits.value.integer = value;
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &bits, &time,
                vpiPureTransportDelay);
  assert(!vpi_chk_error(0));
}

static PLI_INT32 schedule(p_cb_data unused) {
  (void)unused;
  put("top.v", 0x22, 2);
  put("top.w", 0x33, 2);
  put("top.v", 0x66, 7);
  put("top.w", 0x77, 7);
  return 0;
}

static void startup(void) {
  s_vpi_time time = {vpiSimTime, 0, 1, 0};
  s_cb_data callback = {cbAfterDelay, schedule, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
