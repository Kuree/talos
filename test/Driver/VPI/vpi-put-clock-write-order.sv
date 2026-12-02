// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
// RUN: talos -O3 --vpi=full --mlir-timing %t/calendar.sv %t/plugin.so -o %t/calendar 2> %t/plan.log
// RUN: FileCheck %s --check-prefix=PLAN < %t/plan.log
// RUN: %t/calendar | FileCheck %s

// A callback writes clk2 at once (vpiNoDelay), which wakes
// always_ff @(posedge clk2) q <= d, and also schedules work for the slot's
// Pre-NBA point (IEEE 1800-2023 4.4.3.3): a zero-delay put of q (38.34),
// which lands like a nonblocking assignment made before the always_ff's own,
// or a cbNBASynch callback. The always_ff samples d first, and its NBA update
// of q comes after the Pre-NBA point (4.5), so q ends up as d each time:
// - t=5, cbReadWriteSynch: puts q = 91, then writes clk2.
// - t=15, cbReadWriteSynch: writes clk2, then puts q = 92.
// - t=25, cbAtEndOfSimTime: writes clk2, then puts q = 93.
// - t=35, cbReadWriteSynch: writes clk2 and registers a cbNBASynch, which
//   still reads the old q and then writes q = 94 at once.
// - t=45, cbAfterDelay (Pre-Active, Table 4-1): the same as t=35.
// A cbAfterDelay callback between the cases lowers clk2 and sets the next d.
// calendar.sv adds a clocked process that updates a real variable. The
// generated clocked code does not take that process over, so this design
// runs on the runtime's calendar (PLAN): before it commits its NBA updates,
// the generated code asks the runtime to run the slot's earlier work, and the
// Pre-NBA point must not be skipped there.
// vpi-put-clock-write-order-bytecode.test runs the same checks on bytecode.
// PLAN: talos eval runtime-calendar eligibility: {{.*}} eligible=1
// CHECK: ro t=5 q=5
// CHECK-NEXT: ro t=15 q=6
// CHECK-NEXT: ro t=25 q=7
// CHECK-NEXT: nba t=35 q=7 d=8
// CHECK-NEXT: ro t=35 q=8
// CHECK-NEXT: nba t=45 q=8 d=9
// CHECK-NEXT: ro t=45 q=9
// CHECK-NEXT: final q=9

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic clk2 = 0;
  logic [7:0] d = 5, q = 0;
  always #5 clk = !clk;
  always_ff @(posedge clk2) q <= d;
  initial #50 $finish;
  final $display("final q=%0d", q);
endmodule

//--- calendar.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic clk2 = 0;
  logic [7:0] d = 5, q = 0;
  real edges = 0.0;
  always #5 clk = !clk;
  always_ff @(posedge clk2) q <= d;
  initial forever begin
    @(posedge clk);
    edges += 1.0;
  end
  initial #50 $finish;
  final $display("final q=%0d edges=%0.1f", q, edges);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static int get(const char *name) {
  s_vpi_value value = {vpiIntVal, {0}};
  vpi_get_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value);
  return value.value.integer;
}

static void put(const char *name, int number, PLI_INT32 mode) {
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = number;
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  vpi_put_value(vpi_handle_by_name((PLI_BYTE8 *)name, 0), &value, &now, mode);
  assert(!vpi_chk_error(0));
}

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 read_only(p_cb_data data) {
  printf("ro t=%u q=%d\n", data->time->low, get("top.q"));
  return 0;
}

static PLI_INT32 nba(p_cb_data data) {
  printf("nba t=%u q=%d d=%d\n", data->time->low, get("top.q"),
         get("top.d"));
  put("top.q", 94, vpiNoDelay);
  return 0;
}

static PLI_INT32 put_then_write(p_cb_data unused) {
  (void)unused;
  put("top.q", 91, vpiInertialDelay);
  put("top.clk2", 1, vpiNoDelay);
  at(cbReadOnlySynch, 0, read_only);
  return 0;
}

static PLI_INT32 write_then_put(p_cb_data data) {
  put("top.clk2", 1, vpiNoDelay);
  put("top.q", data->time->low == 15 ? 92 : 93, vpiInertialDelay);
  at(cbReadOnlySynch, 0, read_only);
  return 0;
}

static PLI_INT32 write_then_nba(p_cb_data unused) {
  (void)unused;
  put("top.clk2", 1, vpiNoDelay);
  at(cbNBASynch, 0, nba);
  at(cbReadOnlySynch, 0, read_only);
  return 0;
}

static PLI_INT32 next_case(p_cb_data unused) {
  (void)unused;
  put("top.clk2", 0, vpiNoDelay);
  put("top.d", get("top.d") + 1, vpiNoDelay);
  return 0;
}

static void startup(void) {
  at(cbReadWriteSynch, 5, put_then_write);
  at(cbAfterDelay, 10, next_case);
  at(cbReadWriteSynch, 15, write_then_put);
  at(cbAfterDelay, 20, next_case);
  at(cbAtEndOfSimTime, 25, write_then_put);
  at(cbAfterDelay, 30, next_case);
  at(cbReadWriteSynch, 35, write_then_nba);
  at(cbAfterDelay, 40, next_case);
  at(cbAfterDelay, 45, write_then_nba);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
