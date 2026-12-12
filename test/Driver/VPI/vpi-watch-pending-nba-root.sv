// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
// RUN: %t/sim +finish | FileCheck %s --check-prefix=FINISH
//
// At 5 the initial block stages q <= 1, then trigger = 1 runs the callback
// that registers the first watch on q, while that update is still pending.
// No HDL process reads q, so the runtime's NBA barrier commits the staged
// root with no static fanout to publish. The nonblocking assignment creates
// an event in the NBA region (IEEE 1800-2023 4.4.2.4, lrm-2023.txt:3537-3538),
// whose change of q is an update event (4.3, lrm-2023.txt:3404-3405), and the
// watch is called after it (38.36.1 cbValueChange, lrm-2023.txt:74046).
// With +finish that callback ends the simulation (vpi_control(vpiFinish),
// 38.4, lrm-2023.txt:71263-71266). The final procedure runs at that time,
// before cbEndOfSimulation (9.2.3, lrm-2023.txt:14212-14218,14230).

// CHECK: registered q=00000000 t=5
// CHECK-NEXT: q=00000001 live=00000001 t=5
// CHECK-NEXT: final q=00000001 t=6
// CHECK-NEXT: end q=00000001 changes=1
// CHECK-NOT: {{.}}
// FINISH: registered q=00000000 t=5
// FINISH-NEXT: q=00000001 live=00000001 t=5
// FINISH-NEXT: final q=00000001 t=5
// FINISH-NEXT: end q=00000001 changes=1
// FINISH-NOT: {{.}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, trigger;
  int unsigned edges;
  logic [7:0] q = '0;
  always #2 clk = !clk;
  always @(posedge clk) edges = edges + 1;
  initial begin
    #5 q <= 1;
    trigger = 1;
  end
  initial #6 $finish(0);
  final $display("final q=%b t=%0d", q, $time);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <assert.h>
#include <string.h>

static vpiHandle q;
static int changes;
static int finish;

static const char *live(void) {
  static s_vpi_value value = {vpiBinStrVal};
  vpi_get_value(q, &value);
  return value.value.str;
}

static void watch(vpiHandle object, PLI_INT32 (*routine)(p_cb_data)) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiBinStrVal};
  s_cb_data callback = {cbValueChange, routine, object, &time, &value};
  vpiHandle registered = object ? vpi_register_cb(&callback) : 0;
  assert(registered);
  (void)registered;
}

static PLI_INT32 changed(p_cb_data data) {
  ++changes;
  vpi_printf("q=%s live=%s t=%u\n", data->value->value.str, live(),
             data->time->low);
  if (finish)
    vpi_control(vpiFinish, 0);
  return 0;
}

static PLI_INT32 triggered(p_cb_data data) {
  watch(q, changed);
  vpi_printf("registered q=%s t=%u\n", live(), data->time->low);
  return 0;
}

static PLI_INT32 end(p_cb_data data) {
  (void)data;
  vpi_printf("end q=%s changes=%d\n", live(), changes);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  s_vpi_vlog_info info;
  if (vpi_get_vlog_info(&info))
    for (PLI_INT32 i = 1; i < info.argc; ++i)
      finish |= !strcmp(info.argv[i], "+finish");
  q = vpi_handle_by_name("top.q", 0);
  watch(vpi_handle_by_name("top.trigger", 0), triggered);
  s_cb_data done = {cbEndOfSimulation, end};
  vpi_register_cb(&done);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
