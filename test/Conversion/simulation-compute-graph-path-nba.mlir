// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Retaining an argument and capturing a character address do not access
// the value. The NBA updates the string that owns the character (6.16,
// 10.4.2, 13.5.2).
!ctx = !simulation.context
!str = !simulation.string
!ref = !simulation.ref<!str>
!arg = !simulation.argument_ref<!str>
!char = !simulation.reference_path<i8>
module {
  simulation.design @retained {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !str design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "update"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @update(%ctx) : !ctx -> !simulation.process
      simulation.return
    }

    // CHECK-LABEL: simulation.func @update(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = nba, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: dynamic = true, deferred = true, trigger = none>], entry_kind
    simulation.func @update(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %s = simulation.context.storage %ctx[0] : !ref
      %owner = simulation.argument_ref.from_ref %s : !ref -> !arg
      simulation.argument_ref.frame_retain %owner : !arg
      %text = simulation.string.literal "s"
      %i = arith.constant 0 : i64
      %v = arith.constant 65 : i8
      %d = simulation.time.constant 1
      %ch = simulation.reference_path.string_character %ctx, %text[%i] watching %owner : (!ctx, !str, i64, !arg) -> !char
      simulation.reference_path.nba.enqueue %v to %ch after %d : (i8, !char, !simulation.time) -> ()
      simulation.argument_ref.frame_release %owner : !arg
      simulation.return
    }
  }
}
