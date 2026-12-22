// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 38.36.1 on delayed nets in a bytecode run. With a net delay
// (n), "any value change that is to be applied to [the net] by some other
// statement shall be delayed" (10.3.3, 28.16); with a continuous assignment
// delay (d), the delay is the time "between a right-hand operand value change
// and the assignment made to the left-hand side" (10.3.3). Each callback comes
// when the change takes effect, 2 units later: the unknown start value of the
// delayed driver becomes 0 at t=2 (6.7.1), the rise
// at t=7 and the fall at t=17. The one-unit pulse at t=10 is shorter than the
// delay: its value "differs from the value currently scheduled to propagate",
// so that event "is descheduled", and the value after it "equals the current
// left-hand side value", so "no event is scheduled" (10.3.3 b, c, stated for
// continuous assignments; the net delay rejects the pulse the same way).
// Neither net changes at t=12 or t=13.
// CHECK-DAG: top.n t=0 value=1/1
// CHECK-DAG: top.d t=0 value=1/1
// CHECK-DAG: top.n t=2 value=0/0
// CHECK-DAG: top.d t=2 value=0/0
// CHECK: @5
// CHECK-DAG: top.n t=7 value=1/0
// CHECK-DAG: top.d t=7 value=1/0
// CHECK: @10
// CHECK-NEXT: @11
// CHECK-NEXT: @15
// CHECK-DAG: top.n t=17 value=0/0
// CHECK-DAG: top.d t=17 value=0/0
// CHECK: @20
// CHECK-NEXT: changes=8

//--- design.sv
module top;
  logic r = 1'b0;
  wire #2 n;
  assign n = r;
  wire d;
  assign #2 d = r;
  initial begin
    #5 $display("@5");
    r = 1'b1;
    #5 $display("@10");
    r = 1'b0;
    #1 $display("@11");
    r = 1'b1;
    #4 $display("@15");
    r = 1'b0;
    #5 $display("@20");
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

static PLI_INT32 end(p_cb_data unused) {
  (void)unused;
  printf("changes=%u\n", calls);
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  const char *names[] = {"top.n", "top.d"};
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
