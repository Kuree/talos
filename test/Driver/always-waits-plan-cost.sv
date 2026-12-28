// RUN: talos -O3 --mlir-timing -GW=84 -GK=22 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --two-state --mlir-timing -GW=64 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -GB=128 -GK=5 -GW=192 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=SPLIT
// RUN: talos -O3 --mlir-timing -GB=32 -GK=5 -GW=192 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -GB=32 -GK=5 -GW=320 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=SPLIT

// The sampler queues a separate update for each destination (IEEE
// 1800-2023 10.4.2). Relative to the whole plan, byte writes are expensive
// and wide writes cheap. A larger clock kernel pays for more word writes.
// WHOLE: talos native eligibility: eligible=1 fully_eligible=1 cost_effective=1
// SPLIT: talos native eligibility: eligible=1 fully_eligible=0 cost_effective=1
// SPLIT: talos eval runtime-calendar eligibility: {{.*}} eligible=1

module waiter_cost #(parameter W=80, K=24, B=8);
  bit clk;
  int count, bank[W];
  bit [B-1:0] sample[K];
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  for (genvar i = 0; i < W; ++i)
    always @(posedge clk) bank[i] <= bank[i] + count + i;
  always @(posedge clk) #1
    for (int j = 0; j < K; ++j) sample[j] <= sample[j] + count + j;
  initial begin
    #122 $display("%0d %0d", bank[W-1], sample[K-1]);
    $finish;
  end
endmodule
