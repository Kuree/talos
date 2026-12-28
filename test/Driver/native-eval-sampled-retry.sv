// RUN: talos -O3 --native-scheduler=eval --mlir-timing --fallback-report=%t.jsonl %s -o %t 2> %t.log
// RUN: FileCheck %s --check-prefix=PLAN < %t.log
// RUN: FileCheck %s --check-prefix=REPORT < %t.jsonl
// RUN: %t | FileCheck %s
// RUN: talos -O0 %s -o %t && %t | FileCheck %s

// A port guard forces a second plan. A separate monitor and a conditional
// history read require their own processes even on the second plan.
// REPORT: "detail":"simulation.monitor.control"
// REPORT-NOT: "detail":"simulation.monitor.control"
// PLAN: replanning with runtime checkpoints
// PLAN: talos eval executor inventory: tier1={{[1-9][0-9]*}}
// PLAN-NOT: compiling again with the generic scheduler
// At 55 the register samples 5 and the preceding odd sample is 3
// (IEEE 1800-2023 10.4.2, 16.5.1 and 16.9.3).
// CHECK: 8 9
module reg32(input var logic c, input var logic [31:0] d, output logic [31:0] q);
  always @(posedge c) q <= d + 3;
endmodule
module top;
  bit c;
  int unsigned n;
  int z;
  logic [31:0] q[2];
  reg32 u(c, n, q[1]);
  always #5 c = !c;
  always @(negedge c) n <= n + 1;
  always @(posedge c) $monitoroff;
  always @(posedge c) z <= n + 1 + (n > 2 ? $past(n, 1, n[0]) : 0);
  initial begin
    #1 force u.d = 9;
    #17 release u.d;
    #40 $display("%0d %0d", q[1], z);
    $finish(0);
  end
endmodule
