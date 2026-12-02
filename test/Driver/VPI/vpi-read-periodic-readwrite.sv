// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim 2> %t/diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG < %t/diag
// RUN: talos -O0 --vpi=read --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/vm
// RUN: %t/vm | FileCheck %s

// With --vpi=read the generated code can run a free-running clock over many
// edges in one loop (periodic_preparations below). A cbReadWriteSynch
// callback still runs in its own slot, after that slot's NBA updates
// (Post-NBA, IEEE 1800-2023 Table 4-1, 4.4.3.4), and a cbReadOnlySynch
// registered from it runs later in the same slot (Postponed, 4.4.2.9,
// 38.36.2). So at t=15 and t=35 (rising edges) both see the counter q just
// updated, and at t=20 and t=40 (falling edges) both see it unchanged. Each
// cbReadWriteSynch registers the next one 20 later. These callbacks only
// read, and the runtime does not take the design back from the generated
// code for them: it never subscribes to a signal or queues an NBA update
// itself (DIAG). The bytecode run prints the same values.
// DIAG: subscriptions_high_water=0 subscribers_examined=
// DIAG-SAME: nba_queue_enqueues=0 aot_state_fast_paths=
// DIAG-SAME: periodic_preparations={{[1-9]}}
// CHECK: rw t=15 clk=1 q=2 c=4
// CHECK-NEXT: ro t=15 clk=1 q=2 c=4
// CHECK-NEXT: rw t=20 clk=0 q=2 c=4
// CHECK-NEXT: ro t=20 clk=0 q=2 c=4
// CHECK-NEXT: rw t=35 clk=1 q=4 c=8
// CHECK-NEXT: ro t=35 clk=1 q=4 c=8
// CHECK-NEXT: rw t=40 clk=0 q=4 c=8
// CHECK-NEXT: ro t=40 clk=0 q=4 c=8
// CHECK-NEXT: final q=6 c=12

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  logic [7:0] q = 0, c;
  always #5 clk = !clk;
  always_ff @(posedge clk) q <= q + 8'd1;
  always_comb c = q * 8'd2;
  initial #60 $finish;
  final $display("final q=%0d c=%0d", q, c);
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

static void show(const char *what, p_cb_data data) {
  printf("%s t=%u clk=%d q=%d c=%d\n", what, data->time->low, get("top.clk"),
         get("top.q"), get("top.c"));
}

static PLI_INT32 read_only(p_cb_data data) {
  show("ro", data);
  return 0;
}

static PLI_INT32 read_write(p_cb_data data) {
  show("rw", data);
  at(cbReadOnlySynch, 0, read_only);
  if (data->time->low < 30)
    at(cbReadWriteSynch, 20, read_write);
  return 0;
}

static void startup(void) {
  at(cbReadWriteSynch, 15, read_write);
  at(cbReadWriteSynch, 20, read_write);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
