// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s
// RUN: %t +nonvacuous | FileCheck %s --check-prefix=NONVACUOUS

// An operand of always, s_eventually, until or until_with makes it nonvacuous only
// when its operands at the clock events before let the evaluation get there (IEEE
// 1800-2023 16.14.8 p, s, v, x), also when their results come later: LATE holds
// vacuously from the first event, which only the last event decides, and NOW is
// nonvacuous at the second event. A followed-by is nonvacuous only when its right
// operand is (j, k). An attempt that succeeds at once is judged at once, as its
// pass action belongs to that time step (16.14.3): that of p8 at the first event is
// vacuous, although its left operand is nonvacuous an event later. The pass actions of vacuous successes do not execute after
// $assertvacuousoff (20.11).
module top;
  bit clk;
  bit a, b, c;
  bit [2:0] values[3] = '{3'b101, 3'b110, 3'b101};
  default clocking @(posedge clk); endclocking

  `define LATE (c ##1 a ##1 (a && b) |-> c)
  `define NOW (!c |-> a)
  int p[9];
  p0: assert property (`NOW until_with `LATE) p[0]++; else;
  p1: assert property (`NOW until `LATE) p[1]++; else;
  p2: assert property (s_eventually (`LATE and `NOW)) p[2]++; else;
  p3: assert property (not (always ((not `LATE) and `NOW))) p[3]++; else;
  p4: assert property (always (`LATE and `NOW)) p[4]++; else;
  p5: assert property (s_eventually[0:1] (`LATE and `NOW)) p[5]++; else;
  p6: assert property (a #-# (if (!c) a)) p[6]++; else;
  p7: assert property (a #=# (if (!c) a)) p[7]++; else;
  p8: assert property (((a ##1 1) |-> (b |-> 1)) or (!c |-> 1)) p[8]++; else;

  initial begin
    if ($test$plusargs("nonvacuous")) $assertvacuousoff(0);
    foreach (values[i]) begin
      {a, b, c} = values[i];
      #5 clk = 1;
      #5 clk = 0;
    end
    $finish(0);
  end
  final $display("%p", p);
endmodule

// CHECK: '{3, 3, 3, 3, 3, 3, 3, 2, 3}
// NONVACUOUS: '{1, 1, 1, 1, 2, 1, 1, 1, 1}
