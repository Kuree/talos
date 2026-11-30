// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!destination = !talos.ranged_unpacked_array<7 : 0 x !bit>
!replacement = !talos.ranged_unpacked_array<2 : 0 x !bit>
!simple_slice = !talos.ranged_unpacked_array<5 : 3 x !bit>
!indexed_slice = !talos.ranged_unpacked_array<4 : 6 x !bit>

module {
  simulation.design @slice_lvalue {
    simulation.code_unit.decl 9300001 in 0 initial
        hierarchy "test.slice_lvalue.9300001"
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 :
        !simulation.unpacked_array<7 : 0 x i1>
        design hierarchy "top.destination"
    simulation.storage.decl 1 in 0 :
        !simulation.unpacked_array<2 : 0 x i1>
        design hierarchy "top.replacement"

    // CHECK-LABEL: simulation.func @unit
    // CHECK-COUNT-3: simulation.ref.array_element %arg1
    // CHECK: simulation.aggregate.extract
    // CHECK: simulation.ref.store
    // CHECK: simulation.aggregate.extract
    // CHECK: simulation.ref.store
    // CHECK: simulation.aggregate.extract
    // CHECK: simulation.ref.store
    // CHECK-COUNT-3: simulation.ref.array_element %arg1
    // CHECK: simulation.aggregate.extract
    // CHECK: simulation.ref.store
    // CHECK: simulation.aggregate.extract
    // CHECK: simulation.ref.store
    // CHECK: simulation.aggregate.extract
    // CHECK: simulation.ref.store
    simulation.func @unit(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32},
        %destination:
            !simulation.ref<!simulation.unpacked_array<7 : 0 x i1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %replacement:
            !simulation.ref<!simulation.unpacked_array<2 : 0 x i1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64})
        <{
          entry_kind = 1 : i32,
          code_unit_id = 9300001 : i64
        }> attributes {
          simulation.bindings = [
            #simulation.argument_binding<path = "top.destination",
                argument = 1, kind = direct, copyOut = false>,
            #simulation.argument_binding<path = "top.replacement",
                argument = 2, kind = direct, copyOut = false>
          ]
        } {
      talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
        talos.sv.expression.assignment <{
            node_id = 2 : i64, assignment_kind = 0 : i32,
            semantic_type = !simple_slice}> {
          talos.sv.expression.range_select <{
              node_id = 3 : i64, selection_kind = 0 : i32,
              semantic_type = !simple_slice}> {
            talos.sv.expression.named_value <{
                node_id = 4 : i64, referenced_path = "top.destination",
                referenced_symbol = @destination,
                semantic_type = !destination}> {
            }
            talos.sv.expression.integer_literal <{
                node_id = 5 : i64, constant_value = "5",
                semantic_type = !int}> {
            }
            talos.sv.expression.integer_literal <{
                node_id = 6 : i64, constant_value = "3",
                semantic_type = !int}> {
            }
          }
          talos.sv.expression.named_value <{
              node_id = 7 : i64, referenced_path = "top.replacement",
              referenced_symbol = @replacement,
              semantic_type = !replacement}> {
          }
        }
      }
      talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
        talos.sv.expression.assignment <{
            node_id = 9 : i64, assignment_kind = 0 : i32,
            semantic_type = !indexed_slice}> {
          talos.sv.expression.range_select <{
              node_id = 10 : i64, selection_kind = 1 : i32,
              semantic_type = !indexed_slice}> {
            talos.sv.expression.named_value <{
                node_id = 11 : i64, referenced_path = "top.destination",
                referenced_symbol = @destination,
                semantic_type = !destination}> {
            }
            talos.sv.expression.integer_literal <{
                node_id = 12 : i64, constant_value = "4",
                semantic_type = !int}> {
            }
            talos.sv.expression.integer_literal <{
                node_id = 13 : i64, constant_value = "3",
                semantic_type = !int}> {
            }
          }
          talos.sv.expression.named_value <{
              node_id = 14 : i64, referenced_path = "top.replacement",
              referenced_symbol = @replacement,
              semantic_type = !replacement}> {
          }
        }
      }
      simulation.return
    }
  }
}
