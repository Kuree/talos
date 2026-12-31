// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// Two procedural drivers and one wider deassign. Preparation records
// both owner slots for the deassign, one for each driver (10.6.1).
!i = !talos.integral<32, true, false, 31 : 0, int>
!a = !talos.ranged_unpacked_array<0 : 1 x !i>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @u <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !a}> {}
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 5 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.procedural_assign <{is_force = false, node_id = 6 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 7 : i64, semantic_type = !i}> {
              talos.sv.expression.element_select <{node_id = 8 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.a", referenced_symbol = @root::@u::@b::@a, semantic_type = !a}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 10 : i64, semantic_type = !i}> {}
              }
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$stime", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 11 : i64, semantic_type = !i, subroutine_kind = 0 : i32}> {}
            }
          }
          talos.sv.statement.procedural_assign <{is_force = false, node_id = 12 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 13 : i64, semantic_type = !i}> {
              talos.sv.expression.element_select <{node_id = 14 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.a", referenced_symbol = @root::@u::@b::@a, semantic_type = !a}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !i}> {}
              }
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$stime", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 17 : i64, semantic_type = !i, subroutine_kind = 0 : i32}> {}
            }
          }
          talos.sv.statement.procedural_deassign <{is_release = false, node_id = 18 : i64}> {
            talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.a", referenced_symbol = @root::@u::@b::@a, semantic_type = !a}> {}
          }
          talos.sv.statement.procedural_deassign <{is_release = true, node_id = 20 : i64}> {
            talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.a", referenced_symbol = @root::@u::@b::@a, semantic_type = !a}> {}
          }
        }
      }
    }
  }
}
// CHECK: simulation.storage.decl [[X:[0-9]+]] {{.*}} debug "__talos_release_owner"
// CHECK: simulation.storage.decl [[Y:[0-9]+]] {{.*}} debug "__talos_release_owner"
// CHECK: simulation.release_owner_storage = [[X]]
// CHECK: simulation.release_owner_storage = [[Y]]
// CHECK: simulation.released_parts = array<i64: 0, 32, 0, [[X]], 1, 32, 32, 0, [[Y]], 1>
