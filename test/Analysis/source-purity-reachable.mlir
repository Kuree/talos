// RUN: talos-opt %s --test-talos-source-purity -o /dev/null 2>&1 | FileCheck %s

// The fixed array has at least one element. The other branch cannot
// read an old result (12.7.3, 13.4.1).
// CHECK: choose: pure

!i = !talos.integral<32, true, false, 31 : 0, int>
!a = !talos.ranged_unpacked_array<1 : 0 x !i>
module {
  talos.sv.symbol.subroutine @choose <{name = "choose", node_id = 1 : i64, subroutine_kind = 0 : i32, return_variable_symbol = @r, return_variable_path = "r"}> {
    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 2 : i64}> {
      talos.sv.expression.integer_literal <{constant_value = "1", node_id = 3 : i64, semantic_type = !i}> {}
      talos.sv.statement.foreach_loop <{loop_dimensions = [{has_iterator = true, has_static_range = true, iterator_path = "i", iterator_symbol = @i, iterator_type = !i, left = 1 : i64, right = 0 : i64}], node_id = 4 : i64}> {
        talos.sv.expression.named_value <{node_id = 5 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !a}> {}
        talos.sv.statement.expression_statement <{node_id = 6 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 7 : i64, semantic_type = !i}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "r", referenced_symbol = @r, semantic_type = !i}> {}
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 9 : i64, semantic_type = !i}> {}
          }
        }
      }
      talos.sv.statement.return <{node_id = 10 : i64}> {
        talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "r", referenced_symbol = @r, semantic_type = !i}> {}
      }
    }
    talos.sv.symbol.variable @a <{name = "a", node_id = 12 : i64, semantic_type = !a}> {}
    talos.sv.symbol.variable @r <{lifetime = 1 : i32, name = "r", node_id = 13 : i64, semantic_type = !i}> {}
  }
}
