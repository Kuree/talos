// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: not talos --top=top --vpi=full -O0 %t/design.sv %t/plugin.so -o %t/sim 2>&1 | FileCheck %s

// IEEE 1800-2023 37.42 detail 7: a system task argument is evaluated only when
// an application asks for its value with vpi_get_value. VPI supports live time
// queries but cannot invoke arbitrary source functions on demand. An argument
// containing such a function call is refused at compile time.

// CHECK: design.sv":4:21): error: argument 1 of user-defined system task '$probe' contains a function call, which VPI cannot evaluate when the application reads the argument (known limitation)
// CHECK-NOT: see current operation

//--- design.sv
module top;
  int y = 7;
  function automatic time read_value(); return time'(y); endfunction
  initial #5 $probe($time + read_value(), y);
endmodule

//--- plugin.c
#include "vpi_user.h"
static PLI_INT32 calltf(PLI_BYTE8 *data) {
  (void)data;
  return 0;
}
static void startup(void) {
  s_vpi_systf_data task = {vpiSysTask, 0, "$probe", calltf, 0, 0, 0};
  vpi_register_systf(&task);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
