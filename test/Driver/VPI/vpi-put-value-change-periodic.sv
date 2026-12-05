// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim 2> %t/diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag

// A cbValueChange callback on s, which follows the NBA update of q, makes a
// zero-delay vpiInertialDelay put of d when s becomes 102 at t=15 (IEEE
// 1800-2023 38.34, lrm-2023.txt:73558-73559). The put is due in Pre-NBA
// after the slot's NBA region has run, so the slot takes another pass:
// "while (any region in [Active ... Pre-Postponed] is nonempty)" (4.5,
// lrm-2023.txt:3774). It lands in that pass (4.4.3.3, lrm-2023.txt:3629), and
// the rising edge at 25 samples the new d. The watch transfers s's writer to
// its source route, so the runtime runs each slot instead of the design's
// generated clock loop (DIAG; see vpi-owner-revocation-periodic.sv). The
// bytecode twin is vpi-put-value-change-periodic-bytecode.test.
// CHECK: s t=0 s=100
// CHECK-NEXT: s t=5 s=101
// CHECK-NEXT: s t=15 s=102
// CHECK-NEXT: s t=25 s=103
// CHECK-NEXT: s t=35 s=104
// CHECK-NEXT: final d=20 q=4 seen='{5, 5, 20, 20}
// DIAG: talos-owner-transfer owner=0 reason=watch time=0
// DIAG-NEXT: talos-periodic-reject=dirty-environment

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [7:0] d = 5, q = 0, s;
  logic [7:0] seen[4];
  int n = 0;
  always #5 clk = !clk;
  always_ff @(posedge clk) begin
    q <= q + 8'd1;
    seen[n] <= d;
    n <= n + 1;
  end
  always_comb s = q + 8'd100;
  initial #42 $finish;
  final $display("final d=%0d q=%0d seen=%p", d, q, seen);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static vpiHandle d;

static PLI_INT32 changed(p_cb_data data) {
  printf("s t=%u s=%d\n", data->time->low, data->value->value.integer);
  if (data->value->value.integer != 102)
    return 0;
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = 20;
  s_vpi_time zero = {vpiSimTime, 0, 0, 0};
  vpi_put_value(d, &value, &zero, vpiInertialDelay);
  assert(!vpi_chk_error(0));
  return 0;
}

static PLI_INT32 start(p_cb_data unused) {
  (void)unused;
  d = vpi_handle_by_name("top.d", 0);
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_vpi_value value = {vpiIntVal, {0}};
  s_cb_data callback = {cbValueChange, changed, vpi_handle_by_name("top.s", 0),
                        &time, &value, 0, 0};
  assert(vpi_register_cb(&callback));
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}
void (*vlog_startup_routines[])(void) = {startup, 0};
