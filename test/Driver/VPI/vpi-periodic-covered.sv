// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -O2 -shared -fPIC -nostdlib -I%resource_dir/include %t/client.c -o %t/client.so
// RUN: talos -O3 -fno-lto --two-state --vpi=read %t/top.sv %t/client.so -o %t/native
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/native 2>%t/diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=READ < %t/diag

// Attach in Pre-Active at the fifth edge. The child and source both have
// generated readers. The runtime listener stays armed across the handoff.
// IEEE 1800-2023, Table 4-1 and 38.36.1, lrm-2023.txt:4026,74046-74048.
// Four projected edges each save two direct row visits. Once the watch is
// attached, read restores the copy actor and full hands off its owners.
// READ: talos-read-clock-views selected=1 candidates=1
// READ: aot_fanout_entries=11{{ }}
// FULL: aot_fanout_entries=20{{ }}
// CHECK: edge 5 1
// CHECK-NEXT: edge 10 0
// CHECK-NEXT: edge 15 1
// CHECK-NEXT: edge 20 0
// CHECK-NEXT: watch 25 1
// CHECK-NEXT: edge 25 1
// CHECK-NEXT: watch 30 0
// CHECK-NEXT: edge 30 0
// CHECK-NEXT: watch 35 1
// CHECK-NEXT: edge 35 1
// CHECK-NEXT: watch 40 0
// CHECK-NEXT: edge 40 0
// CHECK-NEXT: counts 4 4 4

//--- top.sv
module leaf(input wire cp);
  timeunit 1ns; timeprecision 1ns;
  int up, down;
  always @(posedge cp) up <= up + 1;
  always @(negedge cp) down <= down + 1;
  initial repeat (8) begin
    @(cp);
    $display("edge %0t %b", $time, cp);
  end
endmodule
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  always #5 clk = !clk;
  leaf u(clk);
  int ticks;
  always @(posedge clk) ticks <= ticks + 1;
  initial repeat (4) @(negedge clk);
  initial #42 $finish;
  final $display("counts %0d %0d %0d", ticks, u.up, u.down);
endmodule

//--- client.c
#include "sv_vpi_user.h"
#include <assert.h>
#include <stdio.h>
static PLI_INT32 changed(p_cb_data cb) {
  printf("watch %u %d\n", cb->time->low, cb->value->value.integer);
  return 0;
}
static PLI_INT32 attach(p_cb_data data) {
  s_vpi_time time = {.type = vpiSimTime};
  s_vpi_value value = {.format = vpiIntVal};
  s_cb_data cb = {.reason = cbValueChange, .cb_rtn = changed,
                  .obj = vpi_handle_by_name("top.u.cp", 0),
                  .time = &time, .value = &value};
  assert(cb.obj && vpi_register_cb(&cb));
  return 0;
}
static PLI_INT32 start(p_cb_data data) {
  s_vpi_time time = {.type = vpiSimTime, .low = 25};
  s_cb_data cb = {.reason = cbAfterDelay, .cb_rtn = attach, .time = &time};
  assert(vpi_register_cb(&cb));
  return 0;
}
static void init(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  assert(vpi_register_cb(&cb));
}
void (*vlog_startup_routines[])(void) = {init, 0};
