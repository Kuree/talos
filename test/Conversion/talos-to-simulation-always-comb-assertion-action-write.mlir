// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// always_comb begin x = g; assert (x) else g = 1; end
// always_comb begin y = g; assert #0 (y) else f(); end   // f writes g
//
// What an action block reads is not in the list, but what it writes is written
// in the block (IEEE 1800-2023 9.2.2.2.1). So neither block waits for g.

// CHECK-COUNT-2: entry_kind = 4 : i32
// CHECK-NOT: simulation.suspend

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @top <{name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @g <{hierarchical_name = "top.g", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @x <{hierarchical_name = "top.x", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.subroutine @f <{name = "f", node_id = 7 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 10 : i64, semantic_type = !int}> {}
          }
        }
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.x", referenced_symbol = @r::@t::@top::@x, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
          }
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = true, has_pass_action = false, is_deferred = false, is_final = false, node_id = 15 : i64}> {
            talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.x", referenced_symbol = @r::@t::@top::@x, semantic_type = !bit}> {}
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 19 : i64, semantic_type = !int}> {}
            }
          }
        }
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.y", referenced_symbol = @r::@t::@top::@y, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.g", referenced_symbol = @r::@t::@top::@g, semantic_type = !bit}> {}
          }
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = true, has_pass_action = false, is_deferred = true, is_final = false, node_id = 24 : i64}> {
            talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.y", referenced_symbol = @r::@t::@top::@y, semantic_type = !bit}> {}
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 26 : i64, referenced_symbol = @r::@t::@top::@f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {}
          }
        }
      }
    }
  }
}
