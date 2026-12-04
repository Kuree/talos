// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// CHECK: compiletf value refused in state 1
// CHECK-NEXT: compiletf delay refused in state 1
// CHECK-NEXT: compiletf finish refused in state 1
// CHECK-NEXT: calltf value 3 delay 1

//--- design.sv
module top;
  int value = 3;
  logic x = 0;
  wire y;
  not #(1) g(y, x);
  initial $probe(value);
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>

static vpiHandle firstArgument(void) {
  vpiHandle args = vpi_iterate(vpiArgument, vpi_handle(vpiSysTfCall, NULL));
  vpiHandle arg = vpi_scan(args);
  vpi_release_handle(args);
  return arg;
}

static void report(const char *action) {
  s_vpi_error_info error;
  if (vpi_chk_error(&error))
    printf("compiletf %s refused in state %d\n", action, (int)error.state);
  else
    printf("compiletf %s accepted\n", action);
}

static PLI_INT32 compile(PLI_BYTE8 *data) {
  s_vpi_value value = {vpiIntVal};
  value.value.integer = 6;
  vpi_put_value(firstArgument(), &value, NULL, vpiNoDelay);
  report("value");
  s_vpi_time time[2] = {{.low = 4}, {.low = 4}};
  s_vpi_delay delay = {.da = time, .no_of_delays = 2, .time_type = vpiSimTime};
  vpi_put_delays(vpi_handle_by_name("top.g", NULL), &delay);
  report("delay");
  vpi_control(vpiFinish, 0);
  report("finish");
  return 0;
}

static PLI_INT32 probe(PLI_BYTE8 *data) {
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(firstArgument(), &value);
  s_vpi_time time[2] = {{0}, {0}};
  s_vpi_delay delay = {.da = time, .no_of_delays = 2, .time_type = vpiSimTime};
  vpi_get_delays(vpi_handle_by_name("top.g", NULL), &delay);
  printf("calltf value %d delay %u\n", (int)value.value.integer, time[0].low);
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {vpiSysTask, 0, "$probe", probe, compile, 0, 0};
  vpi_register_systf(&task);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
