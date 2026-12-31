// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Both state domains compare and save all words of the group together
// (21.2.3). Repeated arguments keep the declarations small.
!two = !talos.integral<64, true, false, 63 : 0, longint>
!four = !talos.integral<64, false, true, 63 : 0, logic>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 4 : i64, semantic_type = !two}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 5 : i64, semantic_type = !four}> {}
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.call <{argument_count = 17 : i64, callee_name = "$monitor", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 8 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @root::@top::@body}> {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@x, semantic_type = !two}> {}
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@x, semantic_type = !two}> {}
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@x, semantic_type = !two}> {}
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@x, semantic_type = !two}> {}
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@x, semantic_type = !two}> {}
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@x, semantic_type = !two}> {}
              talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@x, semantic_type = !two}> {}
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@x, semantic_type = !two}> {}
              talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@x, semantic_type = !two}> {}
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !four}> {}
              talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !four}> {}
              talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !four}> {}
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !four}> {}
              talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !four}> {}
              talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !four}> {}
              talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !four}> {}
              talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !four}> {}
            }
          }
        }
      }
    }
  }
}

// CHECK: %[[A:.*]] = simulation.aggregate.splat {{.*}} -> !simulation.unpacked_array<0 : 8 x i64>
// CHECK: %[[B:.*]] = simulation.aggregate.splat {{.*}} -> !simulation.unpacked_array<0 : 7 x !simulation.logic<64>>
// CHECK: simulation.array.compare case_eq %[[A]],
// CHECK: simulation.array.compare case_eq %[[B]],
// CHECK: simulation.display
// CHECK-NEXT: cf.br ^{{.*}}(%[[A]], %[[B]] :
