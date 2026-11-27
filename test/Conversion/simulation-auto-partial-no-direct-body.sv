// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=auto timing=true fallback-report=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=TRACE < %t.trace
// RUN: FileCheck %s --check-prefix=FALLBACK < %t.trace
// RUN: FileCheck %s < %t.mlir

// A concurrent assertion is an Observed-region process that forks its failure
// report (IEEE 1800-2023 16.14.1), so eval owns this design only in part. The
// always that waits on two different edges gets no eval body, which starts
// from one wait, and no runtime checkpoint either, so both of its waits are
// fanout owners without a direct body. That forces fallback: Auto keeps the
// generic scheduler.
// TRACE: partial eval disabled: fanout owner without a direct body
// FALLBACK: talos fallback: {"detail":"continuation={{[0-9]+}}","kind":"eval-disabled","loc":"{{.*}}","owner":"{{unit_[0-9]+}}","reason":"fanout-owner-without-direct-body"}
// FALLBACK: talos fallback: {"detail":"continuation={{[0-9]+}}","kind":"eval-disabled","loc":"{{.*}}","owner":"{{unit_[0-9]+}}","reason":"fanout-owner-without-direct-body"}
// FALLBACK: talos fallback: {"detail":"bytecode-fanout-owner","kind":"aot-disabled","loc":"{{.*}}","reason":"partial-auto-fallback"}
// FALLBACK-NOT: talos fallback:
// TRACE-NOT: partial eval ownership failed
// CHECK-NOT: __talos_eval_dispatch_v1

module partial_no_direct_body;
  bit clk = 0, f = 1;
  bit [2:0] c = 0;
  int d;
  always #5 clk = ~clk;
  always_ff @(posedge clk) c <= c + 1;
  always begin
    @(posedge clk) d <= 1;
    @(negedge clk) d <= 2;
  end
  assert property (@(posedge clk) c == 7 |-> f);
  initial #100 $finish;
endmodule
