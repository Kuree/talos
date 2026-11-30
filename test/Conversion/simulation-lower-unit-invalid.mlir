// RUN: not talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' 2>&1 | FileCheck %s

// Exercise unit-lowering rejection directly on prepared semantic IR. This is
// pass coverage and intentionally does not involve the SystemVerilog driver.

!bit8 = !talos.integral<8, false, false, 7 : 0, bit>
!logic8 = !talos.integral<8, false, true, 7 : 0, logic>

module {
  simulation.design @invalid_units {
    simulation.code_unit.decl 9000001 in 0 always_comb
        hierarchy "test.invalid_units.type_reference.9000001"
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design hierarchy "top.result"

    simulation.func @type_reference(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %result: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{
          entry_kind = 4 : i32,
          code_unit_id = 9000001 : i64
        }> attributes {
          simulation.bindings = [
            #simulation.argument_binding<path = "top.result", argument = 1,
                                          kind = direct, copyOut = false>
          ]
        } {
      talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
        talos.sv.expression.assignment <{
            node_id = 2 : i64, assignment_kind = 0 : i32,
            semantic_type = !bit8}> {
          talos.sv.expression.named_value <{
              node_id = 3 : i64, referenced_path = "top.result",
              referenced_symbol = @result, semantic_type = !bit8}> {
          }
          talos.sv.expression.conversion <{
              node_id = 4 : i64, semantic_type = !bit8}> {
            talos.sv.expression.type_reference <{
                node_id = 5 : i64, semantic_type = !logic8}> {
            }
          }
        }
      }
      simulation.return
    }
  }
}

// CHECK: unsupported semantic node in the first simulation slice
// CHECK-SAME: talos.sv.expression.type_reference
