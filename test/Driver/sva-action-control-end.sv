// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// An action-control task leaves an attempt that is already executing alone
// (IEEE 1800-2023 20.11), and at the end of the run a pending attempt whose
// antecedent has matched but whose consequent has not started, or which waits
// for the next clock event of nexttime, passes vacuously (16.14.8 h and l).
module t;
  bit clk, a, b, c;
  default clocking cb @(posedge clk); endclocking

  // Pending at the end: vacuous.
  v1: assert property (b |=> a) $display("v1 %0t", $time);
  v2: assert property (b |=> (a |-> c)) $display("v2 %0t", $time);
  v3: assert property (b[*1:2] |=> a) $display("v3 %0t", $time);
  v4: assert property (nexttime a) $display("v4 %0t", $time); else;
  v5: assert property (b |=> always a) $display("v5 %0t", $time);
  // Pending at the end: nonvacuous.
  n1: assert property (b ##1 a) $display("n1 %0t", $time); else;
  n2: assert property (b |-> (b |-> b ##1 c)) $display("n2 %0t", $time);
  n3: assert property (b |-> always b) $display("n3 %0t", $time);
  // Fails at the end.
  f1: assert property (b #=# (a |-> not (a ##1 c)))
    else $display("f1 %0t", $time);
  f2: assert property (not (b |=> a)) else $display("f2 %0t", $time);
  // Starts at 15, when the pass action does not execute, and ends at 35, when
  // it does. The attempt of 25 is the other way round.
  c1: assert property (c |-> (##1 1'b1) and (1'b1 |-> ##2 1'b1))
    $display("c1 %0t", $time);
  c2: assert property (c |-> accept_on (1'b0) ##2 1'b1)
    $display("c2 %0t", $time);

  initial begin
    $assertvacuousoff(0);
    $assertfailoff(0, f1, f2);
    $assertpassoff(0, c1, c2);
    #5 clk = 1; #5 clk = 0;
    c = 1;
    #5 clk = 1; #1;
    $assertpasson(0, c1, c2);
    $assertvacuousoff(0, c1, c2);
    #4 clk = 0;
    #5 clk = 1; #1;
    $assertpassoff(0, c1, c2);
    #4 clk = 0;
    c = 0;
    #5 clk = 1; #5 clk = 0;
    #5 clk = 1; #5 clk = 0;
    $assertfailon(0, f1);
    b = 1;
    #5 clk = 1; #1;
    $assertpassoff(0);
    $finish(0);
  end
endmodule

// CHECK-NOT: {{^[vfc]}}
// CHECK: c1 45
// CHECK-NOT: {{^[vfc]1}}
// CHECK: c2 45
// CHECK-NOT: {{^[vfc]}}
// CHECK-DAG: n1 56
// CHECK-DAG: n2 56
// CHECK-DAG: n3 56
// CHECK-DAG: f1 56
// CHECK-NOT: {{^[vfc]}}
