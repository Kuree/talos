// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// IEEE 1800-2023 14.3, 14.13: the signal of a clocking input may be an input of
// another clocking block. Unless the skew is #0, the sample is the value which
// that input had at the end of an earlier time step, so it lags by one clock.
interface ifc(input logic clk);
  int data;
  clocking cb @(posedge clk);
    input data;
  endclocking
endinterface

module top;
  logic clk = 0;
  int data;
  ifc bus(clk);

  clocking first @(posedge clk);
    input data;
  endclocking
  clocking second @(posedge clk);
    input lagging = first.data;
    input #0 current = first.data;
    input #3 skewed = first.data;
    input sum = first.data + data;
    input other = bus.cb.data;
  endclocking
  clocking third @(posedge clk);
    input lagging = second.lagging;
  endclocking
  // The event of the other block is not the edge of one signal.
  bit enable = 1;
  event occurred;
  logic [1:0] clocks;
  clocking gated @(posedge clk iff enable);
    input data;
  endclocking
  clocking listed @(posedge clk or negedge clk);
    input data;
  endclocking
  clocking named @(occurred);
    input data;
  endclocking
  clocking selected @(posedge clocks[1]);
    input data;
  endclocking
  clocking fourth @(posedge clk);
    input gate = gated.data;
    input gates = gated.data + 1;
    input list = listed.data + 1;
    input name = named.data + 1;
    input select = selected.data + 1;
  endclocking

  assign clocks = {clk, 1'b0};
  always @(posedge clk) -> occurred;
  always #5 clk = ~clk;
  always @(negedge clk) begin
    data = $time;
    bus.data = $time;
  end
  always @(second)
    $display("%0t %0d: %0d %0d %0d %0d %0d, %0d", $time, first.data,
             second.lagging, second.current, second.skewed, second.sum,
             second.other, third.lagging);
  always @(fourth)
    #1 $display("%0t %0d %0d %0d %0d %0d", $time, fourth.gate, fourth.gates,
                fourth.list, fourth.name, fourth.select);
  initial #38 $finish(0);
endmodule

// CHECK: 5 0: 0 0 0 0 0, 0
// CHECK-NEXT: 6 0 1 1 1 1
// CHECK-NEXT: 15 10: 0 10 0 10 0, 0
// CHECK-NEXT: 16 0 1 1 1 1
// CHECK-NEXT: 25 20: 10 20 10 30 10, 0
// CHECK-NEXT: 26 10 11 11 11 11
// CHECK-NEXT: 35 30: 20 30 20 50 20, 10
// CHECK-NEXT: 36 20 21 21 21 21
