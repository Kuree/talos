// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A clocking input is the value that the clocking block sampled at the most
// recent clocking event. The sample taken at the edge that the skew names
// cannot be read before that event (IEEE 1800-2023 14.4, 14.13).
interface ifc(input logic clk, input int d);
  clocking cb @(posedge clk);
    input negedge d;
  endclocking
endinterface

module top;
  logic clk = 0;
  bit [3:0] bus;
  bit en = 1;
  int d;
  assign bus[2] = clk;
  ifc i(clk, d);
  virtual ifc v = i;
  clocking c1 @(posedge clk);
    input negedge a = d;
    input edge e = d;
  endclocking
  clocking c2 @(posedge bus[2] iff en);
    input negedge #1 a = d;
  endclocking
  clocking c3 @(clk);
    input negedge a = d;
  endclocking
  // The clocking event and the edge of the skew are at one change of the clock.
  clocking c4 @(clk iff en);
    input negedge a = d;
  endclocking
  clocking c5 @(edge bus[2]);
    input negedge a = d;
  endclocking
  task show;
    #1 $display("%0t: %0d %0d %0d %0d %0d %0d %0d", $time, c1.a, c1.e, c2.a,
                c3.a, v.cb.d, c4.a, c5.a);
  endtask
  always @(c4) if ($time == 40) $display("%0t: c4 %0d", $time, c4.a);
  always @(c1.a) $display("%0t: c1.a", $time);
  initial begin
    // The clock rises at 10, 30 and 50 and falls at 20, 40 and 60; d is the
    // time from 2 before each edge on.
    for (int n = 10; n <= 60; n += 10) begin
      #(n - 2 - $time) d = n - 2;
      en = n != 50;
      #2 clk = !clk;
      show();
    end
    // Both edges in one time step: the clocking event finds the new sample.
    #9 clk = 1;
    #9 d = 79;
    clk = 0;
    #0 clk = 1;
    #1 $display("%0d %0d", c1.a, c3.a);
    $finish(0);
  end
endmodule
// CHECK: 11: 0 8 0 0 0 0 0
// CHECK-NEXT: 21: 0 8 0 18 0 18 18
// CHECK-NEXT: 30: c1.a
// CHECK-NEXT: 31: 18 28 18 18 18 18 18
// CHECK-NEXT: 40: c4 38
// CHECK-NEXT: 41: 18 28 18 38 18 38 38
// CHECK-NEXT: 50: c1.a
// CHECK-NEXT: 51: 38 48 18 38 38 38 38
// CHECK-NEXT: 61: 38 48 18 58 38 58 58
// CHECK-NEXT: 70: c1.a
// CHECK-NEXT: 79: c1.a
// CHECK-NEXT: 79 79
