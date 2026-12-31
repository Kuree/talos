// RUN: talos -O3 --dump-ir-after=materialize-native-processes --dump-ir-path=%t.mlir %s
// RUN: FileCheck %s --check-prefix=LOOP < %t.mlir
// RUN: FileCheck %s --check-prefix=ASK < %t.mlir
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O0 %s -o %t.low && %t.low | FileCheck %s

// Two blocks give an array a default and then the final value, and each reads
// the array of the other. They can wait again after the writes of the other
// (IEEE 1800-2023 4.7, 9.4.2). In the clock loop a loop compares the arrays
// with a copy that is not on the stack.
// LOOP: llvm.mlir.global internal @__talos_eval_settle_exchanges_v1_copies()
// LOOP: llvm.func internal @__talos_eval_settle_exchanges_v1(
// LOOP: schedule.state.load {{.*}} : vector<8xi64>
// The runtime is asked after each call, since it can settle other cycles.
// ASK: llvm.call @__talos_eval_settle_exchanges_v1(
// ASK: cf.cond_br %{{.*}}, ^[[ASK:bb[0-9]+]], ^
// ASK: ^[[ASK]]:
// ASK-NEXT: llvm.call @talos_rt_v1_scheduler_count_generated_runs(
// CHECK: 8 8
// CHECK: 17 17
module top;
  bit clk, v, w;
  int n, x, y, a[128], b[128];
  always #1 clk = !clk;
  always @(posedge clk) begin
    n <= n + 7;
    v <= w;
    w <= !w;
  end
  always_comb begin
    a = '{default: 0};
    a[n[6:0]] = v ? b[n[6:0]] : n + 1;
  end
  always_comb begin
    b = '{default: 0};
    b[n[6:0]] = w ? a[n[6:0]] : n + 3;
  end
  initial begin
    #2 $display("%0d %0d", a[n[6:0]], b[n[6:0]]);
    #2 $display("%0d %0d", a[n[6:0]], b[n[6:0]]);
    $finish(0);
  end
endmodule
