// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// always_comb void'($cast(g, 1));
// always_comb void'($random(g));
//
// $cast writes its first argument, and $random its seed (IEEE 1800-2023 8.16,
// 20.14.1). Neither block waits for the variable that it writes (9.2.2.2.1).

// CHECK-COUNT-2: entry_kind = 4 : i32
// CHECK-NOT: simulation.suspend

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @top <{name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @g <{hierarchical_name = "top.g", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 5 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$cast", constraint_restrictions = [], dynamic_cast_kind = 0 : i32, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 6 : i64, semantic_type = !int, subroutine_kind = 1 : i32}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 7 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !int}> {}
              talos.sv.expression.empty_argument <{node_id = 9 : i64, semantic_type = !int}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 10 : i64, semantic_type = !int}> {}
          }
        }
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$random", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !int}> {}
          }
        }
      }
    }
  }
}
