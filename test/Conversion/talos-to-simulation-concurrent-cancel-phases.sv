// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos -o %t.talos.mlir
// RUN: talos-opt %t.talos.mlir '--lower-talos-to-sim=opt-level=0' | FileCheck %s --implicit-check-not='$concurrent_revoke'
// RUN: talos-opt %t.talos.mlir '--lower-talos-to-sim=opt-level=3' -o /dev/null

// IEEE 1800-2023 16.12: disable iff uses unsampled values and cancels only
// live attempts. An NBA disable pulse that ends before Observed must clear
// older attempts before a fresh attempt starts, even if the pulse occurs
// before the first attempt. The canceller therefore resumes in Active and
// clears live attempts before Observed, while assertion evaluation and user
// actions retain their phases.
// A successful attempt completes in Observed and queues its action in Reactive.
// A disable that comes after the attempt ended does not cancel it (16.12, and
// assertion a3 of 16.9.4), so there is no Reactive revoker and no disable
// epoch. Every disable iff assertion, including a one-cycle property, gets the
// canceller.

// The multi-cycle report guards on the Kill epoch.
// CHECK-LABEL: simulation.func private @unit_2.fork.{{[0-9.]+}}(
// CHECK-SAME: %arg3: i64
// CHECK-SAME: schedule.concurrent_report
// CHECK: simulation.assert.kill_epoch
// CHECK: arith.cmpi eq, {{.*}}, %arg3
// CHECK: simulation.ref.store
// CHECK: simulation.return
// The Active canceller clears the live attempt state and has no epoch.
// CHECK-LABEL: simulation.func private @unit_2.$concurrent_cancel.
// CHECK-SAME: %arg4: !simulation.ref<i64>
// CHECK-SAME: ) <{
// CHECK-SAME: home_region = 2 : i32
// CHECK-SAME: schedule.concurrent_cancel
// CHECK-SAME: schedule.priority_signal_resume
// CHECK: simulation.suspend.observe
// CHECK-SAME: resume_region = 2 : i32
// CHECK-SAME: schedule.concurrent_cancel_level_true
// CHECK: simulation.ref.store {{.*}} to %arg4
// CHECK-NOT: simulation.ref.store
// CHECK-NOT: arith.addi
// Evaluation stays Observed and Kill still clears live attempt state.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: home_region = 8 : i32
// CHECK: [[U2_CANCEL:%.*]] = simulation.spawn @unit_2.$concurrent_cancel.
// CHECK: simulation.suspend.edge
// CHECK-SAME: resume_region = 8 : i32
// CHECK: simulation.assert.kill_epoch {{.*}} {simulation.concurrent_kill_epoch_check}
// CHECK: simulation.ref.store
// CHECK: simulation.spawn @unit_2.fork.{{[0-9.]+}}(%arg0, %arg5, {{.*}})
// A one-cycle property has no live state across Observed evaluations. It still
// gets the canceller, and its queued report has no epoch comparison.
// CHECK-LABEL: simulation.func private @unit_3.fork.
// CHECK-SAME: schedule.concurrent_report
// CHECK-NOT: arith.cmpi
// CHECK: simulation.return
// CHECK-LABEL: simulation.func private @unit_3.$concurrent_cancel.
// CHECK-SAME: %arg4: !simulation.ref<i64>
// CHECK-SAME: ) <{
// CHECK-SAME: home_region = 2 : i32
// CHECK-SAME: schedule.concurrent_cancel
// CHECK: simulation.suspend.observe
// CHECK-SAME: resume_region = 2 : i32
// CHECK: simulation.ref.store {{.*}} to %arg4
// CHECK-NOT: simulation.ref.store
// CHECK-NOT: arith.addi
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: home_region = 8 : i32
// CHECK: [[U3_CANCEL:%.*]] = simulation.spawn @unit_3.$concurrent_cancel.
// CHECK: simulation.suspend.edge
// CHECK: simulation.logic.is_true
// CHECK: simulation.spawn @unit_3.fork.

module concurrent_cancel_phases(
    input var logic clk, kill, launch, ack);
  int hits = 0;
  initial $assertkill(0, attempt);
  attempt: cover property (@(posedge clk) disable iff (kill) launch ##1 ack)
    hits = hits + 1;
  completed: cover property (@(posedge clk) disable iff (kill) launch)
    hits = hits + 1;
endmodule
