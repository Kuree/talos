// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// An attempt passes at the tick from which on nothing can make it fail (IEEE
// 1800-2023 F.5.3.2), and a later disable leaves that result alone (F.5.3.1).
// The antecedent of these implications is still running at 15, but no letter
// makes `never` hold. rst rises at 23.
module t;
  bit clk, a, b, rst;
  default clocking cb @(posedge clk); endclocking
  default disable iff (rst);

  property never;
    strong((b ##1 b) intersect b);
  endproperty

  p1: assert property (a ##1 b |-> not never) $display("p1 %0t", $time);
  p2: assert property (a |=> not strong((b ##1 b) intersect b))
    $display("p2 %0t", $time);
  p3: assert property (nexttime (a |-> not never)) $display("p3 %0t", $time);
  p4: assert property ((not never) until_with b) $display("p4 %0t", $time);
  f1: assert property (a ##1 b #-# never) else $display("f1 %0t", $time);
  // These depend on the letters after 15, so the disable takes them.
  d1: assert property ((a |-> not never) and (a |-> ##2 b))
    $display("d1 %0t", $time);
  d2: assert property (not (a ##1 b |-> never)) $display("d2 %0t", $time);
    else;

  initial begin
    #5 clk = 1; #5 clk = 0;
    a = 1; #5 clk = 1; #5 clk = 0;
    a = 0; #3 rst = 1; #1 rst = 0; #1 clk = 1; #5 clk = 0;
    #1 $finish(0);
  end
endmodule

// CHECK-DAG: p1 5
// CHECK-DAG: p2 5
// CHECK-DAG: p3 5
// CHECK-DAG: p4 5
// CHECK-DAG: f1 5
// CHECK-DAG: d1 5
// CHECK-DAG: p1 15
// CHECK-DAG: p2 15
// CHECK-DAG: p3 15
// CHECK-DAG: p4 15
// CHECK-DAG: f1 15
// CHECK-NOT: {{^d[12] [12]5}}
// CHECK: p1 25
