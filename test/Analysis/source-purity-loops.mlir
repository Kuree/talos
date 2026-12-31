// RUN: talos-opt %s --test-talos-source-purity -o /dev/null 2>&1 | FileCheck %s

!i = !talos.integral<32, true, false, 31 : 0, int>
!b = !talos.integral<1, false, false, 0 : 0, bit>
module {
  // CHECK: once: pure
  talos.sv.symbol.subroutine @once <{name = "once", node_id = 1 : i64, subroutine_kind = 0 : i32, return_variable_symbol = @x, return_variable_path = "x"}> {
    talos.sv.statement.repeat_loop <{node_id = 2 : i64}> {
      talos.sv.expression.integer_literal <{constant_value = "1", node_id = 3 : i64, semantic_type = !i}> {}
      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 4 : i64}> {
        talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 5 : i64, semantic_type = !b}> {}
        talos.sv.statement.expression_statement <{node_id = 6 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 7 : i64, semantic_type = !i}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "x", referenced_symbol = @x, semantic_type = !i}> {}
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 9 : i64, semantic_type = !i}> {}
          }
        }
      }
    }
    talos.sv.symbol.variable @x <{lifetime = 1 : i32, name = "x", node_id = 10 : i64, semantic_type = !i}> {}
  }

  // CHECK: counted: pure
  talos.sv.symbol.subroutine @counted <{name = "counted", node_id = 11 : i64, subroutine_kind = 0 : i32, return_variable_symbol = @y, return_variable_path = "y"}> {
    talos.sv.statement.block <{block_symbol = @scope, is_implicit_loop_scope, node_id = 12 : i64}> {
      talos.sv.statement.list <{node_id = 13 : i64}> {
        talos.sv.statement.variable_declaration <{node_id = 14 : i64, referenced_symbol = @k, referenced_path = "k"}> {}
        talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 15 : i64, step_count = 1 : i64}> {
          talos.sv.expression.binary_op <{node_id = 16 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
            talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "k", referenced_symbol = @k, semantic_type = !i}> {}
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 18 : i64, semantic_type = !i}> {}
          }
          talos.sv.expression.unary_op <{node_id = 19 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "k", referenced_symbol = @k, semantic_type = !i}> {}
          }
          talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !i}> {
              talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !i}> {}
              talos.sv.expression.integer_literal <{constant_value = "7", node_id = 24 : i64, semantic_type = !i}> {}
            }
          }
        }
      }
    }
    talos.sv.symbol.variable @y <{lifetime = 1 : i32, name = "y", node_id = 25 : i64, semantic_type = !i}> {}
    talos.sv.symbol.statement_block @scope <{block_kind = 0 : i32, node_id = 36 : i64}> {}
    talos.sv.symbol.variable @k <{name = "k", node_id = 26 : i64, semantic_type = !i}> {
      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 27 : i64, semantic_type = !i}> {}
    }
  }

  // Negative repeat counts execute no iterations (12.7.2).
  // CHECK: skipped: impure
  talos.sv.symbol.subroutine @skipped <{name = "skipped", node_id = 28 : i64, subroutine_kind = 0 : i32, return_variable_symbol = @z, return_variable_path = "z"}> {
    talos.sv.statement.repeat_loop <{node_id = 29 : i64}> {
      talos.sv.expression.integer_literal <{constant_value = "-1", node_id = 30 : i64, semantic_type = !i}> {}
      talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !i}> {
          talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "z", referenced_symbol = @z, semantic_type = !i}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 34 : i64, semantic_type = !i}> {}
        }
      }
    }
    talos.sv.symbol.variable @z <{lifetime = 1 : i32, name = "z", node_id = 35 : i64, semantic_type = !i}> {}
  }
}
