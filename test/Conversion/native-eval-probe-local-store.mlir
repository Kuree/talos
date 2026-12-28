// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule,prepare-native-managed-roots,schedule-mark-clean-native-nba,schedule-specialize-native-eval)' | FileCheck %s

// A store to an automatic variable (IEEE 1800-2023 6.21) decides the branch
// that leads to the runtime service. Both probes keep it, as the body does,
// and drop only the NBA (10.4.2).
// CHECK-LABEL: simulation.func private @guarded.__talos_eval_body_0(
// CHECK: simulation.ref.store
// CHECK: simulation.nba.enqueue
// CHECK-LABEL: simulation.func private @guarded.__talos_eval_body_0.__talos_path_known
// CHECK: %[[KNOWN:.*]] = simulation.ref.alloc
// CHECK-NOT: simulation.nba.enqueue
// CHECK: simulation.ref.store %{{.*}} to %[[KNOWN]]
// CHECK-NOT: simulation.nba.enqueue
// CHECK: cf.cond_br
// CHECK-LABEL: simulation.func private @guarded.__talos_eval_body_0.__talos_checkpoint_path
// CHECK: %[[PATH:.*]] = simulation.ref.alloc
// CHECK-NOT: simulation.nba.enqueue
// CHECK: simulation.ref.store %{{.*}} to %[[PATH]]
// CHECK-NOT: simulation.nba.enqueue
// CHECK: cf.cond_br

!ctx = !simulation.context
!ref = !simulation.ref<i1>
!row = !simulation.unpacked_array<0 : 3 x i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @conditional {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !row design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "guarded"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p = simulation.spawn @guarded(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @guarded(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %m = simulation.context.storage %ctx[1] : !simulation.ref<!row>
      %q = simulation.context.storage %ctx[2] : !ref
      %i = simulation.context.storage %ctx[3] : !simulation.ref<i32>
      %none = simulation.aggregate.default : !row
      %local = simulation.ref.alloc %none : !row -> !simulation.ref<!row>
      %row = simulation.ref.load %m : !simulation.ref<!row> -> !row
      simulation.ref.store %row to %local : !row, !simulation.ref<!row>
      %index = simulation.ref.load %i : !simulation.ref<i32> -> i32
      %cell = simulation.ref.array_element %local[%index] : (!simulation.ref<!row>, i32) -> !ref
      %test = simulation.ref.load %cell : !ref -> i1
      simulation.nba.enqueue %test to %q : (i1, !ref) -> ()
      cf.cond_br %test, ^query, ^wait
    ^query:
      %verbosity = arith.constant 0 : i32
      simulation.stop %ctx, %verbosity
      cf.br ^wait
    }
  }
}
