// RUN: talos -O3 --mlir-timing -DWAITERS=1 -DMODE=0 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=SPLIT
// RUN: talos -O3 --mlir-timing -DWAITERS=1 -DMODE=1 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -DWAITERS=6 -DMODE=0 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -DWAITERS=6 -DMODE=1 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -DWAITERS=6 -DMODE=2 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -DWAITERS=1 -DMODE=3 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -DWAITERS=1 -DMODE=4 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing --clocked-kernels=off -DWAITERS=1 -DMODE=3 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE

// The runtime keeps an always procedure that waits in several places (IEEE
// 1800-2023 9.2.2.1, 9.4) only if the procedures resume a few times in a clock
// cycle. Each delay counts as well as the event control. In mode 4 the
// sampled register also needs publication on each rise. A data-dependent
// loop still needs the unsplit plan, even without clocked kernels.
// SPLIT: talos native eligibility: eligible=1 fully_eligible=0 cost_effective=1
// SPLIT: talos eval runtime-calendar eligibility: {{.*}} eligible=1
// WHOLE: talos native eligibility: eligible=1 fully_eligible=1 cost_effective=1

module waiter_wakeups;
  logic c = 0;
  int n, q[352], s[`WAITERS];
  always #5 c = !c;
  always @(posedge c) n <= n + 1;
  for (genvar i = 0; i < 352; ++i)
    always @(posedge c) q[i] <= q[i] + n + i;
  for (genvar j = 0; j < `WAITERS; ++j)
    if (`MODE == 0) always @(c) #1 s[j] <= s[j] + n + j;
    else if (`MODE == 1) always @(posedge c) repeat (4) #1 s[j] <= s[j] + n + j;
    else if (`MODE == 2) always @(c) #1 s[j] = q[j];
    else if (`MODE == 3) always @(posedge c)
      for (int i = 0; i < (n & 3); ++i) #1 s[j] <= s[j] + n + j;
    else always @(posedge c) begin
      @(q[j]);
      s[j] <= s[j] + n + j;
    end
  initial begin
    #122 $display("%0d %0d %0d", n, q[351], s[0]);
    $finish(0);
  end
endmodule
