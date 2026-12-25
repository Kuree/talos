// REQUIRES: native-elf
// RUN: %split-file %s %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O2 --vpi=full %t/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
//
// The first time step with work has a forked process, two clocks and a net, and
// a callback is registered for the NBA region of a later step. The processes
// that run before the update of that first step do so before the compiled
// schedule is entered (IEEE 1800-2023 4.4.3.3, 4.5, 38.36.2).

// CHECK: 3 a=0 b=0 g=0 y=0 n=1{{$}}
// CHECK-NEXT: 8 a=1 b=1 g=1 y=0 n=1{{$}}
// CHECK-NEXT: 13 a=0 b=0 g=1 y=0 n=1{{$}}
// CHECK-NEXT: 18 a=1 b=1 g=0 y={{[01]}} n={{[01]}}{{$}}

//--- design.sv
module top;
  bit a, b, g, x, n;
  logic y = 0;
  assign n = ~y;
  always @(posedge a) g <= ~g;
  always @(posedge b) begin x <= ~x; y <= ~a; end
  always #5 b = ~b;
  initial begin fork begin #5; end join_none end
  always @(posedge g) y <= ~a;
  always #5 a = ~a;
  initial begin
    #3;
    repeat (8) begin
      $display("%0t a=%0d b=%0d g=%0d y=%0d n=%0d", $time, a, b, g, y, n);
      #5;
    end
    $finish;
  end
endmodule

//--- plugin.c
#include "vpi_user.h"
static PLI_INT32 pre(p_cb_data data) {
  vpiHandle object = vpi_handle_by_name("top.x", 0);
  s_vpi_value value = {.format = vpiIntVal};
  value.value.integer = 1;
  vpi_put_value(object, &value, 0, vpiNoDelay);
  return 0;
}
static PLI_INT32 start(p_cb_data data) {
  s_vpi_time at = {vpiSimTime, 0, 20, 0};
  s_cb_data nba = {cbNBASynch, pre, 0, &at, 0, 0, 0};
  vpi_register_cb(&nba);
  return 0;
}
static void startup(void) {
  s_cb_data data = {cbStartOfSimulation, start, 0, 0, 0, 0, 0};
  vpi_register_cb(&data);
}
void (*vlog_startup_routines[])(void) = {startup, 0};
