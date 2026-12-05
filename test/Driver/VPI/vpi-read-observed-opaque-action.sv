// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -O2 -nostdlib -shared -fPIC -I%resource_dir/include %t/task.c -o %t/task.so
// RUN: talos -O3 --vpi=read --mlir-timing %t/top.sv %t/task.so -o %t/native 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t/native | FileCheck %s

// A user system task can use the action process's inherited random state.
// Keep its monitor separate even when both monitors wait on the same edge.
// PLAN: talos observed kernels: kernels=0 members=0
// PLAN: talos observed kernel rejection: random state or opaque effect = 1
// CHECK-DAG: VPI action
// CHECK-DAG: HDL action

//--- top.sv
module top;
  bit clk;
  a: assert property (@(posedge clk) 1'b1) $report_action;
  b: assert property (@(posedge clk) 1'b1) $display("HDL action");
  initial begin
    #5 clk = 1;
    #1 $finish;
  end
endmodule

//--- task.c
#include "vpi_user.h"
#include <assert.h>
#include <stdio.h>

static PLI_INT32 report_action(PLI_BYTE8 *data) {
  assert(vpi_handle(vpiSysTfCall, NULL));
  puts("VPI action");
  return 0;
}

static void startup(void) {
  s_vpi_systf_data task = {.type = vpiSysTask, .tfname = "$report_action",
                          .calltf = report_action};
  assert(vpi_register_systf(&task));
}

void (*vlog_startup_routines[])(void) = {startup, NULL};
