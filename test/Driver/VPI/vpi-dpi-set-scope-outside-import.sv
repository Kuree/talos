// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: timeout 600 %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: timeout 600 talos --vpi=read -O1 %t/design.sv %t/plugin.so -o %t/sim
// RUN: timeout 300 %t/sim | FileCheck %s

// CHECK: saved scope=1
// CHECK-NEXT: outside scope get=0 set=0 get_after=0
// CHECK-NEXT: restored scope=1

//--- design.sv
module top;
  import "DPI-C" context function void save_scope();
  import "DPI-C" context function void check_scope();
  initial begin
    save_scope();
    #2 check_scope();
    $finish;
  end
endmodule

//--- plugin.c
#include <svdpi.h>
#include <vpi_user.h>

static svScope saved;

void save_scope(void) {
  saved = svGetScope();
  vpi_printf("saved scope=%d\n", saved != 0);
}

void check_scope(void) {
  vpi_printf("restored scope=%d\n", saved && svGetScope() == saved);
}

static PLI_INT32 outside(p_cb_data cb) {
  svScope before = svGetScope();
  svScope previous = svSetScope(saved);
  svScope after = svGetScope();
  vpi_printf("outside scope get=%d set=%d get_after=%d\n",
             before != 0, previous != 0, after != 0);
  return 0;
}

static void setup(void) {
  s_vpi_time delay = {.type = vpiSimTime, .low = 1};
  s_cb_data cb = {.reason = cbAfterDelay, .cb_rtn = outside, .time = &delay};
  vpi_register_cb(&cb);
}

void (*vlog_startup_routines[])(void) = {setup, 0};
