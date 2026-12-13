// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

!bit = !talos.integral<1, false, false, 0 : 0, bit>
module {
  simulation.design @paths {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.path"
    simulation.net.decl 0 in 0 : i1 design
    simulation.net.decl 1 in 0 : i1 design
    simulation.driver.decl 0 in 0 drives 0 : i1 design
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @path(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<i1> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64},
        %source: !simulation.net<i1> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64},
        %snapshot: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {
          simulation.timing_path_rules = [
              #simulation.timing_path_rule<inputs = ["top.source"], snapshots = ["top.snapshot"], polarity = 0, delays = [3, 4, 5],
                  selection = #simulation.timing_path_selection<inputLows = [0], inputWidths = [1], outputLow = 0, outputWidth = 1, outputRootWidth = 1>,
                  condition = #simulation.timing_path_condition<kind = none, group = 0>>],
          simulation.bindings = [
              #simulation.argument_binding<path = "top.out", argument = 1, kind = lvalue_only, copyOut = false>,
              #simulation.argument_binding<path = "top.source", argument = 2, kind = direct, copyOut = false>,
              #simulation.argument_binding<path = "top.snapshot", argument = 3, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1 : i64, semantic_type = !bit}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.out", referenced_symbol = @out, semantic_type = !bit}> {}
        talos.sv.expression.named_value <{node_id = 3 : i64, referenced_path = "top.source", referenced_symbol = @source, semantic_type = !bit}> {}
      }
      simulation.return
    }
  }
}

// CHECK: %[[OLD:.*]] = simulation.driver.read %arg1 : !simulation.driver<i1> -> !simulation.logic<1>
// CHECK: simulation.logic.case_difference_mask %[[OLD]],
// CHECK: simulation.driver.drive_inertial_path
