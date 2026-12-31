// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode,convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2>&1 | FileCheck %s

// Nothing changes the snapshot of the sampled values within a time step (IEEE
// 1800-2023 4.4.2.1, 16.5.1). A large array that is sampled as a whole stays
// there, and an element of it is one load. The copy of the whole array serves
// only a run without a snapshot.
// CHECK-LABEL: simulation.func private @observed(
// CHECK: llvm.call @talos_rt_v1_sampled_plane(
// CHECK: cf.cond_br %{{.+}}, ^[[JOIN:bb[0-9]+]](%{{.+}} : !llvm.ptr), ^[[SLOW:bb[0-9]+]]
// CHECK: ^[[SLOW]]:
// CHECK: llvm.call @talos_rt_v1_sampled_read(
// CHECK: ^[[JOIN]](%[[ROW:.+]]: !llvm.ptr):
// CHECK-NOT: i8192
// CHECK: llvm.getelementptr %[[ROW]][1020]
!bit = !simulation.ref<i1>
!row = !simulation.unpacked_array<0 : 255 x i32>
!ref = !simulation.ref<!row>
!out = !simulation.ref<i32>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable} {
  simulation.design @rows {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !row design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "observed"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !out
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %p1 = simulation.spawn @observed(%ctx, %clk, %a, %y) : !simulation.context, !bit, !ref, !out -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %true = arith.constant true
      %old = simulation.ref.load %clk : !bit -> i1
      %next = arith.xori %old, %true : i1
      simulation.ref.store %next to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @observed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %y: !out {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> : !bit
    ^body:
      %0 = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> !row
      %1 = simulation.aggregate.extract %0[255] : (!row) -> i32
      simulation.nba.enqueue %1 to %y : (i32, !out) -> ()
      cf.br ^wait
    }
  }
}
