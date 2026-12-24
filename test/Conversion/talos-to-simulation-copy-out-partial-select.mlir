// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 11.5.1, 13.5: a task copies its output out to v[1][i -: 2],
// which can reach outside of the element v[1]. The store writes the whole
// selection only where it lies in the element, and replaces a part of its first
// or last two bits where the selection reaches over one end; no store goes
// through a selection that was not compared first.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.task.call @unit_0(
// CHECK-NOT: simulation.ref.dyn_extract
// CHECK: %[[ELEMENT:.*]] = simulation.ref.subelement %{{.*}}{{\[\[}}1]]
// CHECK-NOT: simulation.ref.dyn_extract
// CHECK: %[[LOW:.*]] = arith.subi
// CHECK-NOT: simulation.ref.dyn_extract
// CHECK: arith.cmpi sge, %[[LOW]],
// CHECK: arith.cmpi sle, %[[LOW]],
// CHECK: %[[INSIDE:.*]] = arith.andi
// CHECK-NEXT: cf.cond_br %[[INSIDE]], ^[[WHOLE:.*]], ^
// CHECK: ^[[WHOLE]]:
// CHECK-NEXT: %[[PART:.*]] = simulation.ref.dyn_extract %[[ELEMENT]] from %[[LOW]]
// CHECK-NEXT: simulation.ref.store %{{.*}} to %[[PART]]
// CHECK-NOT: simulation.ref.dyn_extract
// CHECK: arith.cmpi sgt, %[[LOW]], %{{c-2_.*}} :
// CHECK: arith.cmpi slt, %[[LOW]], %{{c8_.*}} :
// CHECK-NOT: simulation.ref.dyn_extract
// CHECK: %[[START:.*]] = arith.select %{{.*}}, %{{c0_.*}}, %{{c6_.*}} :
// CHECK-NEXT: %[[WINDOW:.*]] = simulation.ref.dyn_extract %[[ELEMENT]] from %[[START]]
// CHECK: %[[NEW:.*]] = simulation.bits.dyn_insert
// CHECK-NEXT: simulation.ref.store %[[NEW]] to %[[WINDOW]]
// CHECK-NOT: simulation.ref.store
// CHECK: {{^    [}]$}}

!t0 = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!t1 = !talos.integral<32, true, false, 31 : 0, int>
!t2 = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!t3 = !talos.ranged_packed_array<7 : 6 x !talos.integral<1, false, false, 0 : 0, bit>>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.port @s5.i <{direction = 0 : i32, hierarchical_name = "top.i", name = "i", node_id = 5 : i64, semantic_type = !t1}> {}
        talos.sv.symbol.net @s6.i <{hierarchical_name = "top.i", is_implicit = false, name = "i", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !t1}> attributes {inferred_input_net} {}
        talos.sv.symbol.variable @s7.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 7 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !t2>}> {}
        talos.sv.symbol.subroutine @s8.t <{default_lifetime = 1 : i32, hierarchical_name = "top.t", name = "t", node_id = 8 : i64, semantic_type = !talos.subroutine<(!t0) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !t0}> {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.t.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.t::@s9.o, semantic_type = !t0}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "2'b11", node_id = 12 : i64, semantic_type = !t0}> {}
            }
          }
          talos.sv.symbol.formal_argument @s9.o <{direction = 1 : i32, hierarchical_name = "top.t.o", lifetime = 1 : i32, name = "o", node_id = 13 : i64, semantic_type = !t0}> {}
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 14 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "t", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 16 : i64, referenced_path = "top.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !t3}> {
                talos.sv.expression.range_select <{node_id = 18 : i64, selection_kind = 2 : i32, semantic_type = !t3}> {
                  talos.sv.expression.element_select <{node_id = 19 : i64, semantic_type = !t2}> {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.v, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !t2>}> {}
                    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 21 : i64, semantic_type = !t1}> {}
                  }
                  talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.i, semantic_type = !t1}> {}
                  talos.sv.expression.integer_literal <{constant_value = "2", node_id = 23 : i64, semantic_type = !t1}> {}
                }
                talos.sv.expression.empty_argument <{node_id = 24 : i64, semantic_type = !t0}> {}
              }
            }
          }
        }
      }
    }
  }
}
