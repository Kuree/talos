// RUN: talos-opt %s --test-talos-source-purity -o /dev/null 2>&1 | FileCheck %s

// A read uses only the parts it selects. An implicit return reads every
// data bit at exit (13.4.1, 13.4.2).
!i = !talos.integral<32, true, false, 31 : 0, int>
!b = !talos.integral<1, false, false, 0 : 0, bit>
!l = !talos.integral<1, false, true, 0 : 0, logic>
!p = !talos.ranged_packed_array<0 : 1 x !b>
!wide = !talos.ranged_packed_array<128 : 0 x !l>
!a = !talos.ranged_unpacked_array<1 : 0 x !wide>
module {
  // CHECK: both: pure
  talos.sv.symbol.subroutine @both <{name = "both", default_lifetime = 1 : i32, node_id = 1 : i64, subroutine_kind = 0 : i32, return_variable_symbol = @r, return_variable_path = "r"}> {
    talos.sv.statement.list <{node_id = 2 : i64}> {
      talos.sv.statement.expression_statement <{node_id = 3 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 4 : i64, semantic_type = !b}> {
          talos.sv.expression.element_select <{node_id = 5 : i64, semantic_type = !b}> {
            talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "r", referenced_symbol = @r, semantic_type = !p}> {}
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 7 : i64, semantic_type = !i}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "0", node_id = 8 : i64, semantic_type = !b}> {}
        }
      }
      talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !b}> {
          talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !b}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "r", referenced_symbol = @r, semantic_type = !p}> {}
            talos.sv.expression.integer_literal <{constant_value = "0", node_id = 13 : i64, semantic_type = !i}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "1", node_id = 14 : i64, semantic_type = !b}> {}
        }
      }
    }
    talos.sv.symbol.variable @r <{is_compiler_generated, lifetime = 1 : i32, name = "both", node_id = 15 : i64, semantic_type = !p}> {}
  }

  // Only one element is needed. The read is in a symbol initializer.
  // CHECK: init: pure
  talos.sv.symbol.subroutine @init <{name = "init", node_id = 16 : i64, subroutine_kind = 0 : i32}> {
    talos.sv.statement.list <{node_id = 17 : i64}> {
      talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !wide}> {
          talos.sv.expression.element_select <{node_id = 20 : i64, semantic_type = !wide}> {
            talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !a}> {}
            talos.sv.expression.integer_literal <{constant_value = "0", node_id = 22 : i64, semantic_type = !i}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "0", node_id = 23 : i64, semantic_type = !wide}> {}
        }
      }
      talos.sv.statement.variable_declaration <{node_id = 24 : i64, referenced_path = "t", referenced_symbol = @t}> {}
      talos.sv.statement.return <{node_id = 25 : i64}> {
        talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "t", referenced_symbol = @t, semantic_type = !wide}> {}
      }
    }
    talos.sv.symbol.variable @a <{lifetime = 1 : i32, name = "a", node_id = 27 : i64, semantic_type = !a}> {}
    talos.sv.symbol.variable @t <{name = "t", node_id = 28 : i64, semantic_type = !wide}> {
      talos.sv.expression.element_select <{node_id = 29 : i64, semantic_type = !wide}> {
        talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !a}> {}
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 31 : i64, semantic_type = !i}> {}
      }
    }
  }

  // One bit is still old.
  // CHECK: hole: impure
  talos.sv.symbol.subroutine @hole <{name = "hole", node_id = 32 : i64, subroutine_kind = 0 : i32, return_variable_symbol = @h, return_variable_path = "h"}> {
    talos.sv.statement.expression_statement <{node_id = 33 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 34 : i64, semantic_type = !b}> {
        talos.sv.expression.element_select <{node_id = 35 : i64, semantic_type = !b}> {
          talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "h", referenced_symbol = @h, semantic_type = !p}> {}
          talos.sv.expression.integer_literal <{constant_value = "1", node_id = 37 : i64, semantic_type = !i}> {}
        }
        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 38 : i64, semantic_type = !b}> {}
      }
    }
    talos.sv.symbol.variable @h <{lifetime = 1 : i32, name = "h", node_id = 39 : i64, semantic_type = !p}> {}
  }
}
