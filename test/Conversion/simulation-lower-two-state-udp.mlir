// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

!logic1 = !talos.integral<1, false, false, 0 : 0, bit>

module attributes {native.two_state} {
  simulation.design @sequential_udp_lowering {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.latch"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.net.decl 0 in 0 : i1 design
    simulation.driver.decl 0 in 0 drives 0 : i1 design

    // CHECK-LABEL: simulation.func @latch
    // CHECK: %[[PREV:.*]] = simulation.logic.constant false, false : !simulation.logic<1>
    // CHECK: %[[INIT:.*]] = arith.constant true
    // CHECK: simulation.driver.drive_changed %arg2 = %[[INIT]] : !simulation.driver<i1>, i1
    // CHECK: cf.br ^{{.*}}(%[[PREV]] : !simulation.logic<1>)
    // CHECK: %[[RAW:.*]] = simulation.driver.read %arg2 : !simulation.driver<i1> -> i1
    // CHECK: simulation.logic.from_bits %[[RAW]] : i1 -> !simulation.logic<1>
    simulation.func @latch(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %in: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %out: !simulation.driver<i1> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {
          schedule.primitive_name = "latch",
          simulation.udp_metadata = #simulation.udp<name = "latch", ports = ["out", "in"], portDirections = [2, 0], sequential = true, edgeSensitive = false, initValue = "1'b1",
                      rows = [#simulation.udp_row<inputs = "0", state = "?", output = "-", edge = false>,
                        #simulation.udp_row<inputs = "1", state = "?", output = "0", edge = false>]>,
          simulation.bindings = [
                      #simulation.argument_binding<path = "top.in", argument = 1, kind = direct, copyOut = false>,
                      #simulation.argument_binding<path = "top.out", argument = 2, kind = lvalue_only, copyOut = false>]
        } {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1 : i64, semantic_type = !logic1}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.out", referenced_symbol = @out, semantic_type = !logic1}> {}
        talos.sv.expression.empty_argument <{node_id = 3 : i64, semantic_type = !logic1}> {}
      }
      talos.sv.expression.named_value <{node_id = 4 : i64, referenced_path = "top.in", referenced_symbol = @in, semantic_type = !logic1}> {}
      simulation.return
    }
  }
}
