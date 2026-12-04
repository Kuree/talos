// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos --top=top --vpi=full -O0 %t/a.sv %t/b.sv %t/plugin.so -o %t/sim
// RUN: cd %t && %t/sim | FileCheck %s --implicit-check-not='$shadow'
// RUN: FileCheck %s --check-prefix=VCD --implicit-check-not='$shadow' < %t/shadow.vcd

// Same-named compilation-unit functions and unnamed-block variables get a
// private `.$shadow.<n>` compiler path component. No public name shows it, and
// an item of an unnamed block (IEEE 1800-2023 9.3.4) never takes the name of
// the module variable it shadows, whichever is declared first.

// CHECK: top.x scope=vpiModule
// CHECK-NEXT: variable top.x
// CHECK-NEXT: end
// CHECK-DAG: A f
// CHECK-DAG: B f

// VCD: $scope module top $end
// VCD-DAG: $var {{[a-z]+}} 32 {{.*}} x [31:0] $end
// VCD-DAG: $var {{[a-z]+}} 32 {{.*}} x [31:0] $end
// VCD: $upscope $end

//--- a.sv
function automatic void f();
  $display("A %m");
endfunction
module top;
  other o();
  initial begin
    int x;
    x = 2;
  end
  int x = 1;
  initial begin
    $dumpfile("shadow.vcd");
    $dumpvars(1, top);
    f();
  end
endmodule

//--- b.sv
function automatic void f();
  $display("B %m");
endfunction
module other;
  initial #1 f();
endmodule

//--- plugin.c
#include "vpi_user.h"
#include <stdio.h>

static PLI_INT32 start(p_cb_data data) {
  (void)data;
  vpiHandle x = vpi_handle_by_name("top.x", NULL);
  if (x) {
    // vpi_get_str results share one buffer.
    printf("%s", vpi_get_str(vpiFullName, x));
    printf(" scope=%s\n", vpi_get_str(vpiType, vpi_handle(vpiScope, x)));
  }
  vpiHandle variables =
      vpi_iterate(vpiVariables, vpi_handle_by_name("top", NULL));
  for (vpiHandle variable; variables && (variable = vpi_scan(variables));)
    printf("variable %s\n", vpi_get_str(vpiFullName, variable));
  printf("end\n");
  fflush(stdout);
  return 0;
}

static void startup(void) {
  s_cb_data callback = {cbStartOfSimulation, start};
  vpi_register_cb(&callback);
}

void (*vlog_startup_routines[])(void) = {startup, 0};
