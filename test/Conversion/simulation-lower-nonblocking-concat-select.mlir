// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// IEEE 1800-2023 10.4.2, 11.5.1, 25.5.4: a nonblocking assignment to a select
// of a concatenation ({a, b}) updates only the selected bits of each operand
// and reads neither operand.

!int = !talos.integral<32, true, false, 31 : 0, int>
!l8 = !talos.integral<8, false, true, 7 : 0, logic>
!l4 = !talos.integral<4, false, true, 3 : 0, logic>
!b5 = !talos.integral<5, false, false, 4 : 0, bit>
!b13 = !talos.ranged_packed_array<12 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!c = !simulation.context
!rl8 = !simulation.ref<!simulation.logic<8>>
!rl4 = !simulation.ref<!simulation.logic<4>>
!r5 = !simulation.ref<i5>
!r32 = !simulation.ref<i32>
#bind = [
  #simulation.argument_binding<path = "a", argument = 1, kind = direct, copyOut = false>,
  #simulation.argument_binding<path = "b", argument = 2, kind = direct, copyOut = false>,
  #simulation.argument_binding<path = "i", argument = 3, kind = direct, copyOut = false>,
  #simulation.argument_binding<path = "v", argument = 4, kind = direct, copyOut = false>]

simulation.design @units {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 initial hierarchy "c"
  simulation.code_unit.decl 2 in 0 initial hierarchy "v"
  simulation.code_unit.decl 3 in 0 initial hierarchy "o"
  simulation.storage.decl 0 in 0 : !simulation.logic<8> design hierarchy "a"
  simulation.storage.decl 1 in 0 : i5 design hierarchy "b"
  simulation.storage.decl 2 in 0 : i32 design hierarchy "i"
  simulation.storage.decl 3 in 0 : !simulation.logic<4> design hierarchy "v"

  // {a, b}[7:4] <= v;
  // CHECK-LABEL: simulation.func @constant(
  // CHECK-NOT: simulation.ref.load %arg{{[12]}}
  // CHECK: %[[V:.+]] = simulation.ref.load %arg4
  // CHECK-DAG: %[[A:.+]] = simulation.ref.extract %arg1 from 0 : !simulation.ref<!simulation.logic<8>> -> !simulation.ref<!simulation.logic<3>>
  // CHECK-DAG: %[[B:.+]] = simulation.ref.extract %arg2 from 4 : !simulation.ref<i5> -> !simulation.ref<i1>
  // CHECK: %[[HI:.+]] = simulation.logic.extract %[[V]] from 1 : !simulation.logic<4> -> !simulation.logic<3>
  // CHECK: simulation.nba.enqueue %[[HI]] to %[[A]]
  // CHECK: %[[LO:.+]] = simulation.logic.extract %[[V]] from 0 : !simulation.logic<4> -> !simulation.logic<1>
  // CHECK: %[[BIT:.+]] = simulation.logic.to_bits %[[LO]]
  // CHECK: simulation.nba.enqueue %[[BIT]] to %[[B]]
  // CHECK-NEXT: simulation.return
  simulation.func @constant(%c: !c {simulation.capture_kind = 0 : i32}, %a: !rl8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !r5 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %i: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %v: !rl4 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = #bind, simulation.delay_scale = 1 : i64} {
    talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 2 : i64, semantic_type = !l4}> {
        talos.sv.expression.range_select <{node_id = 3 : i64, selection_kind = 0 : i32, semantic_type = !l4}> {
          talos.sv.expression.concatenation <{node_id = 4 : i64, semantic_type = !b13}> {
            talos.sv.expression.named_value <{node_id = 5 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !l8}> {}
            talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "b", referenced_symbol = @b, semantic_type = !b5}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 7 : i64, semantic_type = !int}> attributes {is_signed = true} {}
          talos.sv.expression.integer_literal <{constant_value = "4", node_id = 8 : i64, semantic_type = !int}> attributes {is_signed = true} {}
        }
        talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "v", referenced_symbol = @v, semantic_type = !l4}> {}
      }
    }
    simulation.return
  }

  // {a, b}[i +: 4] <= v; index is read once.
  // CHECK-LABEL: simulation.func @variable(
  // CHECK-NOT: simulation.ref.load %arg{{[12]}}
  // CHECK: %[[V:.+]] = simulation.ref.load %arg4
  // CHECK: %[[I:.+]] = simulation.ref.load %arg3
  // CHECK: %[[LO:.+]] = arith.extsi %[[I]] : i32 to i66
  // CHECK: %[[FIVE:.+]] = arith.constant 5 : i66
  // CHECK: %[[INA:.+]] = arith.subi %[[LO]], %[[FIVE]] : i66
  // CHECK: %[[A:.+]] = simulation.ref.dyn_extract %arg1 from %[[INA]] : (!simulation.ref<!simulation.logic<8>>, i66) -> !simulation.ref<!simulation.logic<4>>
  // CHECK: simulation.nba.enqueue %[[V]] to %[[A]]
  // CHECK: %[[BITS:.+]] = simulation.logic.to_bits %[[V]]
  // CHECK: %[[B:.+]] = simulation.ref.dyn_extract %arg2 from %[[LO]] : (!simulation.ref<i5>, i66) -> !simulation.ref<i4>
  // CHECK: simulation.nba.enqueue %[[BITS]] to %[[B]]
  // CHECK-NEXT: simulation.return
  simulation.func @variable(%c: !c {simulation.capture_kind = 0 : i32}, %a: !rl8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !r5 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %i: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %v: !rl4 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = #bind, simulation.delay_scale = 1 : i64} {
    talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 11 : i64, semantic_type = !l4}> {
        talos.sv.expression.range_select <{node_id = 12 : i64, selection_kind = 1 : i32, semantic_type = !l4}> {
          talos.sv.expression.concatenation <{node_id = 13 : i64, semantic_type = !b13}> {
            talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !l8}> {}
            talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "b", referenced_symbol = @b, semantic_type = !b5}> {}
          }
          talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "i", referenced_symbol = @i, semantic_type = !int}> {}
          talos.sv.expression.integer_literal <{constant_value = "4", node_id = 17 : i64, semantic_type = !int}> attributes {is_signed = true} {}
        }
        talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "v", referenced_symbol = @v, semantic_type = !l4}> {}
      }
    }
    simulation.return
  }

  // {a, b}[11 +: 4] <= v; reaches past the end of a.
  // CHECK-LABEL: simulation.func @outside(
  // CHECK-NOT: simulation.ref.load %arg{{[12]}}
  // CHECK: %[[V:.+]] = simulation.ref.load %arg4
  // CHECK: %[[A:.+]] = simulation.ref.extract %arg1 from 6 : !simulation.ref<!simulation.logic<8>> -> !simulation.ref<!simulation.logic<2>>
  // CHECK: %[[LO:.+]] = simulation.logic.extract %[[V]] from 0 : !simulation.logic<4> -> !simulation.logic<2>
  // CHECK-NEXT: simulation.nba.enqueue %[[LO]] to %[[A]]
  // CHECK-NEXT: simulation.return
  simulation.func @outside(%c: !c {simulation.capture_kind = 0 : i32}, %a: !rl8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !r5 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %i: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %v: !rl4 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> attributes {simulation.bindings = #bind, simulation.delay_scale = 1 : i64} {
    talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 20 : i64, semantic_type = !l4}> {
        talos.sv.expression.range_select <{node_id = 21 : i64, selection_kind = 1 : i32, semantic_type = !l4}> {
          talos.sv.expression.concatenation <{node_id = 22 : i64, semantic_type = !b13}> {
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !l8}> {}
            talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "b", referenced_symbol = @b, semantic_type = !b5}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "11", node_id = 25 : i64, semantic_type = !int}> attributes {is_signed = true} {}
          talos.sv.expression.integer_literal <{constant_value = "4", node_id = 26 : i64, semantic_type = !int}> attributes {is_signed = true} {}
        }
        talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "v", referenced_symbol = @v, semantic_type = !l4}> {}
      }
    }
    simulation.return
  }
}
