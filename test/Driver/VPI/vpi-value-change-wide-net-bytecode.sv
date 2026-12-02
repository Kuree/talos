// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// A cbValueChange (IEEE 1800-2023 38.36.1) on a net whose root is wider than
// 64 bits is delivered in a bytecode run, with the net's new value. The net
// follows r through a continuous assignment: it goes from X to 0 at t=0 and to
// {1'b1, 64'h1} at t=1, one callback each with the vector words of the 65-bit
// value (aval/bval per word, high word first). Writing r the same value at
// t=2 changes nothing and delivers nothing.
// CHECK: top.wide t=0 00000000/00000000 00000000/00000000 00000000/00000000
// CHECK-NEXT: top.wide t=1 00000001/00000000 00000000/00000000 00000001/00000000
// CHECK-NEXT: changes=2

//--- design.sv
module top;
  logic [64:0] r = '0;
  wire [64:0] wide = r;
  initial begin
    #1 r = {1'b1, 64'h1};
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
  ++calls;
  const s_vpi_vecval *words = data->value->value.vector;
  printf("%s t=%u %08x/%08x %08x/%08x %08x/%08x\n",
         vpi_get_str(vpiFullName, data->obj), data->time->low, words[2].aval,
         words[2].bval, words[1].aval, words[1].bval, words[0].aval,
         words[0].bval);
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
  assert(vpi_register_cb(&callback));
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
