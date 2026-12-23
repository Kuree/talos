// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 16.12.2, 16.12.10: when the run ends, an attempt that waits in a
// weak operator or sequence holds and one that waits in a strong operator does not,
// whatever the operators around it are. The passes and fails of each property
// follow.
module top;
  bit clk;
  bit a, b, c, d;
  default clocking @(posedge clk); endclocking

  int p[22], f[22];
  `define P(I, PROPERTY) p``I: assert property (PROPERTY) p[I]++; else f[I]++;
  `P(0, nexttime s_nexttime d)
  `P(1, s_nexttime (c ##1 d))
  `P(2, s_nexttime nexttime d)
  `P(3, s_nexttime[2] (c ##1 d))
  `P(4, nexttime[2] s_nexttime d)
  `P(5, s_nexttime strong(c ##1 d))
  `P(6, nexttime strong(c ##1 d))
  `P(7, a |-> s_nexttime (c ##1 d))
  `P(8, a |-> nexttime s_nexttime d)
  `P(9, not s_nexttime (c ##1 d))
  `P(10, not nexttime s_nexttime d)
  `P(11, s_nexttime not nexttime d)
  `P(12, nexttime (a |-> s_nexttime d))
  `P(13, s_nexttime (a |=> d))
  `P(14, s_nexttime (a and (c ##1 d)))
  `P(15, s_nexttime always[0:1] d)
  `P(16, nexttime s_always[0:1] d)
  `P(17, nexttime s_eventually[0:1] d)
  `P(18, s_nexttime eventually[0:1] d)
  `P(19, s_nexttime (c ##[1:2] d))
  `P(20, disable iff (0) s_nexttime (c ##1 d))
  `P(21, if (a) s_nexttime (c ##1 d) else nexttime s_nexttime d)

  initial begin
    {a, b, c, d} = 4'b0010; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1011; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1111; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1010; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b0101; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1100; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b0011; #5 clk = 1; #5 clk = 0;
    {a, b, c, d} = 4'b1010; #5 clk = 1; #5 clk = 0;
    $finish(0);
  end
  final foreach (p[i]) $display("%0d: %0d %0d", i, p[i], f[i]);
endmodule

// CHECK: {{^}}0: 4 4{{$}}
// CHECK-NEXT: {{^}}1: 3 5{{$}}
// CHECK-NEXT: {{^}}2: 4 4{{$}}
// CHECK-NEXT: {{^}}3: 2 6{{$}}
// CHECK-NEXT: {{^}}4: 4 4{{$}}
// CHECK-NEXT: {{^}}5: 2 6{{$}}
// CHECK-NEXT: {{^}}6: 3 5{{$}}
// CHECK-NEXT: {{^}}7: 4 4{{$}}
// CHECK-NEXT: {{^}}8: 5 3{{$}}
// CHECK-NEXT: {{^}}9: 5 3{{$}}
// CHECK-NEXT: {{^}}10: 4 4{{$}}
// CHECK-NEXT: {{^}}11: 3 5{{$}}
// CHECK-NEXT: {{^}}12: 6 2{{$}}
// CHECK-NEXT: {{^}}13: 6 2{{$}}
// CHECK-NEXT: {{^}}14: 3 5{{$}}
// CHECK-NEXT: {{^}}15: 1 7{{$}}
// CHECK-NEXT: {{^}}16: 2 6{{$}}
// CHECK-NEXT: {{^}}17: 7 1{{$}}
// CHECK-NEXT: {{^}}18: 7 1{{$}}
// CHECK-NEXT: {{^}}19: 5 3{{$}}
// CHECK-NEXT: {{^}}20: 3 5{{$}}
// CHECK-NEXT: {{^}}21: 3 5{{$}}
