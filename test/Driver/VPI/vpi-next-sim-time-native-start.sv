// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=read %t/design.sv %t/plugin.so -o %t/read
// RUN: %t/read | FileCheck %s
// RUN: talos -O3 --vpi=full %t/design.sv %t/plugin.so -o %t/full
// RUN: %t/full | FileCheck %s

// IEEE 1800-2023 38.36.2: a cbNextSimTime callback registered at startup runs
// before the first events after time 0, here the first edge of clk. It is the
// last callback, so the generated clock loop takes the simulation from the
// runtime within that time slot.
// CHECK: next t=5
// CHECK-NEXT: q=200 fails=13

//--- design.sv
module top;
  bit clk;
  logic [7:0] q = 0;
  int fails;
  always #5 clk = ~clk;
  always_ff @(posedge clk) q <= q + 1;
  assert property (@(posedge clk) q % 16 != 3) else fails++;
  initial #2000 begin
    $display("q=%0d fails=%0d", q, fails);
    $finish(0);
  end
endmodule

//--- plugin.c
#include "vpi_user.h"
static PLI_INT32 next(p_cb_data data) {
  vpi_printf("next t=%u\n", data->time->low);
  return 0;
}
static void startup(void) {
  s_vpi_time time = {vpiSimTime, 0, 0, 0};
  s_cb_data data = {cbNextSimTime, next, 0, &time, 0, 0, 0};
  vpi_register_cb(&data);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
