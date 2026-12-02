// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// A cbValueChange (IEEE 1800-2023 38.36.1) on a net whose root is wider than
// 64 bits is not supported in a bytecode run: registration returns NULL with
// an error, and the net's later changes deliver no callback.
// CHECK: top.wide refused: value-change callback target or format is unavailable
// CHECK-NEXT: changes=0

//--- design.sv
module top;
  logic [64:0] r = '0;
  wire [64:0] wide = r;
  initial begin
    #1 r = {1'b1, 64'h1};
    #1 $finish;
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static unsigned calls;

static PLI_INT32 changed(p_cb_data data) {
  (void)data;
  ++calls;
  return 0;
}

static PLI_INT32 end(p_cb_data unused) {
  (void)unused;
  printf("changes=%u\n", calls);
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  vpiHandle object = vpi_handle_by_name((PLI_BYTE8 *)"top.wide", 0);
  assert(object && vpi_get(vpiType, object) == vpiNet &&
         vpi_get(vpiSize, object) == 65);
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_vpi_value value = {0};
  value.format = vpiVectorVal;
  s_cb_data callback = {cbValueChange, changed, object, &time, &value, 0, 0};
  s_vpi_error_info error = {0};
  assert(!vpi_register_cb(&callback) && vpi_chk_error(&error));
  printf("top.wide refused: %s\n", error.message);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {0};
  callback.reason = cbStartOfSimulation;
  callback.cb_rtn = start;
  assert(vpi_register_cb(&callback));
  callback.reason = cbEndOfSimulation;
  callback.cb_rtn = end;
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
