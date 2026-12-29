// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos -O3 --vpi=read %t/top.sv %t/watch.so -o %t/sim
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t/sim > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag
// RUN: talos -O3 --execution-tier=bytecode --vpi=read %t/top.sv %t/watch.so -o %t/bc && %t/bc | FileCheck %s

// The first store publishes a change. The next 99 do no work for the
// runtime. A later timer still runs at its own deadline (38.36.1–2).
// CHECK: changed 4 1
// CHECK-NEXT: alarm 801
// CHECK-NEXT: final 1
// DIAG: talos-vpi-read quiet_actors=99{{$}}

//--- top.sv
`timescale 1ns/1ns
module top;
  bit clk, q;
  always #4 clk = !clk;
  always @(posedge clk) q = 1;
  initial begin
    #803 $display("final %b", q);
    $finish(0);
  end
endmodule

//--- watch.c
#include <vpi_user.h>
static PLI_INT32 changed(p_cb_data d) {
  vpi_printf("changed %u %d\n", d->time->low, d->value->value.integer);
  return 0;
}
static PLI_INT32 alarm(p_cb_data d) {
  vpi_printf("alarm %u\n", d->time->low);
  return 0;
}
static PLI_INT32 start(p_cb_data d) {
  s_vpi_time t = {.type = vpiSimTime};
  s_vpi_value v = {.format = vpiIntVal};
  s_cb_data watch = {.reason = cbValueChange, .cb_rtn = changed,
                     .obj = vpi_handle_by_name("top.q", 0),
                     .time = &t, .value = &v};
  vpi_register_cb(&watch);
  s_vpi_time when = {.type = vpiSimTime, .low = 801};
  s_cb_data timer = {.reason = cbAfterDelay, .cb_rtn = alarm, .time = &when};
  vpi_register_cb(&timer);
  return 0;
}
static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {setup, 0};
