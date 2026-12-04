// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=read -O3 %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// CHECK: time 2 stime 2 realtime 1.6 expression 3
// CHECK-NEXT: time 3 stime 3 realtime 3.2 expression 4

//--- design.sv
module top;
  timeunit 10ns;
  timeprecision 1ns;
  initial repeat (2) begin
    #1.6;
    $probe($time, $stime, $realtime, $time + 1);
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>

static PLI_INT32 probe(PLI_BYTE8 *data) {
  vpiHandle args = vpi_iterate(vpiArgument, vpi_handle(vpiSysTfCall, NULL));
  const PLI_INT32 kinds[] = {
      vpiSysFuncCall, vpiSysFuncCall, vpiSysFuncCall, vpiOperation};
  const char *labels[] = {"time", "stime", "realtime", "expression"};
  for (unsigned i = 0; i < sizeof(kinds) / sizeof(*kinds); ++i) {
    vpiHandle arg = vpi_scan(args);
    s_vpi_value value = {i == 2 ? vpiRealVal : vpiIntVal};
    if (vpi_get(vpiType, arg) != kinds[i])
      return 0;
    vpi_get_value(arg, &value);
    if (vpi_chk_error(NULL))
      return 0;
    printf("%s%s ", i ? " " : "", labels[i]);
    if (i == 2)
      printf("%.1f", value.value.real);
    else
      printf("%d", (int)value.value.integer);
  }
  printf("\n");
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {vpiSysTask, 0, "$probe", probe, 0, 0, 0};
  vpi_register_systf(&task);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
