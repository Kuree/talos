// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// IEEE 1800-2023 29.3.4, 29.5. Only a change of an input gives a sequential UDP
// its next state. Its process can run without one, when an unselected bit of
// `v[i]` changes.
!logic1 = !talos.integral<1, false, true, 0 : 0, logic>

module {
  simulation.design @held_state {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<1> design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.u0"
    simulation.net.decl 1 in 0 : !simulation.logic<1> design
    simulation.driver.decl 1 in 0 drives 1 : !simulation.logic<1> design
    simulation.code_unit.decl 2 in 0 continuous hierarchy "top.u1"

    // The last two rows would move on with each run.
    // CHECK-LABEL: simulation.func @toggle
    // CHECK-SAME: simulation.state_follows_inputs
    // CHECK: %[[TRUE:.*]] = arith.constant true
    // CHECK: cf.br ^[[LOOP:.*]](%{{.*}}, %[[TRUE]] : !simulation.logic<1>, i1)
    // CHECK: ^[[LOOP]](%[[LAST:.*]]: !simulation.logic<1>, %[[FIRST:.*]]: i1):
    // CHECK: %[[NOW:.*]] = simulation.logic.binary and
    // CHECK: %[[STATE:.*]] = arith.select
    // CHECK: %[[CHANGED:.*]] = simulation.logic.compare case_ne %[[LAST]], %[[NOW]]
    // CHECK: %[[EVALUATE:.*]] = arith.ori %[[FIRST]], %[[CHANGED]]
    // CHECK: %[[NEXT:.*]] = arith.select %[[EVALUATE]], %{{.*}}, %[[STATE]]
    // CHECK: simulation.driver.drive %arg2 = %[[NEXT]]
    // CHECK: %[[FALSE:.*]] = arith.constant false
    // CHECK: simulation.suspend.change %arg1 to ^[[LOOP]](%[[NOW]], %[[FALSE]] : !simulation.logic<1>, i1)
    simulation.func @toggle(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %out: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {
          schedule.primitive_name = "step",
          simulation.udp_metadata = #simulation.udp<name = "step", ports = ["q", "a"], portDirections = [2, 0], sequential = true, edgeSensitive = false, initValue = "1'b0",
                      rows = [#simulation.udp_row<inputs = "0", state = "?", output = "0", edge = false>,
                              #simulation.udp_row<inputs = "1", state = "0", output = "1", edge = false>,
                              #simulation.udp_row<inputs = "1", state = "1", output = "0", edge = false>]>,
          simulation.bindings = [
                      #simulation.argument_binding<path = "top.a", argument = 1, kind = direct, copyOut = false>,
                      #simulation.argument_binding<path = "top.q", argument = 2, kind = lvalue_only, copyOut = false>]
        } {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1 : i64, semantic_type = !logic1}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.q", referenced_symbol = @q, semantic_type = !logic1}> {}
        talos.sv.expression.empty_argument <{node_id = 3 : i64, semantic_type = !logic1}> {}
      }
      talos.sv.expression.named_value <{node_id = 4 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !logic1}> {}
      simulation.return
    }

    // The table of a latch gives the same state again, so it needs no test.
    // CHECK-LABEL: simulation.func @latch
    // CHECK-SAME: simulation.state_follows_inputs
    // CHECK-NOT: arith.ori
    // CHECK: simulation.suspend.change %arg1 to ^{{.*}}(%{{.*}} : !simulation.logic<1>)
    simulation.func @latch(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %out: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> attributes {
          schedule.primitive_name = "step",
          simulation.udp_metadata = #simulation.udp<name = "step", ports = ["q", "a"], portDirections = [2, 0], sequential = true, edgeSensitive = false, initValue = "1'b0",
                      rows = [#simulation.udp_row<inputs = "0", state = "?", output = "0", edge = false>,
                              #simulation.udp_row<inputs = "1", state = "1", output = "1", edge = false>,
                              #simulation.udp_row<inputs = "1", state = "b", output = "-", edge = false>]>,
          simulation.bindings = [
                      #simulation.argument_binding<path = "top.a", argument = 1, kind = direct, copyOut = false>,
                      #simulation.argument_binding<path = "top.q", argument = 2, kind = lvalue_only, copyOut = false>]
        } {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1 : i64, semantic_type = !logic1}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.q", referenced_symbol = @q, semantic_type = !logic1}> {}
        talos.sv.expression.empty_argument <{node_id = 3 : i64, semantic_type = !logic1}> {}
      }
      talos.sv.expression.named_value <{node_id = 4 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !logic1}> {}
      simulation.return
    }
  }
}
