// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=read -O3 %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// CHECK-DAG: top.gb[0] value 10
// CHECK-DAG: top.gb[1] value 11

//--- design.sv
module top;
  for (genvar i = 0; i != 2; ++i) begin : gb
    int data = i + 10;
    initial #1 $probe(data);
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>

static PLI_INT32 probe(PLI_BYTE8 *data) {
  vpiHandle call = vpi_handle(vpiSysTfCall, NULL);
  vpiHandle scope = vpi_handle(vpiScope, call);
  vpiHandle args = vpi_iterate(vpiArgument, call);
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(vpi_scan(args), &value);
  printf("%s value %d\n", vpi_get_str(vpiFullName, scope),
         (int)value.value.integer);
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {vpiSysTask, 0, "$probe", probe, 0, 0, 0};
  vpi_register_systf(&task);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
