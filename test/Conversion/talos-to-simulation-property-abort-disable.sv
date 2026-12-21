// RUN: talos -emit-slang %s | talos-opt --convert-slang-to-talos '--test-talos-set-module-attributes=attrs="{llvm.data_layout = \"e-m:e-p:64:64-i64:64-n8:16:32:64-S128\", llvm.target_triple = \"x86_64-unknown-linux-gnu\"}"' -o %t.talos.mlir
// RUN: talos-opt %t.talos.mlir '--lower-talos-to-sim=opt-level=0' | FileCheck %s --implicit-check-not='$concurrent_revoke'
// RUN: talos-opt %t.talos.mlir '--lower-talos-to-sim=opt-level=3' -o /dev/null
// RUN: talos-opt %t.talos.mlir '--lower-talos-to-sim=opt-level=3' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

// An asynchronous accept_on over bounded state.  Neither report action has a
// disable guard: a disable after the attempt ended does not cancel it
// (IEEE 1800-2023 16.12).
// CHECK-LABEL: simulation.func private @unit_0.fork.18.0.0(
// CHECK-NOT: arith.cmpi
// CHECK: simulation.return
// CHECK-LABEL: simulation.func private @unit_0.fork.18.1.1(
// CHECK-NOT: arith.cmpi
// CHECK: simulation.return
// IEEE 1800-2023 16.12: the Active disable canceller clears the complete
// bounded state before Observed.
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_cancel.18(
// CHECK-SAME: %arg4: !simulation.ref<i64>
// CHECK-SAME: ) <{
// CHECK-SAME: home_region = 2 : i32
// CHECK: simulation.ref.store {{.*}} to %arg4
// CHECK-NOT: simulation.ref.store
// CHECK-NOT: arith.addi
// CHECK: simulation.code_unit.decl
// Each asynchronous abort completion queues the report.  There is one site for
// each live age.
// CHECK-LABEL: simulation.func private @unit_0.$concurrent_abort.18(
// CHECK-SAME: %arg4: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}) <{
// CHECK: simulation.spawn @unit_0.fork.18.0.0(%arg0, %arg4)
// CHECK: simulation.spawn @unit_0.fork.18.0.0(%arg0, %arg4)
// CHECK-NOT: simulation.spawn @unit_0.fork.18.0.0
// On a property clock, the current unsampled disable condition branches before
// the sampled abort condition.  The same state is shared by both priority
// observers.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.asynchronous_property_abort
// CHECK-SAME: simulation.property_abort_action = "accept"
// CHECK: [[U0_CANCEL:%.*]] = simulation.spawn @unit_0.$concurrent_cancel.18
// CHECK: simulation.context.event
// CHECK: simulation.spawn @unit_0.$concurrent_abort.18
// CHECK: %[[U0_RESET:[0-9]+]] = simulation.ref.load %arg4
// CHECK-NEXT: %[[U0_RESET_TRUE:[0-9]+]] = simulation.logic.is_true %[[U0_RESET]]
// CHECK-NEXT: cf.cond_br %[[U0_RESET_TRUE]], ^bb3
// CHECK: ^bb4:
// CHECK-NEXT: %[[U0_KILL:[0-9]+]] = simulation.assert.sampled_read %arg0 from %arg5
// sync_reject_on needs no asynchronous abort actor, but shares the identical
// cancellation state.  Its sampled forced result queues the fail action only
// after the disable branch was false.
// CHECK-NOT: @unit_1.$concurrent_abort
// CHECK-LABEL: simulation.func private @unit_1.$concurrent_cancel.38(
// CHECK-SAME: %arg4: !simulation.ref<i64>
// CHECK-SAME: ) <{
// CHECK-SAME: home_region = 2 : i32
// CHECK: simulation.ref.store {{.*}} to %arg4
// CHECK-NOT: simulation.ref.store
// CHECK-NOT: arith.addi
// CHECK: simulation.code_unit.decl
// CHECK-NOT: @unit_1.$concurrent_abort
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.property_abort_action = "reject"
// CHECK-SAME: simulation.synchronous_property_abort
// CHECK: simulation.suspend.edge posedge
// CHECK: %[[U1_RESET:[0-9]+]] = simulation.ref.load %arg4
// CHECK-NEXT: %[[U1_RESET_TRUE:[0-9]+]] = simulation.logic.is_true %[[U1_RESET]]
// CHECK-NEXT: cf.cond_br %[[U1_RESET_TRUE]], ^bb3
// CHECK: ^bb4:
// CHECK-NEXT: %[[U1_KILL:[0-9]+]] = simulation.assert.sampled_read %arg0 from %arg5
// CHECK: ^bb5:
// CHECK: simulation.spawn @unit_1.fork.38.1.1(%arg0, %arg6)
// The persistent-delay monitor owns warm-up and eligible cells.  The Active
// canceller clears both.  The shared counted abort dispatcher also clears both
// and queues one fail report for every dynamically counted token.
// CHECK-LABEL: simulation.func private @unit_2.$concurrent_cancel.58(
// CHECK-SAME: %arg5: !simulation.ref<i64>
// CHECK-SAME: ) <{
// CHECK-SAME: home_region = 2 : i32
// CHECK: simulation.ref.store {{.*}} to %arg4
// CHECK: simulation.ref.store {{.*}} to %arg5
// CHECK-NOT: simulation.ref.store
// CHECK-NOT: arith.addi
// CHECK-LABEL: simulation.func private @unit_2.$concurrent_abort_count.58.reject(
// CHECK: %[[U2_WARM:[0-9]+]] = simulation.ref.load %arg1
// CHECK: simulation.ref.store {{.*}} to %arg1
// CHECK: %[[U2_ELIGIBLE:[0-9]+]] = simulation.ref.load %arg2
// CHECK-NEXT: simulation.ref.store {{.*}} to %arg2
// CHECK: simulation.spawn @unit_2.fork.58.1.1(%arg0, %arg3)
// CHECK-LABEL: simulation.func private @unit_2.$concurrent_abort.58(
// CHECK: simulation.call @unit_2.$concurrent_abort_count.58.reject(%arg0, %arg3, %arg4, %arg5,
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: simulation.asynchronous_property_abort
// CHECK-SAME: simulation.persistent_delay_aggregate_tokens
// CHECK-SAME: simulation.property_abort_action = "reject"
// CHECK: simulation.suspend.edge posedge
// CHECK: %[[U2_RESET:[0-9]+]] = simulation.ref.load %arg4
// CHECK-NEXT: %[[U2_RESET_TRUE:[0-9]+]] = simulation.logic.is_true %[[U2_RESET]]
// CHECK-NEXT: cf.cond_br %[[U2_RESET_TRUE]], ^bb3
// CHECK: ^bb4:
// CHECK-NEXT: %[[U2_KILL:[0-9]+]] = simulation.assert.sampled_read %arg0 from %arg5
// CHECK: ^bb5:
// CHECK: simulation.call @unit_2.$concurrent_abort_count.58.reject({{.*}}%c1_i64
// The fourth unit covers sync_accept_on and the prior chunk's outer temporal
// negation.  There is still no asynchronous abort actor; accept is forced true
// inside the abort and then inverted, so its clocked abort route selects fail.
// CHECK-NOT: @unit_3.$concurrent_abort
// CHECK-LABEL: simulation.func private @unit_3.$concurrent_cancel.78(
// CHECK-SAME: %arg4: !simulation.ref<i64>
// CHECK-SAME: ) <{
// CHECK-SAME: home_region = 2 : i32
// CHECK: simulation.ref.store {{.*}} to %arg4
// CHECK-NOT: simulation.ref.store
// CHECK-NOT: arith.addi
// CHECK: simulation.code_unit.decl
// CHECK-NOT: @unit_3.$concurrent_abort
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: simulation.property_abort_action = "accept"
// CHECK-SAME: simulation.synchronous_property_abort
// CHECK-SAME: simulation.temporal_property_negation
// CHECK-SAME: simulation.temporal_property_negation_outside_abort
// CHECK: simulation.suspend.edge posedge
// CHECK: %[[U3_RESET:[0-9]+]] = simulation.ref.load %arg4
// CHECK-NEXT: %[[U3_RESET_TRUE:[0-9]+]] = simulation.logic.is_true %[[U3_RESET]]
// CHECK-NEXT: cf.cond_br %[[U3_RESET_TRUE]], ^bb3
// CHECK: ^bb4:
// CHECK-NEXT: %[[U3_KILL:[0-9]+]] = simulation.assert.sampled_read %arg0 from %arg5
// CHECK: ^bb7:
// CHECK: simulation.spawn @unit_3.fork.78.1.1(%arg0, %arg6)
// CHECK-NOT: @unit_3.$concurrent_abort
// A forced asynchronous accept with no pass action still clears the monitor
// and queues no callback.
// CHECK-LABEL: simulation.func private @unit_4.$concurrent_abort.99(
// CHECK: ^bb2:
// CHECK-NEXT: {{.*}}arith.constant {{.*}} 0 : i64
// CHECK-NEXT: simulation.ref.store {{.*}} to %arg3
// CHECK-NEXT: cf.br ^bb1
// CHECK-NOT: simulation.spawn
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: simulation.asynchronous_property_abort
// CHECK-SAME: simulation.property_abort_action = "accept"
// A callback-free restrict property is the exact silent boundary: its async
// abort actor captures only context, sampled condition/event, and monitor state.
// CHECK-NOT: @unit_5.fork
// CHECK-LABEL: simulation.func private @unit_5.$concurrent_abort.114(%arg0: !simulation.context {{.*}}, %arg1: !simulation.ref<!simulation.logic<1>> {{.*}}, %arg2: !simulation.event {{.*}}, %arg3: !simulation.ref<i64> {{.*}}) <{
// CHECK: ^bb2:
// CHECK-NEXT: {{.*}}arith.constant {{.*}} 0 : i64
// CHECK-NEXT: simulation.ref.store {{.*}} to %arg3
// CHECK-NEXT: cf.br ^bb1
// CHECK-NOT: simulation.spawn
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK-SAME: simulation.asynchronous_property_abort
// CHECK-SAME: simulation.property_abort_action = "accept"

`timescale 1ns / 1ns
module top(
  input var logic clk,
  input var logic a,
  input var logic b,
  input var logic reset,
  input var logic kill,
  output var int hit);
  assert property (@(posedge clk) disable iff (reset) (accept_on (kill) (a ##2 b)))
    hit++;
  else
    hit--;
  assert property (@(posedge clk) disable iff (reset) (sync_reject_on (kill) (a ##1 b)))
    hit++;
  else
    hit--;
  assert property (@(posedge clk) disable iff (reset) (reject_on (kill) (a ##[2:$] b)))
    hit++;
  else
    hit--;
  assert property (@(posedge clk) disable iff (reset) (not (sync_accept_on (kill) (a ##1 b))))
    hit++;
  else
    hit--;
  assert property (@(posedge clk) disable iff (reset) (accept_on (kill) (a ##1 b)));
  restrict property (@(posedge clk) disable iff (reset) (accept_on (kill) (a ##1 b)));
endmodule
