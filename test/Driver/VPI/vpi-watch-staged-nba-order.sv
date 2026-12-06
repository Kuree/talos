// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --execution-tier=native --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
// RUN: %t/sim +startup | FileCheck %s --check-prefix=STARTUP
// RUN: %t/sim +late | FileCheck %s --check-prefix=STARTUP
//
// At 15 the clocked owner stages target <= 1 and level <= 1, then go wakes the
// owner whose trigger = 1 registers the first watches on target and level.
// Their writers publish from then on, so the owner go2 wakes next queues its
// target <= 2 and level <= 0 with the runtime while the coordinator still
// holds the earlier updates. Nonblocking assignments are performed in the
// order executed (IEEE 1800-2023 4.6(b), lrm-2023.txt:3833; 10.4.2,
// lrm-2023.txt:16255-16258): both watches see 1 and then the later value, and
// the later value is final, including level's return to its old value
// (38.36.1, lrm-2023.txt:74046).
// With +startup only go2 is watched. Its reader uses the source route
// even though target and level are unwatched and their first writes are
// eligible for generated staging. With +late the watch on go2 is installed
// after those first writes are already staged, so the source route joins
// behind the generated prefix.

// CHECK: registered t=15
// CHECK-NEXT: target=1 t=15
// CHECK-NEXT: level=1 t=15
// CHECK-NEXT: target=2 t=15
// CHECK-NEXT: level=0 t=15
// CHECK-NEXT: final target=2 level=0
// CHECK-NOT: {{.}}
// STARTUP: registered t=15
// STARTUP-NEXT: final target=2 level=0
// STARTUP-NOT: {{.}}

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, armed, go, go2, trigger;
  int target = 0, level = 0;
  initial #11 armed = 1;
  initial repeat (4) #5 clk = !clk;
  always @(posedge clk) if (armed) begin
    target <= 1;
    level <= 1;
    go = 1;
  end
  always @(posedge go) begin
    trigger = 1;
    go2 = 1;
  end
  always @(posedge go2) begin
    target <= 2;
    level <= 0;
  end
  initial #22 $finish;
  final $display("final target=%0d level=%0d", target, level);
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <string.h>

static int startup_only;
static int late_watch;

static void watch(const char *name, PLI_INT32 (*routine)(p_cb_data)) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data callback = {cbValueChange, routine,
                        vpi_handle_by_name((PLI_BYTE8 *)name, 0), &time,
                        &value};
  if (!vpi_register_cb(&callback))
    vpi_printf("watch %s refused\n", name);
}

static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("%s=%d t=%u\n", vpi_get_str(vpiName, data->obj),
             (int)data->value->value.integer, data->time->low);
  return 0;
}

static PLI_INT32 ignore(p_cb_data data) { return 0; }

static PLI_INT32 triggered(p_cb_data data) {
  if (late_watch) {
    watch("top.go2", ignore);
  } else if (!startup_only) {
    watch("top.target", changed);
    watch("top.level", changed);
  }
  vpi_printf("registered t=%u\n", data->time->low);
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  s_vpi_vlog_info info;
  if (vpi_get_vlog_info(&info)) {
    for (int i = 0; i < info.argc; ++i) {
      startup_only |= !strcmp(info.argv[i], "+startup");
      late_watch |= !strcmp(info.argv[i], "+late");
    }
  }
  watch(startup_only ? "top.go2" : "top.trigger", triggered);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
