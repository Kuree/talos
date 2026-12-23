// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// An attempt whose antecedent has not matched when the run ends has succeeded
// vacuously (IEEE 1800-2023 F.5.3.1), and a cover counts each success (16.14.3),
// also where the antecedent is a goto or nonconsecutive repetition. That the
// sequences of a cover are strong (F.3.4.3.1) matters for a consequent only.
module top;
  logic clock = 0, a = 1, b = 0;
  default clocking @(posedge clock); endclocking

  assert property (b[->1] |=> b) $display("assert goto");
  cover property (b[->1] |=> b) $display("cover goto");
  cover property (b[->2] |-> b) $display("cover twice");
  cover property (b[=1] |=> b) $display("cover nonconsecutive");
  cover property (a ##[1:$] b |=> b) $display("cover delay");
  assert property (not (b[->1] |=> b)) else $display("assert negated");
  cover property (not (b[->1] |=> b)) $display("no cover");
  cover property (a |-> b[->1]) $display("no cover");
  cover property (b[->1]) $display("no cover");

  initial begin
    repeat (2) begin
      #5 clock = 1;
      #5 clock = 0;
    end
    $finish(0);
  end
endmodule

// CHECK-NOT: no cover
// CHECK-DAG: assert goto
// CHECK-DAG: assert goto
// CHECK-DAG: cover goto
// CHECK-DAG: cover goto
// CHECK-DAG: cover twice
// CHECK-DAG: cover twice
// CHECK-DAG: cover nonconsecutive
// CHECK-DAG: cover nonconsecutive
// CHECK-DAG: cover delay
// CHECK-DAG: cover delay
// CHECK-DAG: assert negated
// CHECK-DAG: assert negated
// CHECK-NOT: {{.}}
