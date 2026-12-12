// REQUIRES: native-elf
// RUN: %split-file %S/vpi-watch-staged-nba-finish.sv %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read --execution-tier=native --native-scheduler=eval %s %t/plugin.so -o %t/sim
// RUN: %t/sim | FileCheck %s
//
// The first assignment can omit the leading, middle and trailing zero
// lanes. Its two changed lanes must both be visible to the callback, and
// vpiFinish must prevent the second assignment from restoring zero
// (IEEE 1800-2023 4.9.4 and 38.4, lrm-2023.txt:3924-3929,71263-71266).
//
// CHECK: registered t=15
// CHECK-NEXT: trip={{0{64}10{127}10{64} }}t=15
// CHECK-NEXT: final trip={{0{16}10{31}10{16} }}pair=000
// CHECK-NOT: {{.}}

module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, armed, go, trigger;
  bit [256:0] trip;
  logic [2:0] pair = '0;
  initial #11 armed = 1;
  initial repeat (4) #5 clk = !clk;
  always @(posedge clk) if (armed) begin
    trip <= (257'b1 << 64) | (257'b1 << 192);
    trip <= '0;
    go = 1;
  end
  always @(posedge go) trigger = 1;
  initial #22 $finish;
  final $display("final trip=%h pair=%b", trip, pair);
endmodule
