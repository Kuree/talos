// RUN: talos-opt %s --talos-sim-prune-procedural-path-marks | FileCheck %s

module {
  simulation.design @prune_procedural_path_marks {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !simulation.logic<1> design
    simulation.storage.decl 2 in 0 : !simulation.logic<1> design
    simulation.code_unit.decl 10 in 0 root_initializer hierarchy "__talos_root"
    simulation.code_unit.decl 11 in 0 function hierarchy "top.pure_helper"
    simulation.code_unit.decl 12 in 0 function hierarchy "top.path_helper"
    simulation.code_unit.decl 13 in 0 function hierarchy "top.ref_writer"
    simulation.code_unit.decl 14 in 0 always hierarchy "top.cold_counter"
    simulation.code_unit.decl 15 in 0 always hierarchy "top.direct_writer"
    simulation.code_unit.decl 16 in 0 always hierarchy "top.call_writer"
    simulation.code_unit.decl 17 in 0 always hierarchy "top.ref_path_caller"
    simulation.code_unit.decl 18 in 0 always hierarchy "top.ref_other_caller"
    simulation.code_unit.decl 19 in 0 always hierarchy "top.fork_writer"
    simulation.code_unit.decl 20 in 0 initial hierarchy "top.fork_body"

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 10 : i64}> {
      %dest = simulation.context.storage %ctx[1] :
          !simulation.ref<!simulation.logic<1>>
      %src = simulation.context.net %ctx[0] :
          !simulation.net<!simulation.logic<1>>
      simulation.timing_path.procedural.register %ctx, %dest inputs(%src) site 1 <{
        condition_group = 0 : i32,
        condition_kind = 0 : i32,
        delays = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>,
        edge_identifier = 1 : i32,
        edge_sensitive = true,
        full = false,
        input_lows = array<i64: 0>,
        input_lsbs = array<i64: 0>,
        input_widths = array<i64: 1>,
        output_low = 0 : i64,
        output_root_width = 1 : i64,
        output_width = 1 : i64,
        pulse_error = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>,
        pulse_reject = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>
      }> : !simulation.ref<!simulation.logic<1>>, !simulation.net<!simulation.logic<1>>
      simulation.return
    }

    simulation.func private @pure_helper(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: i32 {simulation.capture_kind = 1 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 11 : i64}> {
      %c1 = arith.constant 1 : i32
      %r = arith.addi %x, %c1 : i32
      simulation.return %r : i32
    }

    simulation.func private @path_helper(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 12 : i64}> {
      %dest = simulation.context.storage %ctx[1] :
          !simulation.ref<!simulation.logic<1>>
      %v = simulation.logic.constant 1 : i1, 0 : i1 : !simulation.logic<1>
      simulation.ref.store_procedural_path %v to %dest site 1
          nonblocking = false : !simulation.ref<!simulation.logic<1>>,
          !simulation.logic<1>
      simulation.return
    }

    simulation.func private @ref_writer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.argument_ref<!simulation.logic<1>> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 13 : i64}> {
      %v = simulation.logic.constant 1 : i1, 0 : i1 : !simulation.logic<1>
      simulation.argument_ref.store %v to %q : !simulation.logic<1>,
          !simulation.argument_ref<!simulation.logic<1>>
      simulation.return
    }

    // CHECK-LABEL: simulation.func private @cold_counter(
    // CHECK-NOT: simulation.timing_path.mark_activation
    // CHECK: simulation.call @pure_helper
    simulation.func private @cold_counter(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %other: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 14 : i64}> {
      simulation.timing_path.mark_activation %ctx
      %c0 = arith.constant 0 : i32
      %r = simulation.call @pure_helper(%ctx, %c0) : (!simulation.context, i32) -> i32
      %v = simulation.logic.constant 1 : i1, 0 : i1 : !simulation.logic<1>
      simulation.ref.store %v to %other : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.return
    }

    // CHECK-LABEL: simulation.func private @direct_writer(
    // CHECK: simulation.timing_path.mark_activation
    simulation.func private @direct_writer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %dest: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 15 : i64}> {
      simulation.timing_path.mark_activation %ctx
      %v = simulation.logic.constant 1 : i1, 0 : i1 : !simulation.logic<1>
      simulation.ref.store_procedural_path %v to %dest site 1
          nonblocking = false : !simulation.ref<!simulation.logic<1>>,
          !simulation.logic<1>
      simulation.return
    }

    // CHECK-LABEL: simulation.func private @call_writer(
    // CHECK: simulation.timing_path.mark_activation
    simulation.func private @call_writer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 16 : i64}> {
      simulation.timing_path.mark_activation %ctx
      simulation.call @path_helper(%ctx) : (!simulation.context) -> ()
      simulation.return
    }

    // CHECK-LABEL: simulation.func private @ref_path_caller(
    // CHECK: simulation.timing_path.mark_activation
    simulation.func private @ref_path_caller(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %dest: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 17 : i64}> {
      simulation.timing_path.mark_activation %ctx
      %arg = simulation.argument_ref.from_ref %dest :
          !simulation.ref<!simulation.logic<1>> -> !simulation.argument_ref<!simulation.logic<1>>
      simulation.call @ref_writer(%ctx, %arg) :
          (!simulation.context, !simulation.argument_ref<!simulation.logic<1>>) -> ()
      simulation.return
    }

    // CHECK-LABEL: simulation.func private @ref_other_caller(
    // CHECK-NOT: simulation.timing_path.mark_activation
    // CHECK: simulation.call @ref_writer
    simulation.func private @ref_other_caller(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %other: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 18 : i64}> {
      simulation.timing_path.mark_activation %ctx
      %arg = simulation.argument_ref.from_ref %other :
          !simulation.ref<!simulation.logic<1>> -> !simulation.argument_ref<!simulation.logic<1>>
      simulation.call @ref_writer(%ctx, %arg) :
          (!simulation.context, !simulation.argument_ref<!simulation.logic<1>>) -> ()
      simulation.return
    }

    // CHECK-LABEL: simulation.func private @fork_writer(
    // CHECK: simulation.timing_path.mark_activation
    simulation.func private @fork_writer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 19 : i64}> {
      simulation.timing_path.mark_activation %ctx
      %p = simulation.spawn @fork_body(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @fork_body(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 20 : i64}> {
      simulation.call @path_helper(%ctx) : (!simulation.context) -> ()
      simulation.return
    }
  }
}
