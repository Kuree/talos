// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim > %t/out 2> %t/diag
// RUN: FileCheck %s < %t/out
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag
//
// A cocotb-style driver: a cbAfterDelay chain toggles the clock every half
// period and drives the next input on the falling edge (IEEE 1800-2023 38.34,
// lrm-2023.txt:73564-73565). Each put is an exact deposit on a root no
// process writes: the generated owners read the new value directly and are
// woken by the clock's own fanout, so no owner is transferred to its source
// route. The bytecode twin is vpi-owner-revocation-clock-put-bytecode.test.

// CHECK: sum=190 falls=20
// CHECK-NOT: {{.}}

// DIAG-NOT: talos-owner-{{transfer|rejoin}}
// DIAG: talos-owner-revocation owners=2 unscoped=0 revoked=0 transfers=0 rejoins=0

//--- design.sv
module top;
  // Driven only through VPI, as a cocotb clock and input driver do.
  bit clk;
  int data;
  int sum = 0, falls = 0;
  always_ff @(posedge clk) sum <= sum + data;
  always_ff @(negedge clk) falls <= falls + 1;
  final $display("sum=%0d falls=%0d", sum, falls);
endmodule

//--- plugin.c
#include "vpi_user.h"

static vpiHandle clk, data;
static int level, cycles;

static void put(vpiHandle object, int value) {
  s_vpi_value v = {vpiIntVal};
  v.value.integer = value;
  vpi_put_value(object, &v, 0, vpiNoDelay);
}

static PLI_INT32 finish(p_cb_data callback) {
  vpi_control(vpiFinish, 0);
  return 0;
}

// Each half period toggles the clock; the falling edge also drives the next
// input value. Twenty cycles, then finish.
static PLI_INT32 half_period(p_cb_data callback) {
  level = !level;
  put(clk, level);
  if (!level)
    put(data, ++cycles);
  s_vpi_time time = {vpiSimTime, 0, 5, 0};
  s_cb_data next = {cbAfterDelay, cycles == 20 && !level ? finish : half_period,
                    0, &time, 0};
  vpi_register_cb(&next);
  return 0;
}

static PLI_INT32 start(p_cb_data callback) {
  clk = vpi_handle_by_name("top.clk", 0);
  data = vpi_handle_by_name("top.data", 0);
  s_vpi_time time = {vpiSimTime, 0, 5, 0};
  s_cb_data next = {cbAfterDelay, half_period, 0, &time, 0};
  vpi_register_cb(&next);
  return 0;
}

static void entry(void) {
  s_cb_data cb = {cbStartOfSimulation, start};
  vpi_register_cb(&cb);
}

void (*vlog_startup_routines[])(void) = {entry, 0};
