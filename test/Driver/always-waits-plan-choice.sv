// RUN: talos -O3 --mlir-timing -DBODY=2 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=SPLIT
// RUN: talos -O3 --mlir-timing -DBODY=2 -DZERO -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -DBODY=2 -DNET -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -DBODY=2 -DFINITE -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -DBODY=24 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -DBODY=2 -GW=80 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -DBODY=2 -DWAITERS=6 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -DBODY=2 --vpi=full -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE

// The runtime keeps an always procedure that waits in several places (IEEE
// 1800-2023 9.2.2.1, 9.4.2) if generated code then shares its time slots
// with it and if this is the better plan.
// SPLIT: talos native eligibility: eligible=1 fully_eligible=0 cost_effective=1
// SPLIT: talos eval runtime-calendar eligibility: {{.*}} eligible=1

// Otherwise the plan has the whole design:
// - after a #0 in the middle of an initial procedure, generated code cannot
//   share its time slots (4.4.2.3);
// - publishing the net on each clock transition costs too much;
// - the clock is not free-running;
// - the processes assign or resume too often for a bank of this size,
//   or the bank alone is too small to justify a split;
// - VPI can write: only the lowering finds out whether generated code runs
//   without the runtime (38.34).
// WHOLE: talos native eligibility: eligible=1 fully_eligible=1 cost_effective=1

`ifndef WAITERS
`define WAITERS 1
`endif
module waiter_choice #(parameter W=192);
  bit clk;
  int n, bank[W], s[`WAITERS][64];
`ifdef FINITE
  initial repeat (40) #5 clk = !clk;
`else
  always #5 clk = !clk;
`endif
`ifdef NET
  wire second = !clk;
`else
  wire second = 0;
`endif
  always @(posedge clk) n <= n + 1;
  for (genvar i = 0; i < W; ++i)
    always @(posedge clk) bank[i] <= bank[i] + n + i;
  for (genvar w = 0; w < `WAITERS; ++w)
    always @(posedge clk) begin
`ifdef NET
      @(posedge second);
`else
      @(negedge clk);
`endif
      for (int i = 0; i < `BODY; ++i) s[w][i] <= s[w][i] + n;
    end
`ifdef ZERO
  initial begin
    #3 n = 1;
    #0 n = 2;
  end
`endif
  initial begin
    #102 $display("%0d %0d %0d", n, bank[W-1], s[0][1]);
    $finish;
  end
endmodule
