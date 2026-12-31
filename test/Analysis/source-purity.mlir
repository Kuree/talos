// RUN: talos-opt %s --test-talos-source-purity -o /dev/null 2>&1 | FileCheck %s

// Purity and external read summaries of `talos.sv` functions (IEEE 1800-2023
// 7.12.3, 10.6.2, 11.4.14.2, 13.4.2, 16.5.1, 16.9.3).

!int = !talos.integral<32, true, false, 31 : 0, int>
!arr2 = !talos.ranged_unpacked_array<0 : 1 x !talos.integral<32, true, false, 31 : 0, int>>

module {
  talos.sv.symbol.variable @bias <{hierarchical_name = "top.bias", lifetime = 1 : i32, name = "bias", node_id = 1 : i64, semantic_type = !int}> {}

  // Streaming concatenation on argument only.
  // CHECK: {{^}}stream_id: pure{{$}}
  talos.sv.symbol.subroutine @stream_id <{hierarchical_name = "top.stream_id", name = "stream_id", node_id = 10 : i64, subroutine_kind = 0 : i32}> {
    talos.sv.statement.return <{node_id = 11 : i64}> {
      talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !int}> {
        talos.sv.expression.streaming <{bitstream_width = 32 : i64, is_fixed_size = true, node_id = 13 : i64, semantic_type = !talos.void, slice_size = 0 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 0>}> {
          talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.stream_id.x", referenced_symbol = @x, semantic_type = !int}> {}
        }
      }
    }
    talos.sv.symbol.formal_argument @x <{direction = 0 : i32, hierarchical_name = "top.stream_id.x", name = "x", node_id = 15 : i64, semantic_type = !int}> {}
  }

  // Array reduction on local fixed-size array.
  // CHECK: {{^}}reduce_sum: pure{{$}}
  talos.sv.symbol.subroutine @reduce_sum <{hierarchical_name = "top.reduce_sum", name = "reduce_sum", node_id = 20 : i64, subroutine_kind = 0 : i32}> {
    talos.sv.statement.list <{node_id = 21 : i64}> {
      talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !int}> {
          talos.sv.expression.element_select <{node_id = 24 : i64, semantic_type = !int}> {
            talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.reduce_sum.a", referenced_symbol = @a, semantic_type = !arr2}> {}
            talos.sv.expression.integer_literal <{constant_value = "0", node_id = 26 : i64, semantic_type = !int}> {}
          }
          talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.reduce_sum.x", referenced_symbol = @x2, semantic_type = !int}> {}
        }
      }
      talos.sv.statement.return <{node_id = 28 : i64}> {
        talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 29 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
          talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.reduce_sum.a", referenced_symbol = @a, semantic_type = !arr2}> {}
        }
      }
    }
    talos.sv.symbol.formal_argument @x2 <{direction = 0 : i32, hierarchical_name = "top.reduce_sum.x", name = "x", node_id = 31 : i64, semantic_type = !int}> {}
    talos.sv.symbol.variable @a <{hierarchical_name = "top.reduce_sum.a", name = "a", node_id = 32 : i64, semantic_type = !arr2}> {}
  }

  // Read-only function reading module variable.
  // CHECK: {{^}}reads_bias: reads bias{{$}}
  talos.sv.symbol.subroutine @reads_bias <{hierarchical_name = "top.reads_bias", name = "reads_bias", node_id = 40 : i64, subroutine_kind = 0 : i32}> {
    talos.sv.statement.return <{node_id = 41 : i64}> {
      talos.sv.expression.binary_op <{node_id = 42 : i64, operator_kind = 0 : i32, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.reads_bias.x", referenced_symbol = @x3, semantic_type = !int}> {}
        talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.bias", referenced_symbol = @bias, semantic_type = !int}> {}
      }
    }
    talos.sv.symbol.formal_argument @x3 <{direction = 0 : i32, hierarchical_name = "top.reads_bias.x", name = "x", node_id = 45 : i64, semantic_type = !int}> {}
  }

  // Transitive read through another function.
  // CHECK: {{^}}calls_reads_bias: reads bias{{$}}
  talos.sv.symbol.subroutine @calls_reads_bias <{hierarchical_name = "top.calls_reads_bias", name = "calls_reads_bias", node_id = 50 : i64, subroutine_kind = 0 : i32}> {
    talos.sv.statement.return <{node_id = 51 : i64}> {
      talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "reads_bias", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 52 : i64, referenced_symbol = @reads_bias, semantic_type = !int, subroutine_kind = 0 : i32}> {
        talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.calls_reads_bias.x", referenced_symbol = @x4, semantic_type = !int}> {}
      }
    }
    talos.sv.symbol.formal_argument @x4 <{direction = 0 : i32, hierarchical_name = "top.calls_reads_bias.x", name = "x", node_id = 54 : i64, semantic_type = !int}> {}
  }

  // Writing a module variable is impure.
  // CHECK: {{^}}writes_bias: impure{{$}}
  talos.sv.symbol.subroutine @writes_bias <{hierarchical_name = "top.writes_bias", name = "writes_bias", node_id = 60 : i64, subroutine_kind = 0 : i32}> {
    talos.sv.statement.list <{node_id = 61 : i64}> {
      talos.sv.statement.expression_statement <{node_id = 62 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 63 : i64, semantic_type = !int}> {
          talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.bias", referenced_symbol = @bias, semantic_type = !int}> {}
          talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.writes_bias.x", referenced_symbol = @x5, semantic_type = !int}> {}
        }
      }
      talos.sv.statement.return <{node_id = 66 : i64}> {
        talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.bias", referenced_symbol = @bias, semantic_type = !int}> {}
      }
    }
    talos.sv.symbol.formal_argument @x5 <{direction = 0 : i32, hierarchical_name = "top.writes_bias.x", name = "x", node_id = 68 : i64, semantic_type = !int}> {}
  }

  // A const ref is an input. A writable ref aliases the caller (13.5.2).
  // CHECK: {{^}}by_ref: pure{{$}}
  talos.sv.symbol.subroutine @by_ref <{name = "by_ref", node_id = 81 : i64, subroutine_kind = 0 : i32}> {
    talos.sv.statement.return <{node_id = 82 : i64}> {
      talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "by_ref.r", referenced_symbol = @r, semantic_type = !int}> {}
    }
    talos.sv.symbol.formal_argument @r <{direction = 3 : i32, is_const, name = "r", node_id = 84 : i64, semantic_type = !int}> {}
  }

  // CHECK: {{^}}writable: impure{{$}}
  talos.sv.symbol.subroutine @writable <{name = "writable", node_id = 85 : i64, subroutine_kind = 0 : i32}> {
    talos.sv.statement.return <{node_id = 86 : i64}> {
      talos.sv.expression.named_value <{node_id = 87 : i64, referenced_path = "writable.r", referenced_symbol = @w, semantic_type = !int}> {}
    }
    talos.sv.symbol.formal_argument @w <{direction = 3 : i32, name = "r", node_id = 88 : i64, semantic_type = !int}> {}
  }

  // Recursion in an automatic initializer can replace the static input
  // before the return (13.4.2).
  // CHECK: {{^}}recur: impure{{$}}
  talos.sv.symbol.subroutine @recur <{default_lifetime = 1 : i32, name = "recur", node_id = 90 : i64, subroutine_kind = 0 : i32}> {
    talos.sv.statement.return <{node_id = 91 : i64}> {
      talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "recur.n", referenced_symbol = @n, semantic_type = !int}> {}
    }
    talos.sv.symbol.formal_argument @n <{direction = 0 : i32, name = "n", node_id = 93 : i64, semantic_type = !int}> {}
    talos.sv.symbol.variable @tmp <{lifetime = 0 : i32, name = "tmp", node_id = 94 : i64, semantic_type = !int}> {
      talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "recur", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 95 : i64, referenced_symbol = @recur, semantic_type = !int, subroutine_kind = 0 : i32}> {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 96 : i64, semantic_type = !int}> {}
      }
    }
  }
}
