// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --top=top --vpi=full -O0 %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s

// IEEE 1800-2023 6.21 and 9.3.4: the items of an unnamed block cannot be
// referenced hierarchically, even when no other declaration has their display
// name. They stay reachable through their unnamed begin or fork.

// CHECK:      top.x NULL
// CHECK-NEXT: top.y NULL
// CHECK-NEXT: top.f.z NULL
// CHECK-NEXT: top.nb.w vpiIntVar
// CHECK-DAG:  vpiBegin: top.x line 3
// CHECK-DAG:  vpiBegin: top.x line 7
// CHECK-DAG:  vpiFork: top.y line 11
// CHECK-DAG:  vpiNamedBegin: top.nb.w line 14

//--- design.sv
module top;
  initial begin
    int x;
    x = 1;
  end
  initial begin
    int x;
    x = 2;
  end
  initial fork
    int y;
  join
  initial begin : nb
    int w;
  end
  function automatic void f();
    begin
      static int z;
    end
  endfunction
endmodule

//--- plugin.c
#include <stdio.h>
#include "vpi_user.h"
#include "sv_vpi_user.h"

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  static const char *names[] = {"top.x", "top.y", "top.f.z", "top.nb.w"};
  for (int i = 0; i != 4; ++i) {
    vpiHandle item = vpi_handle_by_name((PLI_BYTE8 *)names[i], NULL);
    printf("%s %s\n", names[i], item ? vpi_get_str(vpiType, item) : "NULL");
  }
  vpiHandle processes =
      vpi_iterate(vpiProcess, vpi_handle_by_name("top", NULL));
  for (vpiHandle process; processes && (process = vpi_scan(processes));) {
    vpiHandle block = vpi_handle(vpiStmt, process);
    vpiHandle items = vpi_iterate(vpiVariables, block);
    for (vpiHandle item; items && (item = vpi_scan(items));) {
      // vpi_get_str results share one buffer.
      printf("%s: ", vpi_get_str(vpiType, block));
      printf("%s line %d\n", vpi_get_str(vpiFullName, item),
             (int)vpi_get(vpiLineNo, item));
    }
  }
  fflush(stdout);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
