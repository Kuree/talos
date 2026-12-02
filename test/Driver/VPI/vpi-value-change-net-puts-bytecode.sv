// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.36.1 on nets that an application writes, in a bytecode
// run. A vpiNoDelay put "overrides the resolved value of the net. This value
// shall remain in effect until one of the drivers of the net changes value"
// (38.34): a put through the child's port name changes the parent's net (t=1),
// a put of the current value is no change (t=2, t=5), a driver assigned its
// old value leaves the put in place (t=3), and a changed driver resolves the
// net again (t=4). A force overrides every driver and a put, and its release
// assigns "the value determined by the drivers of the net" (10.6.2): the
// driver's later value (t=8), or z for the undriven top-level input port,
// which has no port kind and so is a net (23.2.2.3). Each callback runs after
// the put that caused it returns.
// CHECK: top.w t=0 value=11/0
// CHECK-NEXT: put top.c.in 10101010
// CHECK-NEXT: top.w t=1 value=aa/0
// CHECK-NEXT: put top.w 10101010
// CHECK-NEXT: top.w t=4 value=22/0
// CHECK-NEXT: put top.w 00100010
// CHECK-NEXT: force top.w 11110000
// CHECK-NEXT: top.w t=6 value=f0/0
// CHECK-NEXT: put top.w 00000001
// CHECK-NEXT: release top.w -> 00110011
// CHECK-NEXT: top.w t=8 value=33/0
// CHECK-NEXT: put top.in_port 00000101
// CHECK-NEXT: top.in_port t=9 value=5/0
// CHECK-NEXT: put top.in_port 00000101
// CHECK-NEXT: force top.in_port 11111111
// CHECK-NEXT: top.in_port t=10 value=ff/0
// CHECK-NEXT: release top.in_port -> zzzzzzzz
// CHECK-NEXT: top.in_port t=11 value=0/ff
// CHECK-NEXT: changes=8

//--- design.sv
module child(input wire [7:0] in);
endmodule

module top(input logic [7:0] in_port);
  logic [7:0] r = 8'h11;
  wire [7:0] w = r;
  child c(.in(w));
  import "DPI-C" context function void put(input string name,
                                           input string value);
  import "DPI-C" context function void force_net(input string name,
                                                 input string value);
  import "DPI-C" context function void release_net(input string name);
  initial begin
    #1 put("top.c.in", "10101010");
    #1 put("top.w", "10101010");
    #1 r = 8'h11;
    #1 r = 8'h22;
    #1 put("top.w", "00100010");
    #1 force_net("top.w", "11110000");
    #1 r = 8'h33;
    put("top.w", "00000001");
    #1 release_net("top.w");
    #1 put("top.in_port", "00000101");
    put("top.in_port", "00000101");
    #1 force_net("top.in_port", "11111111");
    #1 release_net("top.in_port");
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
  assert(data->reason == cbValueChange && data->obj && data->time &&
         data->value);
  ++calls;
  printf("%s t=%u value=%x/%x\n", vpi_get_str(vpiFullName, data->obj),
         data->time->low, data->value->value.vector[0].aval,
         data->value->value.vector[0].bval);
  return 0;
}

static void apply(const char *verb, const char *name, const char *bits,
                  PLI_INT32 flags) {
  s_vpi_value value = {vpiBinStrVal, {0}};
  value.value.str = (PLI_BYTE8 *)bits;
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value, 0, flags);
  s_vpi_error_info error = {0};
  assert(!vpi_chk_error(&error));
  printf("%s %s %s\n", verb, name, bits);
}

void put(const char *name, const char *bits) {
  apply("put", name, bits, vpiNoDelay);
}

void force_net(const char *name, const char *bits) {
  apply("force", name, bits, vpiForceFlag);
}

void release_net(const char *name) {
  s_vpi_value value = {vpiBinStrVal, {0}};
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value, 0,
                vpiReleaseFlag);
  s_vpi_error_info error = {0};
  assert(!vpi_chk_error(&error));
  printf("release %s -> %s\n", name, value.value.str);
}

static PLI_INT32 end(p_cb_data unused) {
  (void)unused;
  printf("changes=%u\n", calls);
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  const char *names[] = {"top.w", "top.in_port"};
  for (unsigned i = 0; i != sizeof names / sizeof *names; ++i) {
    vpiHandle object = vpi_handle_by_name((PLI_BYTE8 *)names[i], 0);
    assert(object && vpi_get(vpiType, object) == vpiNet);
    s_vpi_time time = {vpiSimTime, 0, 0, 0};
    s_vpi_value value = {0};
    value.format = vpiVectorVal;
    s_cb_data callback = {cbValueChange, changed, object, &time, &value, 0, 0};
    assert(vpi_register_cb(&callback));
  }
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
