// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A negation may apply to any property (IEEE 1800-2023 16.12.3), such as an
// implication, and always may too (16.12.11).
module t;
  bit clk, a, b, c;
  default clocking cb @(posedge clk); endclocking

  n1: assert property (not (b |=> not (a ##1 c))) $display("n1 pass %0t", $time);
    else $display("n1 fail %0t", $time);
  n2: assert property (not (b ##1 c |-> a)) $display("n2 pass %0t", $time);
    else $display("n2 fail %0t", $time);
  n3: assert property (b |-> always (c |-> not (c ##1 a)))
    else $display("n3 fail %0t", $time);

  initial begin
    // At 5 b matches, then a and c, which the inner property excludes.
    b = 1; #5 clk = 1; #5 clk = 0;
    b = 0; a = 1; c = 1; #5 clk = 1; #5 clk = 0;
    a = 0; #5 clk = 1; #5 clk = 0;
    a = 1; #5 clk = 1;
    #1 $finish(0);
  end
endmodule

// CHECK-DAG: n1 fail 15
// CHECK-DAG: n2 fail 15
// CHECK: n1 pass 25
// CHECK: n3 fail 35
// CHECK-NOT: n1 pass
// CHECK-NOT: n2 pass
