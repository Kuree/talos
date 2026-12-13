// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-specialize-static-state-nba),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s
// RUN: talos-opt %s '--test-talos-edit-attributes=match={test.owner} set={schedule.inherit_home}' | talos-opt --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-specialize-static-state-nba),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=DYNAMIC

// A fixed Reactive writer stages directly at Re-NBA. A caller-relative
// writer stages into the same accumulator with its issuing activation's region.
module attributes {schedule.native_scheduler = 2 : i32, llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @regions {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "regions.writer"
    simulation.code_unit.decl 2 in 0 root_initializer hierarchy "regions.root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @writer(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32, home_region = 10 : i32}> attributes {test.owner} {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %one = arith.constant true
      simulation.nba.enqueue %one to %q : (i1, !simulation.ref<i1>) -> ()
      simulation.return
    }
  }
}
// CHECK-LABEL: llvm.func @writer(
// CHECK: %[[ACC:.*]] = llvm.mlir.addressof @__talos_aot_nba_accumulator_0
// CHECK: %[[REGION:.*]] = llvm.mlir.constant(6 : i32)
// CHECK-NEXT: %[[FIELD:.*]] = llvm.getelementptr %[[ACC]][100]
// CHECK-NEXT: llvm.store %[[REGION]], %[[FIELD]]
// DYNAMIC-LABEL: llvm.func @writer(
// DYNAMIC: %[[ACC:.*]] = llvm.mlir.addressof @__talos_aot_nba_accumulator_0
// DYNAMIC: %[[REGION:.*]] = llvm.call @talos_rt_v1_nba_commit_region
// DYNAMIC-NEXT: %[[FIELD:.*]] = llvm.getelementptr %[[ACC]][100]
// DYNAMIC-NEXT: llvm.store %[[REGION]], %[[FIELD]]
