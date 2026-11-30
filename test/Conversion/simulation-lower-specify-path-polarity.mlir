// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// IEEE 1800-2017 30.4.7 says path polarity does not modify functional data
// propagation. It also does not exchange the path delay banks: delay
// selection follows the destination transition. These hand-authored actors
// model the legal positive `+=>` buffer and negative `-=>` inverter cases.

!logic1 = !talos.integral<1, false, true, 0 : 0, logic>

module {
  simulation.design @specify_path_polarity_lowering {
    simulation.scope.decl 0
    simulation.code_unit.decl 9914001 in 0 continuous
        hierarchy "specify_path_polarity_lowering.positive"
    simulation.code_unit.decl 9914002 in 0 continuous
        hierarchy "specify_path_polarity_lowering.negative"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !simulation.logic<1> design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 1 in 0 : !simulation.logic<1> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<1> design
    simulation.driver.decl 1 in 0 drives 1 : !simulation.logic<1> design

    simulation.func @positive(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!simulation.logic<1>>
            {simulation.capture_kind = 5 : i32,
             simulation.descriptor_id = 0 : i64},
        %source: !simulation.ref<!simulation.logic<1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9914001 : i64}> attributes {
          schedule.primitive_name = "buf",
          simulation.propagation_delays = array<i64: 2, 3, 4>,
          simulation.bindings = [
                      #simulation.argument_binding<path = "top.positive", argument = 1, kind = lvalue_only, copyOut = false>,
                      #simulation.argument_binding<path = "top.source", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{
          assignment_kind = 0 : i32, node_id = 1 : i64,
          semantic_type = !logic1}> {
        talos.sv.expression.named_value <{
            node_id = 2 : i64, referenced_path = "top.positive",
            referenced_symbol = @positive_out, semantic_type = !logic1}> {}
        talos.sv.expression.empty_argument <{
            node_id = 3 : i64, semantic_type = !logic1}> {}
      }
      talos.sv.expression.named_value <{
          node_id = 4 : i64, referenced_path = "top.source",
          referenced_symbol = @source, semantic_type = !logic1}> {}
      simulation.return
    }

    simulation.func @negative(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.driver<!simulation.logic<1>>
            {simulation.capture_kind = 5 : i32,
             simulation.descriptor_id = 1 : i64},
        %source: !simulation.ref<!simulation.logic<1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9914002 : i64}> attributes {
          schedule.primitive_name = "not",
          simulation.propagation_delays = array<i64: 5, 6, 7>,
          simulation.bindings = [
                      #simulation.argument_binding<path = "top.negative", argument = 1, kind = lvalue_only, copyOut = false>,
                      #simulation.argument_binding<path = "top.source", argument = 2, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{
          assignment_kind = 0 : i32, node_id = 11 : i64,
          semantic_type = !logic1}> {
        talos.sv.expression.named_value <{
            node_id = 12 : i64, referenced_path = "top.negative",
            referenced_symbol = @negative_out, semantic_type = !logic1}> {}
        talos.sv.expression.empty_argument <{
            node_id = 13 : i64, semantic_type = !logic1}> {}
      }
      talos.sv.expression.named_value <{
          node_id = 14 : i64, referenced_path = "top.source",
          referenced_symbol = @source, semantic_type = !logic1}> {}
      simulation.return
    }
  }
}

// CHECK-LABEL: simulation.func @positive
// CHECK: %[[POSITIVE:.*]] = simulation.logic.binary and
// CHECK-DAG: %[[PR:.*]] = simulation.time.constant 2
// CHECK-DAG: %[[PF:.*]] = simulation.time.constant 3
// CHECK-DAG: %[[PZ:.*]] = simulation.time.constant 4
// CHECK: simulation.driver.drive_inertial %arg1 = %[[POSITIVE]] after[%[[PR]], %[[PF]], %[[PZ]]]

// CHECK-LABEL: simulation.func @negative
// CHECK: %[[NEGATIVE:.*]] = simulation.logic.unary bit_not
// CHECK-DAG: %[[NR:.*]] = simulation.time.constant 5
// CHECK-DAG: %[[NF:.*]] = simulation.time.constant 6
// CHECK-DAG: %[[NZ:.*]] = simulation.time.constant 7
// CHECK: simulation.driver.drive_inertial %arg1 = %[[NEGATIVE]] after[%[[NR]], %[[NF]], %[[NZ]]]
