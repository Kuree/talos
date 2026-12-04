// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=full --execution-tier=bytecode %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// CHECK: calltf system call 1
// CHECK-NEXT: value-change system call 0

//--- design.sv
module top;
  int value = 0;
  initial begin
    #1 $probe(value);
    $display("design value %0d", value);
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>

static PLI_INT32 changed(p_cb_data callback) {
  printf("value-change system call %d\n", !!vpi_handle(vpiSysTfCall, NULL));
  return 0;
}

static PLI_INT32 probe(PLI_BYTE8 *data) {
  vpiHandle call = vpi_handle(vpiSysTfCall, NULL);
  printf("calltf system call %d\n", !!call);
  vpiHandle args = vpi_iterate(vpiArgument, call);
  vpiHandle value = vpi_scan(args);
  vpi_release_handle(args);
  s_vpi_time time = {vpiSimTime};
  s_vpi_value reported = {vpiIntVal};
  s_cb_data callback = {.reason = cbValueChange, .cb_rtn = changed,
                        .obj = value, .time = &time, .value = &reported};
  vpi_register_cb(&callback);
  s_vpi_value replacement = {vpiIntVal};
  replacement.value.integer = 7;
  vpi_put_value(value, &replacement, NULL, vpiNoDelay);
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {vpiSysTask, 0, "$probe", probe, 0, 0, 0};
  vpi_register_systf(&task);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
