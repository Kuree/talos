// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=read -O3 %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// CHECK: cbAfterDelay read 5

//--- design.sv
module top;
  task show();
    int v;
    v = 5;
  endtask
  initial begin
    show();
    #5;
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>

static PLI_INT32 later(p_cb_data callback) {
  vpiHandle local = vpi_handle_by_name("top.show.v", NULL);
  if (!local)
    return 0;
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(local, &value);
  printf("cbAfterDelay read %d\n", (int)value.value.integer);
  return 0;
}

static PLI_INT32 start(p_cb_data callback) {
  s_vpi_time time = {vpiSimTime, 0, 2, 0};
  s_cb_data delayed = {cbAfterDelay, later, NULL, &time};
  vpi_register_cb(&delayed);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
