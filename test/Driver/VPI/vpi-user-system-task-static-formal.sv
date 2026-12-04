// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=read -O3 %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// CHECK: top.show.v = 5
// CHECK-NEXT: top.show.v = 7
// CHECK-NEXT: top.get.w = 9

//--- design.sv
module top;
  task show(input int v);
    $probe(v);
  endtask
  function void get(input int w);
    $probe(w);
  endfunction
  initial begin
    show(5);
    show(7);
    get(9);
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>

static PLI_INT32 probe(PLI_BYTE8 *data) {
  vpiHandle args = vpi_iterate(vpiArgument, vpi_handle(vpiSysTfCall, NULL));
  vpiHandle formal = vpi_scan(args);
  s_vpi_value value = {vpiIntVal};
  vpi_get_value(formal, &value);
  printf("%s = %d\n", vpi_get_str(vpiFullName, formal),
         (int)value.value.integer);
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {vpiSysTask, 0, "$probe", probe, 0, 0, 0};
  vpi_register_systf(&task);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
