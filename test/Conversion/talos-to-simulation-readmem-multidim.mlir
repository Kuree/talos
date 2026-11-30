// RUN: talos-opt %s --lower-talos-to-sim='vpi=read' | FileCheck %s

// IEEE 1800-2017 21.4.3: lower unpacked dimensions always advance from
// their numerical low bound to high bound, while start/finish and @ records
// address only the highest remaining dimension.

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.memory <{hierarchical_name = "top.memory", lifetime = 1 : i32, name = "memory", node_id = 5 : i64, semantic_type = !talos.ranged_unpacked_array<2 : 0 x !talos.ranged_unpacked_array<8 : 5 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$readmemh", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 8 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "multi.mem", node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.ranged_unpacked_array<2 : 0 x !talos.ranged_unpacked_array<8 : 5 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.memory", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.memory, semantic_type = !talos.ranged_unpacked_array<2 : 0 x !talos.ranged_unpacked_array<8 : 5 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.empty_argument <{node_id = 12 : i64, semantic_type = !talos.ranged_unpacked_array<2 : 0 x !talos.ranged_unpacked_array<8 : 5 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: ^{{bb[0-9]+}}(%[[TOP:.*]]: i64, {{.*}}, %[[COUNT:.*]]: i64, %[[SUBWORD:.*]]: i64, {{.*}}: i1):
// CHECK: %[[DATA:.*]], %[[KIND:.*]], %[[FILE_ADDRESS:.*]] = simulation.file.readmem_token {{.*}} <{radix = #simulation.radix<hex>}>
// CHECK: cf.cond_br {{.*}}, ^{{bb[0-9]+}}(%[[FILE_ADDRESS]], {{.*}}, %[[COUNT]], {{.*}} : i64, i1, i64, i64, i1),
// CHECK: %[[OUTER_REF:.*]] = simulation.ref.array_element {{.*}}[%[[TOP]]]
// CHECK: %[[INNER_ORDINAL:.*]] = arith.remui %[[SUBWORD]],
// CHECK: %[[INNER_INDEX:.*]] = arith.addi %[[INNER_ORDINAL]], {{.*}} : i64
// CHECK: %[[INNER_REF:.*]] = simulation.ref.array_element %[[OUTER_REF]][%[[INNER_INDEX]]]
// CHECK: simulation.ref.store {{.*}} to %[[INNER_REF]]
// CHECK: %[[NEXT_SUBWORD:.*]] = arith.addi %[[SUBWORD]],
// CHECK: %[[ROW_COMPLETE:.*]] = arith.cmpi eq, %[[NEXT_SUBWORD]],
// CHECK: arith.select %[[ROW_COMPLETE]], {{.*}}, %[[TOP]] : i64
// CHECK: arith.select %[[ROW_COMPLETE]], {{.*}}, %[[NEXT_SUBWORD]] : i64
