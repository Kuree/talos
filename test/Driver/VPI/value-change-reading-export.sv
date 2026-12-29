// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -shared -fPIC -I%resource_dir/include %t/watch.c -o %t/watch.so
// RUN: talos --vpi=read %t/design.sv %t/watch.so -o %t/read
// RUN: %t/read | FileCheck %s
// RUN: talos --vpi=full %t/design.sv %t/watch.so -o %t/full
// RUN: %t/full | FileCheck %s
// RUN: talos --execution-tier=bytecode --vpi=read %t/design.sv %t/watch.so -o %t/bc
// RUN: %t/bc | FileCheck %s

// IEEE 1800-2023 38.36.1, 35.5.3. The subscription sees both changes.
// A context import reads the final value through the export.
// CHECK: change 5 1
// CHECK-NEXT: change 15 2
// CHECK-NEXT: result 2

//--- design.sv
module top;
  bit clk;
  int q;
  always #5 clk = !clk;
  always @(posedge clk) q <= q + 1;
  import "DPI-C" context function int fetch();
  export "DPI-C" function readq;
  function automatic int peek();
    return q;
  endfunction
  function int readq();
    return peek();
  endfunction
  initial begin
    #17 $display("result %0d", fetch());
    $finish(0);
  end
endmodule

//--- watch.c
#include "vpi_user.h"
extern int readq(void);
int fetch(void) { return readq(); }
static PLI_INT32 change(p_cb_data data) {
  vpi_printf("change %u %d\n", data->time->low, data->value->value.integer);
  return 0;
}
static PLI_INT32 start(p_cb_data data) {
  static s_vpi_time t = {.type = vpiSimTime};
  static s_vpi_value v = {.format = vpiIntVal};
  s_cb_data watch = {.reason = cbValueChange, .cb_rtn = change,
                     .time = &t, .value = &v, .obj = vpi_handle_by_name("top.q", 0)};
  if (!vpi_register_cb(&watch))
    vpi_printf("registration failed\n");
  return 0;
}
static void setup(void) {
  s_cb_data cb = {.reason = cbStartOfSimulation, .cb_rtn = start};
  vpi_register_cb(&cb);
}
void (*vlog_startup_routines[])(void) = {setup, 0};
