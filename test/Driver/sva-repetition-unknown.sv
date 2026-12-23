// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 F.3.4.2.3: b[->1] is !b[*0:$] ##1 b, so an unknown b ends every
// match, as neither b nor !b is true. The passes and fails of each property
// follow.
module top;
  bit clk;
  logic a, b, c, d;
  default clocking @(posedge clk); endclocking

  int p[9], f[9];
  `define P(I, PROPERTY) p``I: assert property (PROPERTY) p[I]++; else f[I]++;
  `P(0, not not (a[->1] ##1 b))
  `P(1, not not (a[=1] ##1 b))
  `P(2, not not (a[->1]))
  `P(3, not not (d |-> a[->1]))
  `P(4, not not (a[->1] |-> b))
  `P(5, not not (a[=1] |-> b))
  `P(6, not not (a[->1:2] |=> b))
  `P(7, not not (a[=1:2] |=> b))
  `P(8, not not (d |=> a[->2] ##1 c))

  initial begin
    {a, b, c, d} = 4'b0010; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'bx011; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1111; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'bx010; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1101; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b0x00; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b0011; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1x10; #5 clk = 1; #5 clk = 0;
    $finish(0);
  end
  final foreach (p[i]) $display("%0d: %0d %0d", i, p[i], f[i]);
endmodule

// CHECK: {{^}}0: 3 5{{$}}
// CHECK-NEXT: {{^}}1: 3 5{{$}}
// CHECK-NEXT: {{^}}2: 5 3{{$}}
// CHECK-NEXT: {{^}}3: 7 1{{$}}
// CHECK-NEXT: {{^}}4: 5 3{{$}}
// CHECK-NEXT: {{^}}5: 4 4{{$}}
// CHECK-NEXT: {{^}}6: 6 2{{$}}
// CHECK-NEXT: {{^}}7: 6 2{{$}}
// CHECK-NEXT: {{^}}8: 6 2{{$}}
