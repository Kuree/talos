// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim > %t/output 2>&1
// RUN: FileCheck %s --match-full-lines < %t/output

// IEEE 1800-2023 36.8.2 (lines 65044–65051) describes compiletf argument
// checking. 38.4 (lines 71263–71266) executes $finish after the routine
// returns. Table 20-1 (lines 40758–40768) requires time and location at level 1.
// CHECK-NOT: process
// CHECK: compiletf finish returned 1
// CHECK-NEXT: $finish: {{.*}}design.sv:4: simulation time 0
// CHECK-NOT: process

//--- design.sv
module top;
  initial begin
    $display("process ran");
    $check_argument();
  end
endmodule

//--- plugin.c
#include "sv_vpi_user.h"
#include <stdio.h>

static PLI_INT32 check_argument(PLI_BYTE8 *data) {
  vpiHandle call = vpi_handle(vpiSysTfCall, NULL);
  vpiHandle args = vpi_iterate(vpiArgument, call);
  if (args)
    vpi_release_handle(args);
  else
    fprintf(stderr, "compiletf finish returned %d\n",
            (int)vpi_control(vpiFinish, 1));
  vpi_release_handle(call);
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {
      .type = vpiSysTask, .tfname = "$check_argument", .compiletf = check_argument};
  vpi_register_systf(&task);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
