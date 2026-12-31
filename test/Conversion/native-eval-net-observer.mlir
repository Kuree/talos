// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.readable_eval_state}"},simulation.design(talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule)' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule)' | FileCheck %s

// With VPI a body runs as a copy that addresses every net directly while no
// client watches or writes what its process uses (IEEE 1800-2023 38.34,
// 38.36). An expression that a wait evaluates, here @observer, does not take
// that from the processes that read or drive a net: neither body becomes a
// checkpoint of the runtime.
// CHECK-LABEL: simulation.func private @drive.__talos_eval_body_0(
// CHECK-NOT: checkpoint_only
// CHECK: simulation.driver.drive
// CHECK-LABEL: simulation.func private @read.__talos_eval_body_0(
// CHECK-NOT: checkpoint_only
// CHECK: simulation.net.read

!ctx = !simulation.context
!ref = !simulation.ref<i1>
!net = !simulation.net<i1>
!driver = !simulation.driver<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native.max_inline_ops = 0 : i64,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @nets {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.net.decl 0 in 0 : i1 design
    simulation.driver.decl 0 in 0 drives 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "drive"
    simulation.code_unit.decl 3 in 0 always hierarchy "read"
    simulation.code_unit.decl 4 in 0 observer hierarchy "observer"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %d = simulation.spawn @drive(%ctx, %clk) : !ctx, !ref -> !simulation.process
      %r = simulation.spawn @read(%ctx, %clk) : !ctx, !ref -> !simulation.process
      simulation.return
    }
    simulation.func @drive(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge negedge %clk to ^body : !ref
    ^body:
      %q = simulation.context.storage %ctx[1] : !ref
      %v = simulation.ref.load %q : !ref -> i1
      %n = simulation.context.driver %ctx[0] : !driver
      simulation.driver.drive %n = %v : !driver, i1
      cf.br ^wait
    }
    simulation.func @read(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %n = simulation.context.net %ctx[0] : !net
      %v = simulation.net.read %n : !net -> i1
      %q = simulation.context.storage %ctx[1] : !ref
      simulation.ref.store %v to %q : i1, !ref
      cf.br ^wait
    }
    simulation.func private @observer(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        -> i1 <{entry_kind = 14 : i32, code_unit_id = 4 : i64}> {
      %q = simulation.context.storage %ctx[1] : !ref
      %v = simulation.ref.load %q : !ref -> i1
      simulation.return %v : i1
    }
  }
}
