// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule,prepare-native-managed-roots,schedule-mark-clean-native-nba,schedule-specialize-native-eval)' -o %t.mlir
// RUN: FileCheck %s < %t.mlir
// RUN: talos-opt %t.mlir --pass-pipeline='builtin.module(schedule-version-known-regions)' | FileCheck %s --check-prefix=REGION

// The guard of a two-state copy tests only the state whose reads are known by
// the facts at hand. Later passes prove more: in the copy the index is known,
// so i % 4 becomes an integer remainder that is always in range. The element
// can still hold X (IEEE 1800-2023 6.8), as the guard has not read the memory.
!c = !simulation.context
!l1 = !simulation.logic<1>
!l4 = !simulation.logic<4>
!l8 = !simulation.logic<8>
!mem = !simulation.unpacked_array<0 : 3 x !l8>
!r1 = !simulation.ref<!l1>
!r4 = !simulation.ref<!l4>
!r8 = !simulation.ref<!l8>
!rmem = !simulation.ref<!mem>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.optimization_level = 3 : i32,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @guarded_cover {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "top.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "top.remainder"
    simulation.storage.decl 0 in 0 : !l1 design
    simulation.storage.decl 1 in 0 : !l4 design
    simulation.storage.decl 2 in 0 : !mem design
    simulation.storage.decl 3 in 0 : !l8 design

    // Only the index (storage 1) is listed.
    // CHECK-LABEL: simulation.func private @remainder.__talos_eval_body_0.__talos_two_state_0(
    // CHECK-SAME: schedule.eval.known_state = array<i64: 1, 1, 0, 4>
    // The read keeps its unknown plane though its index is a known integer.
    // REGION-LABEL: simulation.func private @remainder.__talos_eval_body_0.__talos_two_state_0(
    // REGION: arith.remui
    // REGION: %[[ELEMENT:.*]] = simulation.ref.array_element
    // REGION-NEXT: %[[VALUE:.*]] = simulation.ref.load %[[ELEMENT]] : !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
    // REGION-NOT: simulation.logic.to_bits %[[VALUE]]
    // REGION: simulation.return
    simulation.func @root(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !r1
      %i = simulation.context.storage %ctx[1] : !r4
      %m = simulation.context.storage %ctx[2] : !rmem
      %two = simulation.logic.constant 2 : i4, 0 : i4 : !l4
      simulation.ref.store %two to %i : !l4, !r4
      %byte = simulation.logic.constant 5 : i8, 0 : i8 : !l8
      %element = simulation.ref.subelement %m[[2]] : !rmem -> !r8
      simulation.ref.store %byte to %element : !l8, !r8
      %clock = simulation.spawn @clock(%ctx, %clk) : !c, !r1 -> !simulation.process
      %r = simulation.spawn @remainder(%ctx, %clk) : !c, !r1 -> !simulation.process
      simulation.return
    }
    simulation.func @clock(
        %ctx: !c {simulation.capture_kind = 0 : i32},
        %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !r1 -> !l1
      %next = simulation.logic.unary bit_not %old : (!l1) -> !l1
      simulation.ref.store %next to %clk : !l1, !r1
      cf.br ^wait
    }
    simulation.func @remainder(
        %ctx: !c {simulation.capture_kind = 0 : i32},
        %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !r1
    ^body:
      %i = simulation.context.storage %ctx[1] : !r4
      %m = simulation.context.storage %ctx[2] : !rmem
      %out = simulation.context.storage %ctx[3] : !r8
      %index = simulation.ref.load %i : !r4 -> !l4
      %four = simulation.logic.constant 4 : i4, 0 : i4 : !l4
      %rem = simulation.logic.binary umod %index, %four : !l4
      %element = simulation.ref.array_element %m[%rem] : (!rmem, !l4) -> !r8
      %value = simulation.ref.load %element : !r8 -> !l8
      simulation.ref.store %value to %out : !l8, !r8
      cf.br ^wait
    }
  }
}
