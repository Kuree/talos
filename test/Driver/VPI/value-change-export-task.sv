// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos -O0 --vpi=full %t/top.sv %t/watch.so -o %t/o0 && %t/o0 | FileCheck %s
// RUN: talos -O3 --vpi=read %t/top.sv %t/watch.so -o %t/read && %t/read | FileCheck %s
// RUN: talos -O3 --vpi=full %t/top.sv %t/watch.so -o %t/full && %t/full | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode --vpi=full %t/top.sv %t/watch.so -o %t/bc && %t/bc | FileCheck %s

// Refusing value-change callbacks because the design has an exported DPI task
// names the exported task (IEEE 1800-2023 35.7, 38.36.1).
// CHECK: refused top.r: value change callbacks are not supported with exported task 'top.ex'
// CHECK-NEXT: refused top.g[2]: value change callbacks are not supported with exported task 'top.ex'
// CHECK-NEXT: 3 0

//--- top.sv
`timescale 1ns/1ns
module top;
  import "DPI-C" context task fetch();
  export "DPI-C" task ex;
  int g, r;
  task automatic ex();
    g[2] = 1;
    g[2] = 0;
  endtask
  initial begin
    #1 r = 1;
    #1 fetch();
    #1 r = 3;
    #1 $display("%0d %0d", r, g);
  end
endmodule

//--- watch.c
#include <vpi_user.h>

extern int ex(void);

static PLI_INT32 change(p_cb_data d) {
  (void)d;
  return 0;
}

static void watch(char *name) {
  s_vpi_time time = {.type = vpiSimTime};
  s_vpi_value value = {.format = vpiIntVal};
  s_cb_data cb = {.reason = cbValueChange, .cb_rtn = change,
                  .time = &time, .value = &value, .user_data = name,
                  .obj = vpi_handle_by_name(name, 0)};
  s_vpi_error_info error = {0};
  if (!vpi_register_cb(&cb) && vpi_chk_error(&error))
    vpi_printf("refused %s: %s\n", name, error.message);
}

static PLI_INT32 start(p_cb_data d) {
  (void)d;
  watch("top.r");
  watch("top.g[2]");
  return 0;
}

int fetch(void) { return ex(); }

static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {setup, 0};
