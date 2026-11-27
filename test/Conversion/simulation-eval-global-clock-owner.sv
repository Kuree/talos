// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=auto timing=true fallback-report=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=TRACE < %t.trace
// RUN: FileCheck %s < %t.mlir

// The checker variable example of IEEE 1800-2023 17.7: an always_ff on
// $global_clock beside a concurrent assertion on it. $global_clock is the
// event expression of the global clocking (14.14, 16.5.2), so the always_ff
// is an ordinary clocked always with a generated eval owner. The assertion is
// an Observed-region process that forks its failure report (16.14.1) and
// stays runtime-owned. Auto keeps eval: nothing falls back.
// TRACE-NOT: talos fallback:
// TRACE: talos eval owner: bit=0 actor={{[0-9]+}} continuation={{[0-9]+}}
// TRACE-NOT: talos fallback:
// TRACE-NOT: partial eval
// CHECK: __talos_eval_dispatch_v1

module global_clock_owner;
  bit clk = 0, f = 1;
  bit [2:0] c = 0;
  always #5 clk = ~clk;
  global clocking @(posedge clk); endclocking
  always_ff @($global_clock) c <= c + 1;
  assert property (@($global_clock) c == 7 |-> f);
  initial #100 $finish;
endmodule
