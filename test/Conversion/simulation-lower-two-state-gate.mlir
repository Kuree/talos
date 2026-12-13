// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

!logic1 = !talos.integral<1, false, false, 0 : 0, bit>

module attributes {native.two_state} {
  simulation.design @conditional_delay {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 continuous hierarchy "conditional_delay.bufif0"
    simulation.net.decl 0 in 0 : i1 design
    simulation.driver.decl 0 in 0 drives 0 : i1 design
    simulation.driver.decl 1 in 0 drives 0 : i1 design
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design

    // CHECK-LABEL: simulation.func @bufif0
    // CHECK: %[[LOW:.*]] = simulation.logic.mux
    // CHECK: %[[HIGH:.*]] = simulation.logic.mux
    // CHECK: %[[RELEASE:.*]] = simulation.logic.case_difference_mask %[[LOW]], %{{[0-9]+}}
    // CHECK: %[[PASS:.*]] = simulation.logic.to_bits %[[HIGH]]
    // CHECK: simulation.driver.drive_inertial_strength_pair %arg1 = %[[RELEASE]], %arg2 = %[[PASS]] transition {{.*}} : !simulation.driver<i1>, i1, !simulation.driver<i1>, i1, !simulation.logic<1>
    simulation.func @bufif0(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out_low: !simulation.driver<i1> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64, simulation.strength_driver_bank = 0 : i32},
        %out_high: !simulation.driver<i1> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64, simulation.strength_driver_bank = 1 : i32},
        %data: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %control: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {
          schedule.primitive_name = "bufif0",
          simulation.propagation_delays = array<i64: 2, 3, 4>,
          simulation.bindings = [
                      #simulation.argument_binding<path = "top.out", argument = 1, kind = lvalue_only, copyOut = false>,
                      #simulation.argument_binding<path = "top.out", argument = 2, kind = lvalue_only, copyOut = false>,
                      #simulation.argument_binding<path = "top.data", argument = 3, kind = direct, copyOut = false>,
                      #simulation.argument_binding<path = "top.control", argument = 4, kind = direct, copyOut = false>]
        } {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1 : i64, semantic_type = !logic1}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.out", referenced_symbol = @out, semantic_type = !logic1}> {}
        talos.sv.expression.empty_argument <{node_id = 3 : i64, semantic_type = !logic1}> {}
      }
      talos.sv.expression.named_value <{node_id = 4 : i64, referenced_path = "top.data", referenced_symbol = @data, semantic_type = !logic1}> {}
      talos.sv.expression.named_value <{node_id = 5 : i64, referenced_path = "top.control", referenced_symbol = @control, semantic_type = !logic1}> {}
      simulation.return
    }

  }
}
