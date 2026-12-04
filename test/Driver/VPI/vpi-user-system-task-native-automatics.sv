// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=full -O3 %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 37.43: the calltf of a user-defined system task reads the
// automatic variables of every scope enclosing its call. Native lowering
// copies the bodies of always_ff and always_comb procedures into eval bodies
// and outlined fragments; their calls still read the live automatics. A for
// loop variable is automatic (12.7.1).
// CHECK: comb t=1
// CHECK-NEXT: ff i=0 a=0
// CHECK-NEXT: ff i=1 a=0
// CHECK-NEXT: comb t=3
// CHECK-NEXT: ff i=0 a=1
// CHECK-NEXT: ff i=1 a=1
// CHECK-NEXT: d=3

//--- design.sv
module top;
  logic clk = 0;
  int a = 0;
  logic [3:0] c = 0, d;
  always #1 clk = ~clk;
  always_ff @(posedge clk) for (int i = 0; i < 2; i++) $probe("ff", i, a);
  always_ff @(posedge clk) a <= a + 1;
  always_comb begin : comb
    automatic logic [3:0] t = c ^ 4'h1;
    $probe("comb", t);
    d = t;
  end
  initial begin
    #2 c = 2;
    #2 $display("d=%0d", d);
    $finish;
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>

static PLI_INT32 probe(PLI_BYTE8 *data) {
  (void)data;
  vpiHandle args = vpi_iterate(vpiArgument, vpi_handle(vpiSysTfCall, NULL));
  s_vpi_value value = {vpiStringVal};
  vpi_get_value(vpi_scan(args), &value);
  printf("%s", value.value.str);
  for (vpiHandle arg; (arg = vpi_scan(args));) {
    value.format = vpiIntVal;
    vpi_get_value(arg, &value);
    printf(" %s=%d", vpi_get_str(vpiName, arg), (int)value.value.integer);
  }
  printf("\n");
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {vpiSysTask, 0, "$probe", probe, 0, 0, 0};
  vpi_register_systf(&task);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
