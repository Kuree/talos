// RUN: talos-opt %s --talos-sim-prune-procedural-path-marks | FileCheck %s

// A path can be registered with either output. Its site identifies neither.
// CHECK-LABEL: simulation.func private @writer(
// CHECK: simulation.timing_path.mark_activation

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module {
  simulation.design @choice {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "writer"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %x = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %c = simulation.ref.load %a : !ref -> i1
      %dest = arith.select %c, %x, %y : !ref
      simulation.timing_path.procedural.register %ctx, %dest inputs(%a) site 3 <{
        condition_group = 0 : i32, condition_kind = 0 : i32,
        delays = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>,
        edge_identifier = 1 : i32, edge_sensitive = true, full = false,
        input_lows = array<i64: 0>, input_lsbs = array<i64: 0>,
        input_widths = array<i64: 1>, output_low = 0 : i64,
        output_root_width = 1 : i64, output_width = 1 : i64,
        pulse_error = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>,
        pulse_reject = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>
      }> : !ref, !ref
      simulation.return
    }
    simulation.func private @writer(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      simulation.timing_path.mark_activation %ctx
      %y = simulation.context.storage %ctx[2] : !ref
      %v = arith.constant true
      simulation.ref.store %v to %y : i1, !ref
      simulation.return
    }
  }
}
