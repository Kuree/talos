// RUN: talos-opt %s --lower-talos-to-sim='vpi=read' | FileCheck %s

// A specified higher-order index removes that dimension before readmem's
// start/finish and row-major rules are applied.

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.memory <{hierarchical_name = "top.memory", lifetime = 1 : i32, name = "memory", node_id = 5 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.ranged_unpacked_array<0 : 4 x !talos.ranged_unpacked_array<5 : 8 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>>}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$readmemh", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 8 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "partial.mem", node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<87 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 4 x !talos.ranged_unpacked_array<5 : 8 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> attributes {is_signed = false} {
                talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 4 x !talos.ranged_unpacked_array<5 : 8 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.memory", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.memory, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.ranged_unpacked_array<0 : 4 x !talos.ranged_unpacked_array<5 : 8 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.expression.empty_argument <{node_id = 14 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 4 x !talos.ranged_unpacked_array<5 : 8 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>>}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: %[[SELECTED:.*]] = simulation.ref.subelement
// CHECK-SAME: -> !simulation.ref<!simulation.unpacked_array<0 : 4 x
// CHECK: %[[DATA:.*]], %[[KIND:.*]], %[[ADDRESS:.*]] = simulation.file.readmem_token
// CHECK: %[[ROW:.*]] = simulation.ref.array_element %[[SELECTED]][{{.*}}]
// CHECK: %[[COLUMN:.*]] = simulation.ref.array_element %[[ROW]][{{.*}}]
// CHECK: simulation.ref.store {{.*}} to %[[COLUMN]]
