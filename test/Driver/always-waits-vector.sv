// RUN: %talos -O3 --two-state --vpi=off --mlir-timing %s -o %t 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t +cycles=12 | FileCheck %s
// RUN: talos -O3 --two-state --vpi=off --mlir-timing -GW=80 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=SMALL

// A computed stop time leaves the runtime one deadline. A sampler also
// needs it on each change of a word, even though the sampler never waits
// on the clock itself (IEEE 1800-2023 9.4.2).
// PLAN: talos native eligibility: eligible=1 fully_eligible=0 cost_effective=1
// PLAN: talos eval runtime-calendar eligibility: {{.*}} eligible=1
// SMALL: talos eval runtime-calendar eligibility: {{.*}} eligible=0
// CHECK: 12 15414 11
module waiter_vector #(parameter W=1280);
  bit clk;
  int count, bank[W], samples, cycles;
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  for (genvar i = 0; i < W; ++i)
    always @(posedge clk) bank[i] <= bank[i] + count + i;
  always @(bank[0]) #1 samples <= samples + 1;
  initial begin
    if (!$value$plusargs("cycles=%d", cycles)) cycles = 12;
    #(10*cycles+2) $display("%0d %0d %0d", count, bank[W-1], samples);
    $finish(0);
  end
endmodule
