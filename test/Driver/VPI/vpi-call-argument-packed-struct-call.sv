// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --top=top --vpi=full -O0 %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 37.42 and 37.59: a call argument that is itself a function
// call is that call's occurrence. fs returns a packed structure, which is
// integral (6.11.1) but which this lowering does not type yet (known gap), so
// g's arguments are not reflected. The design still starts.

// CHECK:      g args: none
// CHECK-NEXT: y=1

//--- design.sv
module top;
  typedef struct packed { logic [3:0] a; logic [3:0] b; } pair_t;
  int y;
  function automatic pair_t fs(int a); return '{a[3:0], 4'h1}; endfunction
  function automatic int g(pair_t a, int b); return b; endfunction
  initial begin
    y = g(fs(1), y + 1);
    $display("y=%0d", y);
  end
endmodule

//--- plugin.c
#include <stdio.h>
#include "vpi_user.h"
#include "sv_vpi_user.h"

static void show(vpiHandle statement) {
  vpiHandle call = vpi_handle(vpiRhs, statement);
  if (!call)
    return;
  printf("%s args:", vpi_get_str(vpiName, call));
  vpiHandle arguments = vpi_iterate(vpiArgument, call);
  if (!arguments)
    printf(" none");
  for (vpiHandle argument; arguments && (argument = vpi_scan(arguments));)
    printf(" %s", vpi_get_str(vpiType, argument));
  printf("\n");
}

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  vpiHandle top = vpi_handle_by_name("top", NULL);
  vpiHandle processes = vpi_iterate(vpiProcess, top);
  for (vpiHandle process; processes && (process = vpi_scan(processes));) {
    vpiHandle block = vpi_handle(vpiStmt, process);
    vpiHandle statements = block ? vpi_iterate(vpiStmt, block) : NULL;
    for (vpiHandle statement; statements && (statement = vpi_scan(statements));)
      if (vpi_get(vpiType, statement) == vpiAssignment)
        show(statement);
  }
  fflush(stdout);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
