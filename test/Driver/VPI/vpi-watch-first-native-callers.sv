// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s --check-prefix=CHECK --check-prefix=UNHELD --implicit-check-not=p= --implicit-check-not=q=
//
// A first native watch begins only where the runtime holds the activation
// that calls VPI, which then publishes each change itself: a calltf, whose
// activation an eval plan hands to the runtime, the callback of a put it
// makes, and (in the twins vpi-watch-first-native-callers-aot.test and
// vpi-watch-first-native-callers-bytecode.test) a context import. The watch on
// r and s precedes their writer, which the calltf's caller wakes later in the
// same sweep. Under eval, the context import's caller is an owner the
// generated coordinator runs, so neither it nor the callback of its put may
// begin a watch; its put still lands.

// CHECK: edge 10
// CHECK-DAG: w=1 t=15
// CHECK-DAG: w=2 t=15
// UNHELD-DAG: watch top.p refused
// UNHELD-DAG: watch top.q refused
// CHECK-DAG: r=2 t=15
// CHECK-DAG: s=4 t=15
// HELD-DAG: p=6 t=15
// HELD-DAG: q=8 t=15
// CHECK: edge 20
// CHECK-DAG: r=3 t=25
// CHECK-DAG: s=6 t=25
// HELD-DAG: p=9 t=25
// HELD-DAG: q=12 t=25
// CHECK: edge 30
// CHECK: final r=3 s=6 p=9 q=12

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, go;
  int n = 0, r = 0, s = 0, p = 0, q = 0, w = 0;
  initial repeat (6) #5 clk = !clk;
  import "DPI-C" context function void enter();
  always @(posedge clk) n <= n + 1;
  always @(posedge clk) begin
    if (n == 1) $poke;
    go = !go;
  end
  always @(go) begin
    r <= r + 1;
    s <= s + 2;
  end
  always @(posedge clk) if (n == 1) enter();
  always_ff @(posedge clk) begin
    p <= p + 3;
    q <= q + 4;
  end
  always @(negedge clk) $display("edge %0t", $time);
  final $display("final r=%0d s=%0d p=%0d q=%0d", r, s, p, q);
endmodule

//--- plugin.c
#include "vpi_user.h"

static vpiHandle watch(const char *name);

static PLI_INT32 changed(p_cb_data data) {
  const char *name = vpi_get_str(vpiName, data->obj);
  vpi_printf("%s=%d t=%u\n", name, (int)data->value->value.integer,
             data->time->low);
  // Nested in the put of the calltf (1) or of the import (2).
  if (name[0] == 'w')
    watch(data->value->value.integer == 1 ? "top.s" : "top.q");
  return 0;
}

static vpiHandle watch(const char *name) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data cb = {cbValueChange, changed,
                  vpi_handle_by_name((PLI_BYTE8 *)name, 0), &time, &value};
  vpiHandle handle = vpi_register_cb(&cb);
  s_vpi_error_info error;
  if (vpi_chk_error(&error))
    vpi_printf("watch %s refused\n", name);
  return handle;
}

static void put(int value) {
  s_vpi_value next = {vpiIntVal};
  next.value.integer = value;
  vpi_put_value(vpi_handle_by_name("top.w", 0), &next, 0, vpiNoDelay);
}

static PLI_INT32 poke(PLI_BYTE8 *data) {
  (void)data;
  watch("top.r");
  put(1);
  return 0;
}

void enter(void) {
  watch("top.p");
  put(2);
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  watch("top.w");
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {vpiSysTask, 0, "$poke", poke};
  vpi_register_systf(&task);
  s_cb_data cb = {cbStartOfSimulation, start};
  vpi_register_cb(&cb);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
