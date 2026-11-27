// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=auto timing=true fallback-report=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=TRACE < %t.trace
// RUN: FileCheck %s --check-prefix=FALLBACK < %t.trace
// RUN: FileCheck %s < %t.mlir

// A concurrent assertion is an Observed-region process that forks its failure
// report (IEEE 1800-2023 16.14.1), and the global-clock always_ff stages an NBA
// (4.4). Talos currently lowers @($global_clock) like a clocking block event,
// whose waiter resumes after the Observed region (14.10), although 14.14 and
// 16.5.2 make it the clocking event itself, here @(posedge clk). Generated
// evaluation runs no such resumption, so the always_ff stays runtime-owned
// like the assertion, no generated executor remains, and Auto keeps the
// generic scheduler.
// TRACE: partial eval disabled: no generated executor
// FALLBACK-NOT: "reason":"fanout-owner-without-direct-body"
// FALLBACK: talos fallback: {"kind":"eval-disabled","loc":"{{.*}}","reason":"no-generated-executor"}
// FALLBACK: talos fallback: {"detail":"no-executor-demand","kind":"aot-disabled","loc":"{{.*}}","reason":"partial-auto-fallback"}
// FALLBACK-NOT: talos fallback:
// TRACE-NOT: partial eval ownership failed
// CHECK-NOT: __talos_eval_dispatch_v1

module partial_no_direct_body;
  bit clk = 0, f = 1;
  bit [2:0] c = 0;
  always #5 clk = ~clk;
  global clocking @(posedge clk); endclocking
  always_ff @($global_clock) c <= c + 1;
  assert property (@($global_clock) c == 7 |-> f);
  initial #100 $finish;
endmodule
