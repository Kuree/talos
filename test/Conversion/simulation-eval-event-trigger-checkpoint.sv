// RUN: talos -emit-talos %s | talos-opt --test-talos-native-backend='scheduler=eval timing=true' -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=TRACE < %t.trace
// RUN: FileCheck %s < %t.mlir

// Triggering a named event wakes its waiters (IEEE 1800-2023 15.5.1,
// 15.5.2). The predicate sees the increment privately. The source process
// performs the increment and the trigger once on the selected edge.
// TRACE: talos eval executor inventory: tier1=1 tier2=0 runtime_checkpoints=0
// TRACE-NOT: hot closure calls runtime
// CHECK: llvm.func @{{.*}}.__talos_eval_body_0.__talos_two_state_0(
// CHECK-SAME: schedule.process_checkpoint
// CHECK: llvm.func @{{.*}}.__talos_checkpoint_path
// CHECK: llvm.func @__talos_eval_four_state_fallback_v1_
// CHECK: llvm.call @talos_rt_v1_scheduler_execute_aot_actor

module top;
  bit clk = 0;
  int q, n;
  event e;
  always #5 clk = ~clk;
  always @(posedge clk) begin q = q + 1; if (q == 3) -> e; end
  always @(e) n++;
  initial #60 $finish;
endmodule
