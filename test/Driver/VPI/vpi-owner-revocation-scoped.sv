// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim > %t/out 2> %t/diag
// RUN: FileCheck %s < %t/out
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag
//
// Each intervention transfers exactly the generated owners whose roots it
// touches to their source route, and only those (IEEE 1800-2023 10.6.2,
// lrm-2023.txt:16462; 38.34, lrm-2023.txt:73566-73570; 38.36.1,
// lrm-2023.txt:74046). The five owners sit on five clock edges:
//   0: a_q (reads a)     a is forced at startup and released at 12
//   1: b_q (reads b)     b is forced inside c_q's first value-change callback
//   2: c_q               watched from 22 by a cbAfterDelay callback
//   3: e_q               watched from inside c_q's first callback (at 28)
//   4: d_q               never touched: stays native throughout
// A release lets its owner rejoin (no other hold). The watches end with the
// simulation. The bytecode twin is vpi-owner-revocation-scoped-bytecode.test.

// A released variable keeps its forced value until the next procedural
// assignment (10.6.2, lrm-2023.txt:16488-16491).
// CHECK: c_q=3
// CHECK-NEXT: e_q=3
// CHECK-NEXT: c_q=4
// CHECK-NEXT: e_q=4
// CHECK-NEXT: c_q=5
// CHECK-NEXT: e_q=5
// CHECK-NEXT: a=2 b=3 a_q=10 b_q=11 c_q=5 d_q=5 e_q=5
// CHECK-NOT: {{.}}

// DIAG-NOT: talos-owner-{{transfer|rejoin}} owner=4
// DIAG: talos-owner-transfer owner=0 reason=dirty time=0
// DIAG-NEXT: talos-owner-rejoin owner=0 reason=clean time=12
// DIAG-NEXT: talos-owner-transfer owner=2 reason=watch time=22
// DIAG-NEXT: talos-owner-transfer owner=1 reason=dirty time=28
// DIAG-NEXT: talos-owner-transfer owner=3 reason=watch time=28
// DIAG-NOT: talos-owner-{{transfer|rejoin}} owner=4
// DIAG: talos-owner-revocation owners=5 unscoped=0 revoked=1 transfers=4 rejoins=3

//--- design.sv
module top;
  bit clk = 0, clk2 = 0, clk3 = 0;
  int a = 1, b = 1;
  int a_q = 0, b_q = 0, c_q = 0, d_q = 0, e_q = 0;
  // Five owners, one per clock edge. Only d_q's owner sees no intervention.
  always_ff @(posedge clk) a_q <= a_q + a;
  always_ff @(negedge clk) b_q <= b_q + b;
  always_ff @(posedge clk2) c_q <= c_q + 1;
  always_ff @(negedge clk2) e_q <= e_q + 1;
  always_ff @(posedge clk3) d_q <= d_q + 1;
  initial repeat (10) #5 clk = ~clk;
  initial #3 repeat (10) #5 clk2 = ~clk2;
  initial #4 repeat (10) #5 clk3 = ~clk3;
  initial begin
    #60;
    $display("a=%0d b=%0d a_q=%0d b_q=%0d c_q=%0d d_q=%0d e_q=%0d", a, b, a_q,
             b_q, c_q, d_q, e_q);
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static vpiHandle handle(const char *name) {
  return vpi_handle_by_name((PLI_BYTE8 *)name, 0);
}

static void put(const char *name, int value, PLI_INT32 flags) {
  s_vpi_value v = {vpiIntVal};
  v.value.integer = value;
  s_vpi_time t = {vpiSimTime, 0, 0, 0};
  vpi_put_value(handle(name), &v, &t, flags);
}

static void watch(const char *name, PLI_INT32 (*routine)(p_cb_data)) {
  static s_vpi_time time = {vpiSuppressTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data cb = {cbValueChange, routine, handle(name), &time, &value};
  vpi_register_cb(&cb);
}

static PLI_INT32 e_changed(p_cb_data data) {
  vpi_printf("e_q=%d\n", (int)data->value->value.integer);
  return 0;
}

// The first change of c_q forces b and starts watching e_q from inside the
// callback.
static int c_changes;
static PLI_INT32 c_changed(p_cb_data data) {
  vpi_printf("c_q=%d\n", (int)data->value->value.integer);
  if (++c_changes == 1) {
    put("top.b", 3, vpiForceFlag);
    watch("top.e_q", e_changed);
  }
  return 0;
}

static PLI_INT32 release_a(p_cb_data data) {
  put("top.a", 0, vpiReleaseFlag);
  return 0;
}

static PLI_INT32 watch_c(p_cb_data data) {
  watch("top.c_q", c_changed);
  return 0;
}

static void after(PLI_INT32 (*routine)(p_cb_data), PLI_UINT32 delay) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data cb = {cbAfterDelay, routine, 0, &time, 0};
  vpi_register_cb(&cb);
}

static PLI_INT32 start(p_cb_data data) {
  put("top.a", 2, vpiForceFlag);
  after(release_a, 12);
  after(watch_c, 22);
  return 0;
}

static void entry(void) {
  s_cb_data cb = {cbStartOfSimulation, start};
  vpi_register_cb(&cb);
}

void (*vlog_startup_routines[])(void) = {entry, 0};
