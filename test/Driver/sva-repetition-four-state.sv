// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A Boolean and its negation are never both true, so that a goto or nonconsecutive
// repetition needs no more states with four-state operands than with two-state
// ones, except for an X or Z, which is neither and ends the match (IEEE 1800-2023
// F.3.4.2.3, 11.4.7).
module monitor #(parameter type T = logic) (input clk, input T a, b, c, d);
  int n[5];
  default clocking @(posedge clk); endclocking
  assert property (d[->1:2] |=> d[->1:2] ##1 a) else n[0]++;
  assert property ((a[->1] ##1 b) |-> (c[->1:3] ##1 d)) else n[1]++;
  assert property (a[->1] |=> (b[->1] |=> strong(c[->2]))) else n[2]++;
  assert property ((a[=1] ##1 b) |=> nexttime (c[->1] ##1 d)) else n[3]++;
  assert property (not (d[->1] ##1 a)) else n[4]++;
endmodule

module top;
  bit clk;
  bit [3:0] value;
  logic [3:0] unknown;
  monitor #(bit) two(clk, value[3], value[2], value[1], value[0]);
  monitor #(logic) four(clk, value[3], value[2], value[1], value[0]);
  monitor #(logic) x(clk, unknown[3], unknown[2], unknown[1], unknown[0]);
  initial begin
    for (int i = 0; i < 60; i++) begin
      value = $urandom;
      unknown = i % 2 ? 4'b1001 : 4'b100x;
      #5 clk = 1;
      #5 clk = 0;
    end
    $finish(0);
  end
  final begin
    $display("same %0d some %0d", two.n == four.n, two.n[0] + two.n[1] > 0);
    $display("unknown %p", x.n);
  end
endmodule

// CHECK: same 1 some 1
// CHECK-NEXT: unknown '{29, 0, 0, 0, 30}
