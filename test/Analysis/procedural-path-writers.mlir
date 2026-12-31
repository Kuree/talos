// RUN: talos-opt %s --test-talos-procedural-path-writers 2>&1 | FileCheck %s --check-prefix=WRITES
// RUN: talos-opt %s --talos-sim-prune-procedural-path-marks | FileCheck %s --check-prefix=MARK
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s --check-prefix=GRAPH

// A registration site and the variable it delays have separate identities.
// WRITES: @path may-write
// WRITES: @other no-write
// WRITES: @choice may-write
// MARK-LABEL: simulation.func private @path(
// MARK: simulation.timing_path.mark_activation
// MARK-LABEL: simulation.func private @other(
// MARK-NOT: simulation.timing_path.mark_activation
// MARK-LABEL: simulation.func private @choice(
// MARK: simulation.timing_path.mark_activation

// Calling through a choice of references preserves both possible publication
// times for the path output. Only the immediate write is possible for %x.
// GRAPH-LABEL: simulation.func private @choice(
// GRAPH-SAME: effect = write, resource = storage, target = descriptor, descriptor = 2, {{[^>]*}}deferred = false
// GRAPH-SAME: effect = write, resource = storage, target = descriptor, descriptor = 2, {{[^>]*}}deferred = true
// GRAPH-SAME: effect = write, resource = storage, target = descriptor, descriptor = 3, {{[^>]*}}deferred = false
// GRAPH-NOT: descriptor = 3, {{[^>]*}}deferred = true

!ctx = !simulation.context
!ref = !simulation.ref<i1>
!arg = !simulation.argument_ref<i1>
module {
  simulation.design @writes {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 function hierarchy "sink"
    simulation.code_unit.decl 3 in 0 always hierarchy "path"
    simulation.code_unit.decl 4 in 0 always hierarchy "other"
    simulation.code_unit.decl 5 in 0 always hierarchy "choice"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      simulation.timing_path.procedural.register %ctx, %y inputs(%a) site 3 <{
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

    simulation.func private @sink(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %p: !arg {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %v = arith.constant true
      simulation.argument_ref.store %v to %p : i1, !arg
      simulation.return
    }

    simulation.func private @path(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      simulation.timing_path.mark_activation %ctx
      %y = simulation.context.storage %ctx[2] : !ref
      %p = simulation.argument_ref.from_ref %y : !ref -> !arg
      simulation.call @sink(%ctx, %p) : (!ctx, !arg) -> ()
      simulation.return
    }

    simulation.func private @other(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      simulation.timing_path.mark_activation %ctx
      %x = simulation.context.storage %ctx[3] : !ref
      %p = simulation.argument_ref.from_ref %x : !ref -> !arg
      simulation.call @sink(%ctx, %p) : (!ctx, !arg) -> ()
      simulation.return
    }

    simulation.func private @choice(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      simulation.timing_path.mark_activation %ctx
      %a = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %x = simulation.context.storage %ctx[3] : !ref
      %c = simulation.ref.load %a : !ref -> i1
      %ref = arith.select %c, %x, %y : !ref
      %p = simulation.argument_ref.from_ref %ref : !ref -> !arg
      simulation.call @sink(%ctx, %p) : (!ctx, !arg) -> ()
      simulation.return
    }
  }
}
