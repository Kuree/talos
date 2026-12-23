// RUN: talos --vpi=full --execution-tier=native -O3 %s -o %t
// RUN: %t | FileCheck %s

// The action block of an assertion may declare automatic variables also where
// an attempt of its property ends with the simulation (IEEE 1800-2023 6.21,
// 16.12.2, 16.14.1): a weak property passes then, and a strong one fails.
module top;
  bit clk, a = 1, b;
  int weak_passed, strong_failed, branch_passed;
  assert property (@(posedge clk) a |=> b) begin
    automatic int v; v = 3; weak_passed += v;
  end
  assert property (@(posedge clk) a |-> strong(##[1:2] b)) else begin
    automatic int v; v = 5; strong_failed += v;
  end
  // The antecedent matches in two ways, each with a consequent of its own.
  assert property (@(posedge clk) (a or (a ##1 a)) |=> b) begin
    automatic int v; v = 7; branch_passed += v;
  end
  initial begin
    #5 clk = 1;
    #1 $display("run %0d %0d %0d", weak_passed, strong_failed, branch_passed);
    $finish(0);
  end
  final $display("end %0d %0d %0d", weak_passed, strong_failed, branch_passed);
endmodule

// CHECK: run 0 0 0
// CHECK-NEXT: end 3 5 7
