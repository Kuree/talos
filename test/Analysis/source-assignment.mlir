// RUN: talos-opt %s --test-talos-source-assignment -o /dev/null 2>&1 | FileCheck %s

// Outputs that can keep an earlier call's value in a static function, and
// inputs that a nested call can overwrite before a read (IEEE 1800-2023 6.21,
// 13.4.2). Argument s is an input; all others are outputs.

!i = !talos.integral<32, true, false, 31 : 0, int>

module {
// if/else (a, b), if(1) (c), case with/without default (d, e),
// condition assignment (f), short-circuit rhs (g).
// CHECK: {{^}}ctrl: a e g{{$}}
talos.sv.symbol.subroutine @ctrl <{name = "ctrl", node_id = 0 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 0 : i64}> {
    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
      talos.sv.statement.list <{node_id = 0 : i64}> {
        talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
            talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !i}> {}
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
          }
        }
        talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
            talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "b", referenced_symbol = @b, semantic_type = !i}> {}
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
          }
        }
      }
      talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "b", referenced_symbol = @b, semantic_type = !i}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
        }
      }
    }
    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
      talos.sv.expression.integer_literal <{constant_value = "1", node_id = 0 : i64, semantic_type = !i}> {}
      talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "c", referenced_symbol = @c, semantic_type = !i}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
        }
      }
    }
    talos.sv.statement.case <{check_kind = 0 : i32, condition_kind = 0 : i32, has_default = true, item_count = 1 : i64, item_label_counts = array<i64: 1>, node_id = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 0 : i64, semantic_type = !i}> {}
      talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "d", referenced_symbol = @d, semantic_type = !i}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
        }
      }
      talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "d", referenced_symbol = @d, semantic_type = !i}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
        }
      }
    }
    talos.sv.statement.case <{check_kind = 0 : i32, condition_kind = 0 : i32, has_default = false, item_count = 1 : i64, item_label_counts = array<i64: 1>, node_id = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 0 : i64, semantic_type = !i}> {}
      talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "e", referenced_symbol = @e, semantic_type = !i}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
        }
      }
    }
    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "f", referenced_symbol = @f, semantic_type = !i}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
      }
      talos.sv.statement.list <{node_id = 0 : i64}> {}
    }
    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
      talos.sv.expression.binary_op <{node_id = 0 : i64, operator_kind = 19 : i32, semantic_type = !i}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "g", referenced_symbol = @g, semantic_type = !i}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
        }
      }
      talos.sv.statement.list <{node_id = 0 : i64}> {}
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @a <{direction = 1 : i32, name = "a", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @b <{direction = 1 : i32, name = "b", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @c <{direction = 1 : i32, name = "c", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @d <{direction = 1 : i32, name = "d", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @e <{direction = 1 : i32, name = "e", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @f <{direction = 1 : i32, name = "f", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @g <{direction = 1 : i32, name = "g", node_id = 0 : i64}> {}
}

// s = r; r = 7; a = 7; if (s) return; b = 7;
// CHECK: {{^}}ret_read: r b{{$}}
talos.sv.symbol.subroutine @ret_read <{name = "ret_read", node_id = 0 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 0 : i64}> {
    talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "r", referenced_symbol = @r, semantic_type = !i}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "r", referenced_symbol = @r, semantic_type = !i}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !i}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
      }
    }
    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
      talos.sv.statement.return <{node_id = 0 : i64}> {}
    }
    talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "b", referenced_symbol = @b, semantic_type = !i}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @r <{direction = 1 : i32, name = "r", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @a <{direction = 1 : i32, name = "a", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @b <{direction = 1 : i32, name = "b", node_id = 0 : i64}> {}
}

// while (s) a=7; do { b=7; if (s) continue; c=7; } while (s); forever { d=7; if (s) break; e=7; }
// CHECK: {{^}}loops: a c e{{$}}
talos.sv.symbol.subroutine @loops <{name = "loops", node_id = 0 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 0 : i64}> {
    talos.sv.statement.while_loop <{node_id = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
      talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !i}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
        }
      }
    }
    talos.sv.statement.do_while_loop <{node_id = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
      talos.sv.statement.list <{node_id = 0 : i64}> {
        talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
            talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "b", referenced_symbol = @b, semantic_type = !i}> {}
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
          }
        }
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
          talos.sv.statement.continue <{node_id = 0 : i64}> {}
        }
        talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
            talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "c", referenced_symbol = @c, semantic_type = !i}> {}
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
          }
        }
      }
    }
    talos.sv.statement.forever_loop <{node_id = 0 : i64}> {
      talos.sv.statement.list <{node_id = 0 : i64}> {
        talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
            talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "d", referenced_symbol = @d, semantic_type = !i}> {}
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
          }
        }
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
          talos.sv.statement.break <{node_id = 0 : i64}> {}
        }
        talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
            talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "e", referenced_symbol = @e, semantic_type = !i}> {}
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
          }
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @a <{direction = 1 : i32, name = "a", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @b <{direction = 1 : i32, name = "b", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @c <{direction = 1 : i32, name = "c", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @d <{direction = 1 : i32, name = "d", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @e <{direction = 1 : i32, name = "e", node_id = 0 : i64}> {}
}

// begin : b if (s) disable b; a = 7; end b = 7; if (s) disable; c = 7;
// CHECK: {{^}}disable: a c{{$}}
talos.sv.symbol.subroutine @disable <{name = "disable", node_id = 0 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 0 : i64}> {
    talos.sv.statement.block <{block_path = "b", node_id = 0 : i64}> {
      talos.sv.statement.list <{node_id = 0 : i64}> {
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
          talos.sv.statement.disable <{node_id = 0 : i64, target_path = "b"}> {}
        }
        talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
            talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !i}> {}
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
          }
        }
      }
    }
    talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "b", referenced_symbol = @b, semantic_type = !i}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
      }
    }
    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
      talos.sv.statement.disable <{node_id = 0 : i64}> {}
    }
    talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "c", referenced_symbol = @c, semantic_type = !i}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @a <{direction = 1 : i32, name = "a", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @b <{direction = 1 : i32, name = "b", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @c <{direction = 1 : i32, name = "c", node_id = 0 : i64}> {}
}

// a = 7; b = f(); c = s;
// CHECK: {{^}}calls: s a{{$}}
talos.sv.symbol.subroutine @calls <{name = "calls", node_id = 0 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 0 : i64}> {
    talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !i}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "b", referenced_symbol = @b, semantic_type = !i}> {}
        talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 0 : i64, semantic_type = !i, subroutine_kind = 0 : i32}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "c", referenced_symbol = @c, semantic_type = !i}> {}
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, name = "s", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @a <{direction = 1 : i32, name = "a", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @b <{direction = 1 : i32, name = "b", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @c <{direction = 1 : i32, name = "c", node_id = 0 : i64}> {}
}

// forever { y = s; if (y) break; y = f(); }
// CHECK: {{^}}loop_call: s{{$}}
talos.sv.symbol.subroutine @loop_call <{name = "loop_call", node_id = 0 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.forever_loop <{node_id = 0 : i64}> {
    talos.sv.statement.list <{node_id = 0 : i64}> {
      talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !i}> {}
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
        }
      }
      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
        talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !i}> {}
        talos.sv.statement.break <{node_id = 0 : i64}> {}
      }
      talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !i}> {}
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 0 : i64, semantic_type = !i, subroutine_kind = 0 : i32}> {}
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, name = "s", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, name = "y", node_id = 0 : i64}> {}
}

// Element writes in loops: plain (a), if/else (b), one-sided if (c),
// break after/before write (d, e), nested plain (g), nested with break (h).
// CHECK: {{^}}elements: c d e h{{$}}
talos.sv.symbol.subroutine @elements <{name = "elements", node_id = 0 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 0 : i64}> {
    talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 0 : i64, step_count = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
      talos.sv.statement.list <{node_id = 0 : i64}> {
        talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
            talos.sv.expression.element_select <{node_id = 0 : i64, semantic_type = !i}> {
              talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "a", referenced_symbol = @a, semantic_type = !i}> {}
              talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
          }
        }
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 0 : i64}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
          talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
              talos.sv.expression.element_select <{node_id = 0 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "b", referenced_symbol = @b, semantic_type = !i}> {}
                talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
            }
          }
          talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
              talos.sv.expression.element_select <{node_id = 0 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "b", referenced_symbol = @b, semantic_type = !i}> {}
                talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
            }
          }
        }
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
          talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
              talos.sv.expression.element_select <{node_id = 0 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "c", referenced_symbol = @c, semantic_type = !i}> {}
                talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
            }
          }
        }
      }
    }
    talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 0 : i64, step_count = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
      talos.sv.statement.list <{node_id = 0 : i64}> {
        talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
            talos.sv.expression.element_select <{node_id = 0 : i64, semantic_type = !i}> {
              talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "d", referenced_symbol = @d, semantic_type = !i}> {}
              talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
          }
        }
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
          talos.sv.statement.break <{node_id = 0 : i64}> {}
        }
        talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
            talos.sv.expression.element_select <{node_id = 0 : i64, semantic_type = !i}> {
              talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "e", referenced_symbol = @e, semantic_type = !i}> {}
              talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
          }
        }
      }
    }
    talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 0 : i64, step_count = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
      talos.sv.statement.list <{node_id = 0 : i64}> {
        talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 0 : i64, step_count = 0 : i64}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
          talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
              talos.sv.expression.element_select <{node_id = 0 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "g", referenced_symbol = @g, semantic_type = !i}> {}
                talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
            }
          }
        }
        talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 0 : i64, step_count = 0 : i64}> {
          talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
          talos.sv.statement.list <{node_id = 0 : i64}> {
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 0 : i64}> {
              talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
              talos.sv.statement.break <{node_id = 0 : i64}> {}
            }
            talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
                talos.sv.expression.element_select <{node_id = 0 : i64, semantic_type = !i}> {
                  talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "h", referenced_symbol = @h, semantic_type = !i}> {}
                  talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
              }
            }
          }
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @a <{direction = 1 : i32, name = "a", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @b <{direction = 1 : i32, name = "b", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @c <{direction = 1 : i32, name = "c", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @d <{direction = 1 : i32, name = "d", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @e <{direction = 1 : i32, name = "e", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @g <{direction = 1 : i32, name = "g", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @h <{direction = 1 : i32, name = "h", node_id = 0 : i64}> {}
}

// for (; s;) { y[s] = 7; f(); }
// CHECK: {{^}}elements_call: s y{{$}}
talos.sv.symbol.subroutine @elements_call <{name = "elements_call", node_id = 0 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 0 : i64, step_count = 0 : i64}> {
    talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
    talos.sv.statement.list <{node_id = 0 : i64}> {
      talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 0 : i64, semantic_type = !i}> {
          talos.sv.expression.element_select <{node_id = 0 : i64, semantic_type = !i}> {
            talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !i}> {}
            talos.sv.expression.named_value <{node_id = 0 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !i}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 0 : i64, semantic_type = !i}> {}
        }
      }
      talos.sv.statement.expression_statement <{node_id = 0 : i64}> {
        talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 0 : i64, semantic_type = !i, subroutine_kind = 0 : i32}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, name = "s", node_id = 0 : i64}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, name = "y", node_id = 0 : i64}> {}
}
}
