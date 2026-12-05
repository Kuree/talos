// REQUIRES: native-elf
// RUN: %split-file %S/vpi-watch-staged-nba.sv %t
// RUN: %split-file %s %t/periodic
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O3 --vpi=full %t/periodic/design.sv %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %S/vpi-watch-staged-nba.sv
//
// Free-running clocks: the generated clock loop runs the edges, and commits
// the updates the owners of a and b staged before the watches were
// registered. Each watch still receives the change, at its time (see
// vpi-watch-staged-nba.sv, whose plugin and checks this test shares).

//--- design.sv
module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, clk2;
  int a = 0, w = 0, b = 0;
  always #5 clk = !clk;
  always #5 clk2 = !clk2;
  always_ff @(posedge clk) a <= a + 1;
  always @(posedge clk2) w = w + 1;
  always_ff @(posedge clk) b <= b + 1;
  initial #32 $finish;
  final $display("final a=%0d w=%0d b=%0d", a, w, b);
endmodule
