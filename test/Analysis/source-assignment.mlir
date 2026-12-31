// RUN: talos-opt %s --test-talos-source-assignment -o /dev/null 2>&1 | FileCheck %s

// The outputs that can keep the value of an earlier call of a static function,
// and the inputs that a nested call can have changed when they are read (IEEE
// 1800-2023 6.21, 13.4.2). The argument s is an input and y an output.

!int = !talos.integral<32, true, false, 31 : 0, int>

module {
// if (s) y = 7;
// CHECK: {{^}}if_only: y{{$}}
talos.sv.symbol.subroutine @if_only <{default_lifetime = 1 : i32, hierarchical_name = "if_only", name = "if_only", node_id = 7 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 6 : i64}> {
    talos.sv.expression.named_value <{node_id = 1 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.expression_statement <{node_id = 5 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 3 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 4 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 2 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 8 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 9 : i64, semantic_type = !int}> {}
}

// if (s) y = 7; else y = 7;
// CHECK: {{^}}if_else:{{$}}
talos.sv.symbol.subroutine @if_else <{default_lifetime = 1 : i32, hierarchical_name = "if_else", name = "if_else", node_id = 20 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 19 : i64}> {
    talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 11 : i64, semantic_type = !int}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 15 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 21 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 22 : i64, semantic_type = !int}> {}
}

// if (1) y = 7;
// CHECK: {{^}}if_constant:{{$}}
talos.sv.symbol.subroutine @if_constant <{default_lifetime = 1 : i32, hierarchical_name = "if_constant", name = "if_constant", node_id = 29 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 28 : i64}> {
    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 23 : i64, semantic_type = !int}> {}
    talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 24 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 30 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 31 : i64, semantic_type = !int}> {}
}

// case (s) 0: y = 7; 1: y = 7; default: y = 7; endcase
// CHECK: {{^}}case_default:{{$}}
talos.sv.symbol.subroutine @case_default <{default_lifetime = 1 : i32, hierarchical_name = "case_default", name = "case_default", node_id = 48 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.case <{check_kind = 0 : i32, condition_kind = 0 : i32, has_default = true, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 44 : i64}> {
    talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 46 : i64, semantic_type = !int}> {}
    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 47 : i64, semantic_type = !int}> {}
    talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 32 : i64, semantic_type = !int}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 36 : i64, semantic_type = !int}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 43 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 40 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 49 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 50 : i64, semantic_type = !int}> {}
}

// case (s) 0: y = 7; 1: y = 7; endcase
// CHECK: {{^}}case_open: y{{$}}
talos.sv.symbol.subroutine @case_open <{default_lifetime = 1 : i32, hierarchical_name = "case_open", name = "case_open", node_id = 63 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.case <{check_kind = 0 : i32, condition_kind = 0 : i32, has_default = false, item_count = 2 : i64, item_label_counts = array<i64: 1, 1>, node_id = 59 : i64}> {
    talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 61 : i64, semantic_type = !int}> {}
    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 62 : i64, semantic_type = !int}> {}
    talos.sv.statement.expression_statement <{node_id = 54 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 52 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 51 : i64, semantic_type = !int}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 58 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 56 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 55 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 64 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 65 : i64, semantic_type = !int}> {}
}

// if (s) return; y = 7;
// CHECK: {{^}}early_return: y{{$}}
talos.sv.symbol.subroutine @early_return <{default_lifetime = 1 : i32, hierarchical_name = "early_return", name = "early_return", node_id = 74 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 73 : i64}> {
    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 68 : i64}> {
      talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
      talos.sv.statement.return <{node_id = 67 : i64}> {}
    }
    talos.sv.statement.expression_statement <{node_id = 72 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 70 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 71 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 69 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 75 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 76 : i64, semantic_type = !int}> {}
}

// y = 7; if (s) return; y = 7;
// CHECK: {{^}}late_return:{{$}}
talos.sv.symbol.subroutine @late_return <{default_lifetime = 1 : i32, hierarchical_name = "late_return", name = "late_return", node_id = 89 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 88 : i64}> {
    talos.sv.statement.expression_statement <{node_id = 80 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 78 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 77 : i64, semantic_type = !int}> {}
      }
    }
    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 83 : i64}> {
      talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
      talos.sv.statement.return <{node_id = 82 : i64}> {}
    }
    talos.sv.statement.expression_statement <{node_id = 87 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 85 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 84 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 90 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 91 : i64, semantic_type = !int}> {}
}

// s = y; y = 7;
// CHECK: {{^}}read_first: y{{$}}
talos.sv.symbol.subroutine @read_first <{default_lifetime = 1 : i32, hierarchical_name = "read_first", name = "read_first", node_id = 101 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 100 : i64}> {
    talos.sv.statement.expression_statement <{node_id = 95 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 93 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
        talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 99 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 97 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 98 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 96 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 102 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 103 : i64, semantic_type = !int}> {}
}

// while (s) y = 7;
// CHECK: {{^}}while_body: y{{$}}
talos.sv.symbol.subroutine @while_body <{default_lifetime = 1 : i32, hierarchical_name = "while_body", name = "while_body", node_id = 110 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.while_loop <{node_id = 109 : i64}> {
    talos.sv.expression.named_value <{node_id = 104 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.expression_statement <{node_id = 108 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 106 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 107 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 105 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 111 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 112 : i64, semantic_type = !int}> {}
}

// do y = 7; while (s);
// CHECK: {{^}}do_body:{{$}}
talos.sv.symbol.subroutine @do_body <{default_lifetime = 1 : i32, hierarchical_name = "do_body", name = "do_body", node_id = 119 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.do_while_loop <{node_id = 118 : i64}> {
    talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.expression_statement <{node_id = 117 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 115 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 116 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 114 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 120 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 121 : i64, semantic_type = !int}> {}
}

// do begin if (s) continue; y = 7; end while (s);
// CHECK: {{^}}do_continue: y{{$}}
talos.sv.symbol.subroutine @do_continue <{default_lifetime = 1 : i32, hierarchical_name = "do_continue", name = "do_continue", node_id = 132 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.do_while_loop <{node_id = 131 : i64}> {
    talos.sv.expression.named_value <{node_id = 122 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.list <{node_id = 130 : i64}> {
      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 125 : i64}> {
        talos.sv.expression.named_value <{node_id = 123 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
        talos.sv.statement.continue <{node_id = 124 : i64}> {}
      }
      talos.sv.statement.expression_statement <{node_id = 129 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 127 : i64, semantic_type = !int}> {
          talos.sv.expression.named_value <{node_id = 128 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 126 : i64, semantic_type = !int}> {}
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 133 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 134 : i64, semantic_type = !int}> {}
}

// forever begin y = 7; if (s) break; end
// CHECK: {{^}}forever_break:{{$}}
talos.sv.symbol.subroutine @forever_break <{default_lifetime = 1 : i32, hierarchical_name = "forever_break", name = "forever_break", node_id = 144 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.forever_loop <{node_id = 143 : i64}> {
    talos.sv.statement.list <{node_id = 142 : i64}> {
      talos.sv.statement.expression_statement <{node_id = 138 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 136 : i64, semantic_type = !int}> {
          talos.sv.expression.named_value <{node_id = 137 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 135 : i64, semantic_type = !int}> {}
        }
      }
      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 141 : i64}> {
        talos.sv.expression.named_value <{node_id = 139 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
        talos.sv.statement.break <{node_id = 140 : i64}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 145 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 146 : i64, semantic_type = !int}> {}
}

// forever begin if (s) break; y = 7; end
// CHECK: {{^}}forever_break_first: y{{$}}
talos.sv.symbol.subroutine @forever_break_first <{default_lifetime = 1 : i32, hierarchical_name = "forever_break_first", name = "forever_break_first", node_id = 156 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.forever_loop <{node_id = 155 : i64}> {
    talos.sv.statement.list <{node_id = 154 : i64}> {
      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 149 : i64}> {
        talos.sv.expression.named_value <{node_id = 147 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
        talos.sv.statement.break <{node_id = 148 : i64}> {}
      }
      talos.sv.statement.expression_statement <{node_id = 153 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 151 : i64, semantic_type = !int}> {
          talos.sv.expression.named_value <{node_id = 152 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 150 : i64, semantic_type = !int}> {}
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 157 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 158 : i64, semantic_type = !int}> {}
}

// begin : b if (s) disable b; y = 7; end
// CHECK: {{^}}disable_block: y{{$}}
talos.sv.symbol.subroutine @disable_block <{default_lifetime = 1 : i32, hierarchical_name = "disable_block", name = "disable_block", node_id = 168 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.block <{block_path = "b", node_id = 167 : i64}> {
    talos.sv.statement.list <{node_id = 166 : i64}> {
      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 161 : i64}> {
        talos.sv.expression.named_value <{node_id = 159 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
        talos.sv.statement.disable <{node_id = 160 : i64, target_path = "b"}> {}
      }
      talos.sv.statement.expression_statement <{node_id = 165 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 163 : i64, semantic_type = !int}> {
          talos.sv.expression.named_value <{node_id = 164 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 162 : i64, semantic_type = !int}> {}
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 169 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 170 : i64, semantic_type = !int}> {}
}

// begin : b if (s) disable b; end y = 7;
// CHECK: {{^}}disable_inner:{{$}}
talos.sv.symbol.subroutine @disable_inner <{default_lifetime = 1 : i32, hierarchical_name = "disable_inner", name = "disable_inner", node_id = 180 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 179 : i64}> {
    talos.sv.statement.block <{block_path = "b", node_id = 174 : i64}> {
      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 173 : i64}> {
        talos.sv.expression.named_value <{node_id = 171 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
        talos.sv.statement.disable <{node_id = 172 : i64, target_path = "b"}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 178 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 176 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 177 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 175 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 181 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 182 : i64, semantic_type = !int}> {}
}

// if (y = 7) ;
// CHECK: {{^}}condition:{{$}}
talos.sv.symbol.subroutine @condition <{default_lifetime = 1 : i32, hierarchical_name = "condition", name = "condition", node_id = 188 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 187 : i64}> {
    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 184 : i64, semantic_type = !int}> {
      talos.sv.expression.named_value <{node_id = 185 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
      talos.sv.expression.integer_literal <{constant_value = "7", node_id = 183 : i64, semantic_type = !int}> {}
    }
    talos.sv.statement.list <{node_id = 186 : i64}> {
      
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 189 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 190 : i64, semantic_type = !int}> {}
}

// if (s && (y = 7)) ;
// CHECK: {{^}}skipped_operand: y{{$}}
talos.sv.symbol.subroutine @skipped_operand <{default_lifetime = 1 : i32, hierarchical_name = "skipped_operand", name = "skipped_operand", node_id = 198 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 197 : i64}> {
    talos.sv.expression.binary_op <{node_id = 195 : i64, operator_kind = 19 : i32, semantic_type = !int}> {
      talos.sv.expression.named_value <{node_id = 191 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 193 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 194 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 192 : i64, semantic_type = !int}> {}
      }
    }
    talos.sv.statement.list <{node_id = 196 : i64}> {
      
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 199 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 200 : i64, semantic_type = !int}> {}
}

// y = 7; s = f();
// CHECK: {{^}}call_after: y{{$}}
talos.sv.symbol.subroutine @call_after <{default_lifetime = 1 : i32, hierarchical_name = "call_after", name = "call_after", node_id = 210 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 209 : i64}> {
    talos.sv.statement.expression_statement <{node_id = 204 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 202 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 203 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 201 : i64, semantic_type = !int}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 208 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 206 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 207 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
        talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 205 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 211 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 212 : i64, semantic_type = !int}> {}
}

// y = f();
// CHECK: {{^}}call_before:{{$}}
talos.sv.symbol.subroutine @call_before <{default_lifetime = 1 : i32, hierarchical_name = "call_before", name = "call_before", node_id = 217 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.expression_statement <{node_id = 216 : i64}> {
    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 214 : i64, semantic_type = !int}> {
      talos.sv.expression.named_value <{node_id = 215 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
      talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 213 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {}
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 218 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 219 : i64, semantic_type = !int}> {}
}

// y = f(); y = s;
// CHECK: {{^}}input_after_call: s{{$}}
talos.sv.symbol.subroutine @input_after_call <{default_lifetime = 1 : i32, hierarchical_name = "input_after_call", name = "input_after_call", node_id = 229 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.list <{node_id = 228 : i64}> {
    talos.sv.statement.expression_statement <{node_id = 223 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 221 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 222 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 220 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 227 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 225 : i64, semantic_type = !int}> {
        talos.sv.expression.named_value <{node_id = 226 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.expression.named_value <{node_id = 224 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 230 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 231 : i64, semantic_type = !int}> {}
}

// forever begin y = s; if (y) break; y = f(); end
// CHECK: {{^}}loop_call: s{{$}}
talos.sv.symbol.subroutine @loop_call <{default_lifetime = 1 : i32, hierarchical_name = "loop_call", name = "loop_call", node_id = 245 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.forever_loop <{node_id = 244 : i64}> {
    talos.sv.statement.list <{node_id = 243 : i64}> {
      talos.sv.statement.expression_statement <{node_id = 235 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 233 : i64, semantic_type = !int}> {
          talos.sv.expression.named_value <{node_id = 234 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
          talos.sv.expression.named_value <{node_id = 232 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
        }
      }
      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 238 : i64}> {
        talos.sv.expression.named_value <{node_id = 236 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
        talos.sv.statement.break <{node_id = 237 : i64}> {}
      }
      talos.sv.statement.expression_statement <{node_id = 242 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 240 : i64, semantic_type = !int}> {
          talos.sv.expression.named_value <{node_id = 241 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 239 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {}
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 246 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 247 : i64, semantic_type = !int}> {}
}
// In the loops below, an iteration that assigns y[s] assigns an element of its
// own, and all iterations together assign all of y.

// for (; s;) y[s] = 7;
// CHECK: {{^}}elements:{{$}}
talos.sv.symbol.subroutine @elements <{default_lifetime = 1 : i32, hierarchical_name = "elements", name = "elements", node_id = 1009 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 1007 : i64, step_count = 0 : i64}> {
    talos.sv.expression.named_value <{node_id = 1008 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.expression_statement <{node_id = 1006 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1005 : i64, semantic_type = !int}> {
        talos.sv.expression.element_select <{node_id = 1001 : i64, semantic_type = !int}> {
          talos.sv.expression.named_value <{node_id = 1002 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
          talos.sv.expression.named_value <{node_id = 1003 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
        }
        talos.sv.expression.integer_literal <{constant_value = "7", node_id = 1004 : i64, semantic_type = !int}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 1010 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 1011 : i64, semantic_type = !int}> {}
}

// for (; s;) begin if (s) break; y[s] = 7; end
// CHECK: {{^}}elements_break: y{{$}}
talos.sv.symbol.subroutine @elements_break <{default_lifetime = 1 : i32, hierarchical_name = "elements_break", name = "elements_break", node_id = 1024 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 1022 : i64, step_count = 0 : i64}> {
    talos.sv.expression.named_value <{node_id = 1023 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.list <{node_id = 1021 : i64}> {
      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 1013 : i64}> {
        talos.sv.expression.named_value <{node_id = 1014 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
        talos.sv.statement.break <{node_id = 1012 : i64}> {}
      }
      talos.sv.statement.expression_statement <{node_id = 1020 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1019 : i64, semantic_type = !int}> {
          talos.sv.expression.element_select <{node_id = 1015 : i64, semantic_type = !int}> {
            talos.sv.expression.named_value <{node_id = 1016 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
            talos.sv.expression.named_value <{node_id = 1017 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 1018 : i64, semantic_type = !int}> {}
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 1025 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 1026 : i64, semantic_type = !int}> {}
}

// for (; s;) begin y[s] = 7; if (s) break; end
// CHECK: {{^}}elements_last_break: y{{$}}
talos.sv.symbol.subroutine @elements_last_break <{default_lifetime = 1 : i32, hierarchical_name = "elements_last_break", name = "elements_last_break", node_id = 1039 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 1037 : i64, step_count = 0 : i64}> {
    talos.sv.expression.named_value <{node_id = 1038 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.list <{node_id = 1036 : i64}> {
      talos.sv.statement.expression_statement <{node_id = 1032 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1031 : i64, semantic_type = !int}> {
          talos.sv.expression.element_select <{node_id = 1027 : i64, semantic_type = !int}> {
            talos.sv.expression.named_value <{node_id = 1028 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
            talos.sv.expression.named_value <{node_id = 1029 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 1030 : i64, semantic_type = !int}> {}
        }
      }
      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 1034 : i64}> {
        talos.sv.expression.named_value <{node_id = 1035 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
        talos.sv.statement.break <{node_id = 1033 : i64}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 1040 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 1041 : i64, semantic_type = !int}> {}
}

// for (; s;) if (s) y[s] = 7;
// CHECK: {{^}}elements_if: y{{$}}
talos.sv.symbol.subroutine @elements_if <{default_lifetime = 1 : i32, hierarchical_name = "elements_if", name = "elements_if", node_id = 1052 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 1050 : i64, step_count = 0 : i64}> {
    talos.sv.expression.named_value <{node_id = 1051 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 1048 : i64}> {
      talos.sv.expression.named_value <{node_id = 1049 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
      talos.sv.statement.expression_statement <{node_id = 1047 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1046 : i64, semantic_type = !int}> {
          talos.sv.expression.element_select <{node_id = 1042 : i64, semantic_type = !int}> {
            talos.sv.expression.named_value <{node_id = 1043 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
            talos.sv.expression.named_value <{node_id = 1044 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 1045 : i64, semantic_type = !int}> {}
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 1053 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 1054 : i64, semantic_type = !int}> {}
}

// for (; s;) if (s) y[s] = 7; else y[s] = 7;
// CHECK: {{^}}elements_if_else:{{$}}
talos.sv.symbol.subroutine @elements_if_else <{default_lifetime = 1 : i32, hierarchical_name = "elements_if_else", name = "elements_if_else", node_id = 1071 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 1069 : i64, step_count = 0 : i64}> {
    talos.sv.expression.named_value <{node_id = 1070 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 1067 : i64}> {
      talos.sv.expression.named_value <{node_id = 1068 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
      talos.sv.statement.expression_statement <{node_id = 1060 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1059 : i64, semantic_type = !int}> {
          talos.sv.expression.element_select <{node_id = 1055 : i64, semantic_type = !int}> {
            talos.sv.expression.named_value <{node_id = 1056 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
            talos.sv.expression.named_value <{node_id = 1057 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 1058 : i64, semantic_type = !int}> {}
        }
      }
      talos.sv.statement.expression_statement <{node_id = 1066 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1065 : i64, semantic_type = !int}> {
          talos.sv.expression.element_select <{node_id = 1061 : i64, semantic_type = !int}> {
            talos.sv.expression.named_value <{node_id = 1062 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
            talos.sv.expression.named_value <{node_id = 1063 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 1064 : i64, semantic_type = !int}> {}
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 1072 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 1073 : i64, semantic_type = !int}> {}
}

// for (; s;) for (; s;) y[s] = 7;
// CHECK: {{^}}elements_nested:{{$}}
talos.sv.symbol.subroutine @elements_nested <{default_lifetime = 1 : i32, hierarchical_name = "elements_nested", name = "elements_nested", node_id = 1084 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 1082 : i64, step_count = 0 : i64}> {
    talos.sv.expression.named_value <{node_id = 1083 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 1080 : i64, step_count = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 1081 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
      talos.sv.statement.expression_statement <{node_id = 1079 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1078 : i64, semantic_type = !int}> {
          talos.sv.expression.element_select <{node_id = 1074 : i64, semantic_type = !int}> {
            talos.sv.expression.named_value <{node_id = 1075 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
            talos.sv.expression.named_value <{node_id = 1076 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 1077 : i64, semantic_type = !int}> {}
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 1085 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 1086 : i64, semantic_type = !int}> {}
}

// for (; s;) for (; s;) begin if (s) break; y[s] = 7; end
// CHECK: {{^}}elements_nested_break: y{{$}}
talos.sv.symbol.subroutine @elements_nested_break <{default_lifetime = 1 : i32, hierarchical_name = "elements_nested_break", name = "elements_nested_break", node_id = 1101 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 1099 : i64, step_count = 0 : i64}> {
    talos.sv.expression.named_value <{node_id = 1100 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 1097 : i64, step_count = 0 : i64}> {
      talos.sv.expression.named_value <{node_id = 1098 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
      talos.sv.statement.list <{node_id = 1096 : i64}> {
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 1088 : i64}> {
          talos.sv.expression.named_value <{node_id = 1089 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
          talos.sv.statement.break <{node_id = 1087 : i64}> {}
        }
        talos.sv.statement.expression_statement <{node_id = 1095 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1094 : i64, semantic_type = !int}> {
            talos.sv.expression.element_select <{node_id = 1090 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 1091 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
              talos.sv.expression.named_value <{node_id = 1092 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "7", node_id = 1093 : i64, semantic_type = !int}> {}
          }
        }
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 1102 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 1103 : i64, semantic_type = !int}> {}
}

// for (; s;) begin y[s] = 7; f(); end, where the call can write y, and s
// CHECK: {{^}}elements_call: s y{{$}}
talos.sv.symbol.subroutine @elements_call <{default_lifetime = 1 : i32, hierarchical_name = "elements_call", name = "elements_call", node_id = 1115 : i64, subroutine_kind = 0 : i32}> {
  talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 1113 : i64, step_count = 0 : i64}> {
    talos.sv.expression.named_value <{node_id = 1114 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
    talos.sv.statement.list <{node_id = 1112 : i64}> {
      talos.sv.statement.expression_statement <{node_id = 1109 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 1108 : i64, semantic_type = !int}> {
          talos.sv.expression.element_select <{node_id = 1104 : i64, semantic_type = !int}> {
            talos.sv.expression.named_value <{node_id = 1105 : i64, referenced_path = "y", referenced_symbol = @y, semantic_type = !int}> {}
            talos.sv.expression.named_value <{node_id = 1106 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !int}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "7", node_id = 1107 : i64, semantic_type = !int}> {}
        }
      }
      talos.sv.statement.expression_statement <{node_id = 1111 : i64}> {
        talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 1110 : i64, referenced_path = "f", referenced_symbol = @f, semantic_type = !int, subroutine_kind = 0 : i32}> {}
      }
    }
  }
  talos.sv.symbol.formal_argument @s <{direction = 0 : i32, hierarchical_name = "s", lifetime = 1 : i32, name = "s", node_id = 1116 : i64, semantic_type = !int}> {}
  talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "y", lifetime = 1 : i32, name = "y", node_id = 1117 : i64, semantic_type = !int}> {}
}
}
