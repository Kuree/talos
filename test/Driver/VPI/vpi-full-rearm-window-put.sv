// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s --match-full-lines

// IEEE 1800-2023 4.7, 9.4.2, 38.34, 38.36.1: from t=5, a and b pulse each
// other's inputs (evict and dirty), so a hands off to b within the time step.
// b's write of dirty calls a cbValueChange callback, which puts q while a is
// handed off; a has already read q. a's re-arm finds q changed and runs a
// again, so d_a follows the put. A cut of a after its evict writes would keep
// the q that a read before the put. A bytecode run publishes every store, as
// value-change callbacks on these variables need.
// CHECK: put q=5 t=5 evict=1
// CHECK-NEXT: q=5 d_a=6 d_b=0 evict=1 dirty=1

//--- design.sv
module top;
  logic [3:0] q = 0, d_a, d_b;
  logic evict, dirty, x = 0, y = 0;

  always_comb begin : a
    d_a = q;
    evict = 1'b0;
    if (x) evict = 1'b1;
    if (dirty) d_a = d_a + 4'd1;
  end

  always_comb begin : b
    d_b = q;
    dirty = 1'b0;
    if (evict) d_b = 4'd0;
    if (y) dirty = 1'b1;
  end

  initial begin
    #5;
    x = 1;
    y = 1;
    #5;
    $display("q=%0d d_a=%0d d_b=%0d evict=%b dirty=%b", q, d_a, d_b, evict,
             dirty);
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static vpiHandle q, evict;
static int done;

static PLI_INT32 dirtyChanged(p_cb_data data) {
  if (done || data->value->value.integer != 1)
    return 0;
  done = 1;
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(evict, &value);
  int a_ran = value.value.integer;
  value.value.integer = 5;
  vpi_put_value(q, &value, 0, vpiNoDelay);
  vpi_printf("put q=5 t=%u evict=%d\n", data->time->low, a_ran);
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  q = vpi_handle_by_name((PLI_BYTE8 *)"top.q", 0);
  evict = vpi_handle_by_name((PLI_BYTE8 *)"top.evict", 0);
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value format = {vpiIntVal};
  s_cb_data callback = {cbValueChange, dirtyChanged, 0, &time, &format, 0, 0};
  callback.obj = vpi_handle_by_name((PLI_BYTE8 *)"top.dirty", 0);
  vpi_register_cb(&callback);
  return 0;
}

static void boot(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {boot, 0};
