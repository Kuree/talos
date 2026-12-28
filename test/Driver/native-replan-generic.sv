// RUN: %talos -O3 --vpi=full --mlir-timing - -o %t < %s 2> %t.log
// RUN: FileCheck %s --input-file=%t.log
// RUN: %t | FileCheck %s --check-prefix=RESULT

// Every direct body requires a specialization guard. The retry uses
// generic scheduling. The select has one diagnostic across both runs.
// CHECK: warning: {{.*}}[-Windex-oob]
// CHECK-NOT: warning:
// CHECK: talos eval executor inventory: tier1=5 tier2=0 runtime_checkpoints=1
// CHECK-NOT: warning:
// CHECK-NOT: talos eval executor inventory:
// CHECK: talos eval replan: no direct executor, using the generic scheduler
// CHECK-NOT: compiling again
// CHECK-NOT: warning:
// CHECK: talos eval executor inventory: tier1=0 tier2=0 runtime_checkpoints=0
// CHECK-NOT: warning:
// CHECK-NOT: talos eval executor inventory:
// RESULT: 9
module reg32(input var logic clk, input var logic [31:0] d,
             output logic [31:0] q);
  always @(posedge clk) q <= d;
endmodule
module top;
  bit clk;
  int n;
  logic [31:0] q;
  wire warn = n[98];
  reg32 u(clk, n, q);
  always #5 clk = !clk;
  always @(negedge clk) n <= n + 1;
  initial begin
    #1 force u.q = 0;
    #17 release u.q;
    #80 $display("%0d", q);
    $finish(0);
  end
endmodule
