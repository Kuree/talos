// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// A framed writer stores x twice per activation. Under read VPI its clean
// stores are plain native stores; a watch makes each later store publish
// (IEEE 1800-2023 38.36.1, lrm-2023.txt:74046: the callback occurs after
// each value change). A cbAfterDelay callback watches x from 12, so the
// activations at 13 and 23 deliver all four changes, in statement order
// (4.6(a), lrm-2023.txt:3829-3832). Later the writer's own calltf watches y
// in the middle of its activation (36.8.3, lrm-2023.txt:65055-65056): the two
// stores after the call each publish, and the one before it does not.
// CHECK: x=12 at 13
// CHECK-NEXT: x=22 at 13
// CHECK-NEXT: x=23 at 23
// CHECK-NEXT: x=33 at 23
// CHECK-NEXT: watching y=1 at 33
// CHECK-NEXT: y=2 at 33
// CHECK-NEXT: y=3 at 33
// CHECK-NEXT: done x=33 y=3
// CHECK-NOT: {{.}}

//--- design.sv
module top;
  int x = 0, y = 0;
  initial begin
    #3;
    repeat (3) begin
      x = x + 1;
      x = x + 10;
      #10;
    end
    y = 1;
    $watch_y;
    y = 2;
    y = 3;
    #1 $display("done x=%0d y=%0d", x, y);
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"

static vpiHandle handle(const char *name) {
  return vpi_handle_by_name((PLI_BYTE8 *)name, 0);
}

static PLI_INT32 changed(p_cb_data data) {
  vpi_printf("%s=%d at %u\n", (const char *)data->user_data,
             (int)data->value->value.integer, data->time->low);
  return 0;
}

static void watch(const char *name) {
  static s_vpi_time time = {vpiSimTime};
  static s_vpi_value value = {vpiIntVal};
  s_cb_data cb = {cbValueChange, changed, handle(name), &time, &value};
  cb.user_data = (PLI_BYTE8 *)(name + 4);
  vpi_register_cb(&cb);
}

static PLI_INT32 watch_x(p_cb_data data) {
  (void)data;
  watch("top.x");
  return 0;
}

static PLI_INT32 watch_y(PLI_BYTE8 *data) {
  (void)data;
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(handle("top.y"), &value);
  s_vpi_time now = {vpiSimTime};
  vpi_get_time(0, &now);
  vpi_printf("watching y=%d at %u\n", (int)value.value.integer, now.low);
  watch("top.y");
  return 0;
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  s_vpi_time time = {vpiSimTime, 0, 12, 0};
  s_cb_data cb = {cbAfterDelay, watch_x, 0, &time, 0};
  vpi_register_cb(&cb);
  return 0;
}

static void entry(void) {
  s_cb_data cb = {cbStartOfSimulation, start};
  vpi_register_cb(&cb);
  s_vpi_systf_data tf = {vpiSysTask, 0, "$watch_y", watch_y};
  vpi_register_systf(&tf);
}

void (*vlog_startup_routines[])(void) = {entry, 0};
