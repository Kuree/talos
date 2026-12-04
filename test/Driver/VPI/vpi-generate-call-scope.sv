// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --top=top --vpi=full -O0 %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 37.85: a gen scope contains its processes, so it is the
// vpiScope of the calls in them, whether the call is a statement or an operand
// of one. The design must start with both kinds of call; the plugin prints the
// call statements.

// CHECK: vpiTaskCall t scope=vpiGenScope top.gb
// CHECK-NEXT: vpiSysTaskCall $display scope=vpiGenScope top.gb
// CHECK-NEXT: vpiSysTaskCall $display scope=vpiGenScope top.gl[0]
// CHECK-NEXT: vpiSysTaskCall $display scope=vpiGenScope top.gl[1]
// CHECK-DAG: task in top.t
// CHECK-DAG: display 2
// CHECK-DAG: loop 0
// CHECK-DAG: loop 1

//--- design.sv
module top;
  int y;
  task automatic t;
    $display("task in %m");
  endtask
  function automatic int f(int a);
    return a + 1;
  endfunction
  if (1) begin : gb
    initial begin
      t();
      $display("display %0d", 2);
      y = f(1);
    end
  end
  for (genvar g = 0; g < 2; g++) begin : gl
    initial $display("loop %0d", g);
  end
endmodule

//--- plugin.c
#include <stdio.h>
#include "vpi_user.h"
#include "sv_vpi_user.h"

static void show(vpiHandle call) {
  if (vpi_get(vpiType, call) == vpiAssignment)
    return;
  vpiHandle scope = vpi_handle(vpiScope, call);
  printf("%s ", vpi_get_str(vpiType, call));
  printf("%s ", vpi_get_str(vpiName, call));
  printf("scope=%s ", scope ? vpi_get_str(vpiType, scope) : "none");
  printf("%s\n", scope ? vpi_get_str(vpiFullName, scope) : "none");
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle processes = vpi_iterate(vpiProcess, top);
  for (vpiHandle process; processes && (process = vpi_scan(processes));) {
    vpiHandle body = vpi_handle(vpiStmt, process);
    if (vpi_get(vpiType, body) != vpiBegin) {
      show(body);
      continue;
    }
    vpiHandle statements = vpi_iterate(vpiStmt, body);
    for (vpiHandle stmt; statements && (stmt = vpi_scan(statements));)
      show(stmt);
  }
  fflush(stdout);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {0};
  callback.reason = cbStartOfSimulation;
  callback.cb_rtn = start;
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
