// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read --two-state --top=top %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// CHECK: foreach collection=vector function scope=1
// CHECK-NEXT: count=3

//--- design.sv
module top;
  function int count_bits(input logic [3:0] vector);
    count_bits = 0;
    foreach (vector[i])
      count_bits += int'(vector[i]);
  endfunction

  initial begin
    $display("count=%0d", count_bits(4'b1011));
    $finish;
  end
endmodule

//--- plugin.c
#include <stdio.h>
#include "sv_vpi_user.h"

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  vpiHandle function = vpi_handle_by_name("top.count_bits", NULL);
  vpiHandle body = function ? vpi_handle(vpiStmt, function) : NULL;
  vpiHandle statements = body ? vpi_iterate(vpiStmt, body) : NULL;
  for (vpiHandle stmt; statements && (stmt = vpi_scan(statements));) {
    if (vpi_get(vpiType, stmt) != vpiForeachStmt)
      continue;
    vpiHandle variables = vpi_iterate(vpiVariables, stmt);
    vpiHandle collection = variables ? vpi_scan(variables) : NULL;
    if (collection) {
      vpiHandle scope = vpi_handle(vpiScope, collection);
      printf("foreach collection=%s function scope=%d\n",
             vpi_get_str(vpiName, collection),
             scope && vpi_compare_objects(scope, function));
    }
  }
  return 0;
}

static void startup(void) {
  s_cb_data registration = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&registration);
}

void (*vlog_startup_routines[])(void) = {startup, NULL};
