// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim > %t.out 2> %t.diag
// RUN: FileCheck %s --match-full-lines < %t.out
// RUN: FileCheck %s --check-prefix=PERIODIC < %t.diag
//
// At t=15 the change of wn registers the first watch on r while the
// exclusive periodic coordinator runs with its no-yield commit policy.
// The NBA of r belongs to that slot and must publish its change (IEEE
// 1800-2023 4.4.2.4 and 38.36.1, lrm-2023.txt:3534-3538 and 74046).
// The preparation counter records successful admission to the periodic
// loop. The absence of shared slot drains distinguishes the private loop.
//
// CHECK: wn=0 t=0
// CHECK-NEXT: wn=1 t=5
// CHECK-NEXT: wn=2 t=15
// CHECK-NEXT: r=2 t=15
// CHECK-NEXT: wn=3 t=25
// CHECK-NEXT: r=3 t=25
// CHECK-NEXT: wn=4 t=35
// CHECK-NEXT: r=4 t=35
// CHECK-NEXT: final a=4 r=4 wn=4
// CHECK-NOT: {{.}}
// PERIODIC: talos-signal-diagnostics {{.*}}aot_fallbacks=0 {{.*}}periodic_preparations={{[1-9][0-9]*}} periodic_clocks_high_water=1 periodic_slot_drains=0{{$}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk;
  int a = 0, a2 = 0, r = 0;
  wire [31:0] wn;
  assign wn = a2;
  always #5 clk = !clk;
  always_ff @(posedge clk) a <= a + 1;
  always @(a) a2 = a;
  always @(a) r <= r + 1;
  initial #42 $finish;
  final $display("final a=%0d r=%0d wn=%0d", a, r, wn);
endmodule

//--- plugin.c
#include "vpi_user.h"

static void watch(const char *name);

static PLI_INT32 changed(p_cb_data data) {
  const char *name = vpi_get_str(vpiName, data->obj);
  vpi_printf("%s=%d t=%u\n", name, (int)data->value->value.integer,
             data->time->low);
  static int watching;
  if (name[0] == 'w' && data->value->value.integer == 2 && !watching++)
    watch("top.r");
  return 0;
}

static void watch(const char *name) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data cb = {cbValueChange, changed,
                  vpi_handle_by_name((PLI_BYTE8 *)name, 0), &time, &value};
  vpi_register_cb(&cb);
  s_vpi_error_info error;
  if (vpi_chk_error(&error))
    vpi_printf("watch %s refused: %s\n", name, error.message);
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  watch("top.wn");
  return 0;
}

static void startup(void) {
  s_cb_data cb = {cbStartOfSimulation, start};
  vpi_register_cb(&cb);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
