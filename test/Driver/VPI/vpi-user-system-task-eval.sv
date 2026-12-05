// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// calltf reads the value written before the call and increments it in place.
// The no-delay put is visible to the following NBA's RHS. The callback
// registered by calltf sees the resulting NBA publication.
// CHECK: calltf read 40
// CHECK-NEXT: q changed to 41
// CHECK-NEXT: x=41 q=41

//--- design.sv
module top;
  bit go = 0;
  int x = 0, q = 0;
  always @(posedge go) begin
    x = 40;
    $bump;
    q <= x;
  end
  initial begin
    #1 go = 1;
    #1 $display("x=%0d q=%0d", x, q);
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <stdlib.h>

static PLI_INT32 changed(p_cb_data cb) {
  vpi_printf("q changed to %d\n", cb->value->value.integer);
  return 0;
}

static PLI_INT32 bump(PLI_BYTE8 *data) {
  (void)data;
  vpiHandle x = vpi_handle_by_name("top.x", NULL);
  vpiHandle q = vpi_handle_by_name("top.q", NULL);
  if (!x || !q)
    abort();
  s_vpi_time time = {.type = vpiSuppressTime};
  s_vpi_value watched = {.format = vpiIntVal};
  s_cb_data watch = {.reason = cbValueChange, .cb_rtn = changed, .obj = q,
                     .time = &time, .value = &watched};
  if (!vpi_register_cb(&watch))
    abort();
  s_vpi_value value = {.format = vpiIntVal};
  vpi_get_value(x, &value);
  vpi_printf("calltf read %d\n", value.value.integer);
  ++value.value.integer;
  vpi_put_value(x, &value, NULL, vpiNoDelay);
  return 0;
}

static void startup(void) {
  s_vpi_systf_data tf = {.type = vpiSysTask, .tfname = "$bump", .calltf = bump};
  vpi_register_systf(&tf);
}

void (*vlog_startup_routines[])(void) = {startup, NULL};
