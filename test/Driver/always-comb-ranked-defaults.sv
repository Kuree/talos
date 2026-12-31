// RUN: talos -O3 --dump-ir-after=materialize-native-processes --dump-ir-path=%t.mlir %s
// RUN: FileCheck %s --check-prefix=GROUP < %t.mlir
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O0 --explain-scheduler %s -o %t.low 2>&1 | FileCheck %s --check-prefix=PLAN --allow-empty
// RUN: %t.low | FileCheck %s
// RUN: talos -O0 --native-scheduler=generic --compile-threads=1 --dump-ir-after=talos-sim-materialize-compute-fusion --dump-ir-path=%t.generic %s
// RUN: FileCheck %s --check-prefix=FRAME < %t.generic

// The load of x after its default reads this activation's store. The
// filtered process watches q and y, so only a peer can reawaken it. Its
// ready bit can be consumed after the call, before the peer runs (9.4.2).
// GROUP-LABEL: llvm.func @__talos_eval_ranked_group_0(
// GROUP: func.call {{.*}}schedule.eval.group_member
// GROUP-NEXT: schedule.ready.update {{.*}}consume = true
// PLAN-NOT: no fast clock loop
// A runtime-only process carries the private count across its wait.
// FRAME-NOT: schedule.exchange_countdown
// FRAME: simulation.scheduler.cohort
// FRAME: simulation.suspend.any {{.*}} : !simulation.ref<i32>, !simulation.ref<i32>, i32
// CHECK: 4 5 1
module top;
  bit clk, seen;
  int q;
  int x[2], y[2], z[2];
  always #2 clk = !clk;
  always_ff @(posedge clk) q <= q + 1;
  for (genvar i = 0; i < 2; i++) begin
    always_comb begin
      x[i] = 0;
      if (!q[31]) x[i] = q + i;
      z[i] = q[31] ? x[i] : y[i];
    end
    always_comb begin
      y[i] = x[i];
      if (q[31]) y[i] = 0;
    end
  end
  always @(posedge x[0][0]) seen = 1;
  initial begin
    #17 $display("%0d %0d %b", z[0], z[1], seen);
    $finish(0);
  end
endmodule
