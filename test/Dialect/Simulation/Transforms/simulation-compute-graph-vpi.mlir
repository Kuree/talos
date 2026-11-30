// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s --check-prefix=OFF
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph))' | FileCheck %s --check-prefix=READ
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph))' | FileCheck %s --check-prefix=FULL
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-specialize-static-state-nba))' | FileCheck %s --check-prefix=READ-SPEC
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-specialize-static-state-nba))' | FileCheck %s --check-prefix=FULL-SPEC
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-plan-static-superstep{missed-remarks=true}))' > %t.no-superstep 2> %t.superstep-remarks
// RUN: FileCheck %s --check-prefix=NO-SUPERSTEP < %t.no-superstep
// RUN: FileCheck %s --check-prefix=SUPERSTEP-REMARK < %t.superstep-remarks

module {
  // NO-SUPERSTEP-NOT: schedule.static_superstep
  // SUPERSTEP-REMARK: remark: static superstep not planned: missing root initializer
  simulation.design @vpi {
    simulation.code_unit.decl 9000001 in 0 initial hierarchy "test.vpi.repeats.9000001"
    simulation.code_unit.decl 9000002 in 0 initial hierarchy "test.vpi.once.9000002"
    simulation.code_unit.decl 9000003 in 0 initial hierarchy "test.vpi.override.9000003"
    simulation.code_unit.decl 9000004 in 0 initial hierarchy "test.vpi.wide.9000004"
    simulation.scope.decl 0

    // VPI capability is a property of the whole compilation, so it reaches
    // every visible descriptor.
    // OFF: simulation.storage.decl 0 {{.*}}observability = 0
    // READ: simulation.storage.decl 0 {{.*}}observability = 1
    // FULL: simulation.storage.decl 0 {{.*}}observability = 2
    // READ-SPEC: schedule.static_specialization<version = 1, maxPackedWidth = 64
    // READ-SPEC-SAME: static_state_root<descriptor = 0, width = 8, direct = true, guarded = false, nba = true>
    // READ-SPEC-SAME: static_state_root<descriptor = 1, width = 256, direct = true, guarded = false, nba = true>
    // READ-SPEC-SAME: static_state_root<descriptor = 2, width = 8, direct = false, guarded = true, nba = false>
    // READ-SPEC-SAME: static_actor_root<function = @once, descriptor = 0, read = false, write = true>
    // READ-SPEC-SAME: static_actor_root<function = @repeats, descriptor = 0, read = false, write = true>
    // READ-SPEC-SAME: static_actor_root<function = @wide, descriptor = 1, read = false, write = true>
    // READ-SPEC-SAME: nbaRoots = [0, 1]
    // FULL-SPEC: schedule.static_specialization<version = 1, maxPackedWidth = 64
    // FULL-SPEC-SAME: static_state_root<descriptor = 0, width = 8, direct = false, guarded = true, nba = true>
    // FULL-SPEC-SAME: static_state_root<descriptor = 1, width = 256, direct = false, guarded = true, nba = true>
    // FULL-SPEC-SAME: static_state_root<descriptor = 2, width = 8, direct = false, guarded = true, nba = false>
    // FULL-SPEC-SAME: nbaRoots = [0, 1]
    simulation.storage.decl 0 in 0 : !simulation.logic<8> design
    simulation.storage.decl 1 in 0 : !simulation.unpacked_array<0 : 7 x i32> design
    simulation.storage.decl 2 in 0 : !simulation.logic<8> design

    simulation.func @repeats(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %dst: !simulation.ref<!simulation.logic<8>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9000001 : i64}> {
      %delay = simulation.time.constant 1
      cf.br ^loop
    ^loop:
      %value = simulation.logic.constant 1 : i8, 0 : i8 : !simulation.logic<8>
      // A repeated immediate assignment to one known root accumulates in
      // generated state. Writable VPI deposits enter through the bytecode
      // transition stage at a scheduler boundary, so they cannot interleave
      // with staging and commit.
      // OFF: storage = root_accumulator
      // READ: storage = root_accumulator
      // FULL: storage = root_accumulator
      simulation.nba.enqueue %value to %dst : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      simulation.suspend.delay %delay to ^loop
    }

    simulation.func @once(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %dst: !simulation.ref<!simulation.logic<8>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9000002 : i64}> {
      %value = simulation.logic.constant 0 : i8, 0 : i8 : !simulation.logic<8>
      // A site proven single-shot keeps its fixed slot in every VPI mode:
      // there is no second update for an external writer to interleave with.
      // OFF: storage = fixed_slot
      // READ: storage = fixed_slot
      // FULL: storage = fixed_slot
      simulation.nba.enqueue %value to %dst : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      simulation.return
    }

    simulation.func @override(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %dst: !simulation.ref<!simulation.logic<8>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9000003 : i64}> {
      %value = simulation.logic.constant 42 : i8, 0 : i8 : !simulation.logic<8>
      simulation.override %dst = %value assign false : !simulation.ref<!simulation.logic<8>>, !simulation.logic<8>
      simulation.release_override %dst assign false : !simulation.ref<!simulation.logic<8>>
      simulation.return
    }

    // Wide fixed packed NBA roots participate in the same canonical plan as
    // narrow direct-state roots. Native lowering may select its generated
    // accumulator while bytecode consumes the same ordered site inventory.
    simulation.func @wide(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %dst: !simulation.ref<!simulation.unpacked_array<0 : 7 x i32>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9000004 : i64}> {
      %word = arith.constant 1 : i32
      %value = simulation.aggregate.construct %word, %word, %word, %word, %word, %word, %word, %word : (i32, i32, i32, i32, i32, i32, i32, i32) -> !simulation.unpacked_array<0 : 7 x i32>
      simulation.nba.enqueue %value to %dst : (!simulation.unpacked_array<0 : 7 x i32>, !simulation.ref<!simulation.unpacked_array<0 : 7 x i32>>) -> ()
      simulation.return
    }
  }
}
