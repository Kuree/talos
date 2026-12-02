// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim 2> %t/diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag

// A cbReadWriteSynch callback runs after its slot's NBA updates (Post-NBA,
// IEEE 1800-2023 Table 4-1, 4.4.3.4). Here it reads q and inc, makes a
// zero-delay put of inc + 1, which lands at the next Pre-NBA point (4.4.3.3,
// 38.34), and registers a cbReadOnlySynch for the end of the slot (Postponed,
// 38.36.2), which sees the new inc. The next rising edge adds the new inc to
// q. Neither the callbacks nor the put make the runtime take the design back
// from the generated code: the runtime never subscribes to a signal or queues
// an NBA update itself, and the generated code keeps running the always_ff
// (DIAG).
// DIAG: subscriptions_high_water=0 subscribers_examined=
// DIAG-SAME: nba_queue_enqueues=0 aot_state_fast_paths=
// DIAG-SAME: eval_dispatches={{[1-9]}}
// CHECK: rw t=15 q=2 inc=1
// CHECK-NEXT: ro t=15 q=2 inc=2
// CHECK-NEXT: rw t=35 q=6 inc=2
// CHECK-NEXT: ro t=35 q=6 inc=3
// CHECK-NEXT: final q=12 inc=3

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [7:0] q = 0, inc = 1;
  always #5 clk = !clk;
  always_ff @(posedge clk) q <= q + inc;
  initial #60 $finish;
  final $display("final q=%0d inc=%0d", q, inc);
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

static void at(PLI_INT32 reason, PLI_UINT32 delay,
               PLI_INT32 (*routine)(p_cb_data)) {
  s_vpi_time time = {vpiSimTime, 0, delay, 0};
  s_cb_data callback = {reason, routine, 0, &time, 0, 0, 0};
  assert(vpi_register_cb(&callback));
}

static PLI_INT32 read_only(p_cb_data data) {
  printf("ro t=%u q=%d inc=%d\n", data->time->low, get("top.q"),
         get("top.inc"));
  return 0;
}

static PLI_INT32 read_write(p_cb_data data) {
  printf("rw t=%u q=%d inc=%d\n", data->time->low, get("top.q"),
         get("top.inc"));
  s_vpi_value value = {vpiIntVal, {0}};
  value.value.integer = get("top.inc") + 1;
  s_vpi_time now = {vpiSimTime, 0, 0, 0};
  vpi_put_value(vpi_handle_by_name("top.inc", 0), &value, &now,
                vpiInertialDelay);
  assert(!vpi_chk_error(0));
  at(cbReadOnlySynch, 0, read_only);
  if (data->time->low < 30)
    at(cbReadWriteSynch, 20, read_write);
  return 0;
}

static void startup(void) { at(cbReadWriteSynch, 15, read_write); }
void (*vlog_startup_routines[])(void) = {startup, 0};
