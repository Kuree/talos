// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 16.14.8 e: property_expr1 or property_expr2 is nonvacuous when either
// operand is, also when the nonvacuous one fails and the other one holds vacuously.
// A not keeps the vacuity of its operand (d), and an implies is nonvacuous only when
// its left operand holds and both are (z). The pass action of a vacuous success does
// not execute after $assertvacuousoff (20.11). The passes and fails of each property
// follow.
module top;
  bit clk;
  bit a, b, c;
  default clocking @(posedge clk); endclocking

  int p[18], f[18];
  `define P(I, PROPERTY) p``I: assert property (PROPERTY) p[I]++; else f[I]++;
  `P(0, (a |-> b) or c)
  `P(1, (a |-> b) or (c |-> b))
  `P(2, (nexttime (a |-> b)) or (c ##1 b))
  `P(3, (a |-> b) implies c)
  `P(4, c implies (a |-> b))
  `P(5, (a |=> b) implies (c |-> b))
  `P(6, not (a #-# b))
  `P(7, not (not (a |-> b)))
  `P(8, not (nexttime (not (a |-> b))))
  `P(9, (a |-> b) until (c |-> b))
  `P(10, s_eventually[0:1] (a |-> b))
  `P(11, s_eventually[0:1] ((a |-> b) and c))
  `P(12, sync_reject_on(c) (a |-> b))
  `P(13, not (sync_reject_on(c) a))
  `P(14, (a |-> b) iff (c |-> b))
  `P(15, (a |-> b) or (not (c |-> b)))
  // Only the left operand of an until_with counts (x).
  `P(16, (c |-> b) until_with a)
  `P(17, (a |-> b) until_with c)

  initial begin
    $assertvacuousoff;
    {a, b, c} = 3'b110; #5 clk = 1; #5 clk = 0;
    {a, b, c} = 3'b000; #5 clk = 1; #5 clk = 0;
    {a, b, c} = 3'b011; #5 clk = 1; #5 clk = 0;
    {a, b, c} = 3'b111; #5 clk = 1; #5 clk = 0;
    {a, b, c} = 3'b001; #5 clk = 1; #5 clk = 0;
    {a, b, c} = 3'b100; #5 clk = 1; #5 clk = 0;
    $finish(0);
  end
  final foreach (p[i]) $display("%0d: %0d %0d", i, p[i], f[i]);
endmodule

// CHECK: {{^}}0: 5 1{{$}}
// CHECK-NEXT: {{^}}1: 5 0{{$}}
// CHECK-NEXT: {{^}}2: 5 1{{$}}
// CHECK-NEXT: {{^}}3: 1 2{{$}}
// CHECK-NEXT: {{^}}4: 1 0{{$}}
// CHECK-NEXT: {{^}}5: 0 1{{$}}
// CHECK-NEXT: {{^}}6: 1 2{{$}}
// CHECK-NEXT: {{^}}7: 2 1{{$}}
// CHECK-NEXT: {{^}}8: 1 2{{$}}
// CHECK-NEXT: {{^}}9: 5 0{{$}}
// CHECK-NEXT: {{^}}10: 2 1{{$}}
// CHECK-NEXT: {{^}}11: 4 2{{$}}
// CHECK-NEXT: {{^}}12: 1 4{{$}}
// CHECK-NEXT: {{^}}13: 1 2{{$}}
// CHECK-NEXT: {{^}}14: 3 2{{$}}
// CHECK-NEXT: {{^}}15: 4 1{{$}}
// CHECK-NEXT: {{^}}16: 3 1{{$}}
// CHECK-NEXT: {{^}}17: 2 1{{$}}
