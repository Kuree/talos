// RUN: %talos -O3 --vpi=off --two-state --clocked-kernels=off --mlir-timing %s -o %t 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN --implicit-check-not="reason=output and finish on the same edge" < %t.plan
// RUN: %t | FileCheck %s
// RUN: %talos -O3 --vpi=off --two-state --clocked-kernels=off --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: %talos -O3 --vpi=off --two-state %s -o %t.kernel && %t.kernel | FileCheck %s
// RUN: %talos -O0 --vpi=off %s -o %t.slow && %t.slow | FileCheck %s
// RUN: talos -O3 --vpi=off --two-state --clocked-kernels=off --mlir-timing -GW=128 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=SMALL --implicit-check-not="reason=repeating procedure requires a runtime continuation"

// A waiter for two edges shares the schedule with generated code, which
// prints and finishes. A smaller bank keeps the whole plan.
// SMALL: talos native eligibility: eligible=1
// PLAN: withheld actor: {{.*}}reason=repeating procedure requires a runtime continuation
// PLAN: talos eval executor inventory: tier1={{[1-9][0-9]*}}

// At the last edge the two processes resume in either order (IEEE 1800-2023
// 4.7, 20.2). The last sample may precede or follow "done", or $finish may
// prevent it altogether.
// CHECK: sample 0 0
// CHECK-NEXT: sample 2 0
// CHECK-NEXT: sample 5 1
// CHECK-NEXT: sample 9 3
// CHECK-NEXT: sample 14 6
// CHECK-NEXT: sample 20 10
// CHECK-NEXT: sample 27 15
// CHECK-NEXT: sample 35 21
// CHECK: done
module always_waits_output_order #(parameter W=384);
  bit clk;
  int n, sum;
  int data[W];
  always #5 clk = ~clk;
  for (genvar i = 0; i < W; ++i)
    always @(posedge clk) data[i] <= data[i] + n + i;
  always @(posedge clk) n <= n + 1;
  always @(negedge clk) begin
    @(posedge clk);
    sum <= sum + n;
  end
  always @(posedge clk) $display("sample %0d %0d", data[2], sum);
  always @(posedge clk) if (n == 8) begin
    $display("done");
    $finish;
  end
  initial #100 $fatal;
endmodule
