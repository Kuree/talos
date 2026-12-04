// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=read -O3 %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// CHECK: string f.vcd
// CHECK-NEXT: module top
// CHECK-NEXT: expression 5
// CHECK-NEXT: module top.u
// CHECK-NOT: extra argument

//--- design.sv
module child;
endmodule
module top;
  child u();
  int n = 4;
  initial $probe("f.vcd", top, 1 + n, u);
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>

static PLI_INT32 probe(PLI_BYTE8 *data) {
  vpiHandle args = vpi_iterate(vpiArgument, vpi_handle(vpiSysTfCall, NULL));
  vpiHandle arg = vpi_scan(args);
  s_vpi_value value = {vpiStringVal};
  vpi_get_value(arg, &value);
  printf("string %s\n", value.value.str);
  arg = vpi_scan(args);
  if (vpi_get(vpiType, arg) == vpiModule)
    printf("module %s\n", vpi_get_str(vpiFullName, arg));
  arg = vpi_scan(args);
  value.format = vpiIntVal;
  vpi_get_value(arg, &value);
  printf("expression %d\n", (int)value.value.integer);
  arg = vpi_scan(args);
  if (vpi_get(vpiType, arg) == vpiModule)
    printf("module %s\n", vpi_get_str(vpiFullName, arg));
  if (vpi_scan(args))
    printf("extra argument\n");
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {vpiSysTask, 0, "$probe", probe, 0, 0, 0};
  vpi_register_systf(&task);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
