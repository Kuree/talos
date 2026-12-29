// RUN: talos -emit-slang %s 2>/dev/null | FileCheck %s

// IEEE 1800-2023 16.13.3: parentheses end the scope of a clock in an antecedent.
module top; logic a, b, v;
  A: assert property (@(posedge a) 1 ##1 @(posedge b) 1 |=> v);
  B: assert property (@(posedge a) 1 ##1 (1 ##1 @(posedge b) 1) |=> v);
  C: assert property (@(posedge a) 1 ##1 (@(posedge b) 1) |=> v);
endmodule

// CHECK: name = "A"
// CHECK-NOT: clock_ends_at_parenthesis
// CHECK: name = "B"
// CHECK-COUNT-1: clock_ends_at_parenthesis
// CHECK: name = "C"
// CHECK-COUNT-1: clock_ends_at_parenthesis
// CHECK-NOT: clock_ends_at_parenthesis
