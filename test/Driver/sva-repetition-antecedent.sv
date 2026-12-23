// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 16.12.7: an antecedent can match several times for one attempt.
// The attempt holds when the consequent holds after every match, and it has one
// result. The passes and fails of each property follow.
module top;
  bit clk;
  bit a, b, c, d;
  default clocking @(posedge clk); endclocking

  int p[12], f[12];
  `define P(I, PROPERTY) p``I: assert property (PROPERTY) p[I]++; else f[I]++;
  `P(0, ((!a[*0:$]) ##1 !b) |=> !b)
  `P(1, (a[*0:$] ##1 b) |=> c)
  `P(2, (a[*0:$] ##1 b) |-> c)
  `P(3, (a[*1:$] ##1 b) |=> c)
  `P(4, (d ##1 a[*0:$] ##1 b) |=> c)
  `P(5, (a[*] ##1 b) |=> c)
  `P(6, (a[=0:$] ##1 b) |=> c)
  `P(7, (a[->0:$] ##1 b) |=> c)
  `P(8, (a[+] ##1 b) |=> c)
  `P(9, disable iff (0) (a[*0:$] ##1 b) |=> c)
  `P(10, (a[=0:2] ##1 b) |=> c)
  `P(11, first_match(a[*0:$] ##1 b) |=> c)

  initial begin
    {a, b, c, d} = 4'b0010; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1011; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1111; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1010; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b0101; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b0000; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b0011; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1010; #5 clk = 1; #5 clk = 0;
    $finish(0);
  end
  final foreach (p[i]) $display("%0d: %0d %0d", i, p[i], f[i]);
endmodule

// CHECK: {{^}}0: 5 3{{$}}
// CHECK-NEXT: {{^}}1: 4 4{{$}}
// CHECK-NEXT: {{^}}2: 4 4{{$}}
// CHECK-NEXT: {{^}}3: 5 3{{$}}
// CHECK-NEXT: {{^}}4: 6 2{{$}}
// CHECK-NEXT: {{^}}5: 4 4{{$}}
// CHECK-NEXT: {{^}}6: 3 5{{$}}
// CHECK-NEXT: {{^}}7: 3 5{{$}}
// CHECK-NEXT: {{^}}8: 5 3{{$}}
// CHECK-NEXT: {{^}}9: 4 4{{$}}
// CHECK-NEXT: {{^}}10: 5 3{{$}}
// CHECK-NEXT: {{^}}11: 6 2{{$}}
