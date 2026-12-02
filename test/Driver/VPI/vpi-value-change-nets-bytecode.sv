// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.36.1: cbValueChange occurs "after value change on some
// variables, any expression, or terminal". In a bytecode run a net's watch
// follows its resolved value: a continuous assignment (sum), wired-and
// resolution (anded, 6.6.3), and tri resolution of z and conflicting drivers
// to x (bus, 6.6.1). A net starts at z (6.7.1), so a driven net changes at
// time 0 and an undriven tri does not. The child's input port net c.in and
// the parent's w are one net; each handle gets its own callback, once per
// change, with its own object. A driver assigned its old value changes
// nothing (@3).
// CHECK-DAG: top.sum t=0 value=0/0
// CHECK-DAG: top.anded t=0 value=0/0
// CHECK-DAG: top.w t=0 value=0/0
// CHECK-DAG: top.c.in t=0 value=0/0
// CHECK: @1
// CHECK-DAG: top.sum t=1 value=f/0
// CHECK-DAG: top.w t=1 value=f/0
// CHECK-DAG: top.c.in t=1 value=f/0
// CHECK: @2
// CHECK-DAG: top.sum t=2 value=12/0
// CHECK-DAG: top.anded t=2 value=3/0
// CHECK: @3
// CHECK-NEXT: @4
// CHECK-NEXT: top.bus t=4 value=f/0
// CHECK-NEXT: @5
// CHECK-NEXT: top.bus t=5 value=f/c
// CHECK-NEXT: @6
// CHECK-NEXT: top.bus t=6 value=3/0
// CHECK-NEXT: @7
// CHECK-NEXT: changes=12

//--- design.sv
module child(input wire [7:0] in);
endmodule

module top;
  logic [7:0] a = 8'h00, b = 8'h00;
  logic ea = 1'b0, eb = 1'b0;
  wire [7:0] sum = a + b;
  wand [3:0] anded;
  assign anded = a[3:0];
  assign anded = b[3:0];
  tri [3:0] bus;
  assign bus = ea ? a[3:0] : 4'bz;
  assign bus = eb ? b[3:0] : 4'bz;
  wire [7:0] w = a;
  child c(.in(w));
  initial begin
    #1 $display("@1");
    a = 8'h0f;
    #1 $display("@2");
    b = 8'h03;
    #1 $display("@3");
    a = 8'h0f;
    #1 $display("@4");
    ea = 1'b1;
    #1 $display("@5");
    eb = 1'b1;
    #1 $display("@6");
    ea = 1'b0;
    #1 $display("@7");
    $finish;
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

static vpiHandle watch(const char *name) {
  vpiHandle object = vpi_handle_by_name((PLI_BYTE8 *)name, 0);
  assert(object && vpi_get(vpiType, object) == vpiNet);
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_vpi_value value = {0};
  value.format = vpiVectorVal;
  s_cb_data callback = {cbValueChange, changed, object, &time, &value, 0, 0};
  return vpi_register_cb(&callback);
}

static PLI_INT32 end(p_cb_data unused) {
  (void)unused;
  printf("changes=%u\n", calls);
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  const char *names[] = {"top.sum", "top.anded", "top.bus", "top.w",
                         "top.c.in"};
  for (unsigned i = 0; i != sizeof names / sizeof *names; ++i)
    assert(watch(names[i]));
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
