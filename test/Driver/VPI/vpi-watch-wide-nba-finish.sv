// REQUIRES: native-elf
// RUN: %split-file %S/vpi-watch-staged-nba-finish.sv %t
// RUN: %target_clang -fPIC -shared -nostdlib %t/plugin.c -I%resource_dir/include -o %t/plugin.so
// RUN: talos -O1 --vpi=read --execution-tier=native --native-scheduler=eval %s %t/plugin.so -o %t/sim
// RUN: %t/sim +index=0 | FileCheck %s
//
// One indexed part-select schedules one update, even when its payload
// spans two records (IEEE 1800-2023 11.5.1, lrm-2023.txt:19012-19013,
// 19022-19035 and 4.9.4, lrm-2023.txt:3924-3929). The first trip callback
// calls vpiFinish. Both it and the final procedure must see all 65 bits.
//
// CHECK: registered t=15
// CHECK-NEXT: trip=0{{1{65} }}t=15
// CHECK-NEXT: final trip=1ffffffffffffffff pair=000
// CHECK-NOT: {{.}}

module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, armed, go, trigger;
  int unsigned index;
  logic [65:0] trip = '0;
  logic [2:0] pair = '0;
  initial begin
    void'($value$plusargs("index=%d", index));
    #11 armed = 1;
  end
  initial repeat (4) #5 clk = !clk;
  always @(posedge clk) if (armed) begin
    trip[index[0] +: 65] <= '1;
    go = 1;
  end
  always @(posedge go) trigger = 1;
  initial #22 $finish;
  final $display("final trip=%h pair=%b", trip, pair);
endmodule
