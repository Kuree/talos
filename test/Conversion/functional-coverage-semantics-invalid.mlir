// RUN: talos-opt %s --split-input-file --verify-diagnostics

module {
  // expected-error @below {{a cross requires at least two targets}}
  talos.sv.symbol.cover_cross @c <{expression_roles = [], has_iff = false,
      hierarchical_name = "m.c", node_id = 0 : i64, option_count = 0 : i64,
      target_count = 1 : i64, target_symbols = [@cp]}> {
  }
}

// -----

module {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    talos.sv.symbol.coverpoint @cp <{expression_roles = [0 : i32], has_iff = false, node_id = 1 : i64,
        option_count = 1 : i64,
        semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
    }> {
      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 2 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
      }
      // expected-error @below {{owner_symbol must name the option's actual enclosing owner}}
      talos.sv.coverage.option <{node_id = 3 : i64, option_kind = 1 : i32, owner_kind = 2 : i32,
          owner_symbol = @cp, scope_kind = 0 : i32}> {
        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 4 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
      }
    }
  }
}

// -----

module {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    // expected-error @below {{cannot resolve "constructor_formals" @wrong::@g::@f}}
    talos.sv.type.covergroup_type @g <{constructor_argument_count = 1 : i64,
        constructor_formals = [@wrong::@g::@f],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@g>
    }> {
      talos.sv.symbol.formal_argument @f <{direction = 0 : i32, node_id = 2 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
      }> {
      }
    }
  }
}

// -----

module {
  // expected-error @below {{must contain exactly one option value expression}}
  talos.sv.coverage.option <{node_id = 0 : i64, option_kind = 1 : i32, owner_kind = 1 : i32,
      owner_symbol = @cp, scope_kind = 0 : i32}> {
  }
}

// -----

module {
  // expected-error @below {{binary selector requires two selector children}}
  talos.sv.bins.binary <{enclosing_cross_symbol = @cross, node_id = 0 : i64,
      operator_kind = 0 : i32}> {
  }
}

// -----

module {
  // expected-error @below {{clocking-event form requires one legal clocking-event timing child}}
  talos.sv.type.covergroup_type @cg <{constructor_argument_count = 0 : i64, constructor_formals = [],
      coverage_event_kind = 1 : i32, has_coverage_event = false,
      node_id = 0 : i64, sample_formal_count = 0 : i64, sample_formals = [],
      semantic_type = !talos.covergroup_handle<@cg>}> {
  }
}

// -----

module {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    talos.sv.type.covergroup_type @g1 <{constructor_argument_count = 1 : i64,
        constructor_formals = [@root::@g1::@foreign],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@g1>
    }> {
      talos.sv.symbol.formal_argument @foreign <{direction = 0 : i32, node_id = 2 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
      }> {
      }
    }
    // expected-error @below {{constructor_formals must be direct formals of this covergroup or its base-group chain}}
    talos.sv.type.covergroup_type @g2 <{constructor_argument_count = 1 : i64,
        constructor_formals = [@root::@g1::@foreign],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 3 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@g2>
    }> {
    }
  }
}

// -----

module {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    talos.sv.type.covergroup_type @g <{constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@g>
    }> {
      talos.sv.symbol.coverpoint @p1 <{expression_roles = [0 : i32], has_iff = false, node_id = 2 : i64,
          option_count = 2 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
      }> {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 3 : i64,
            semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        // expected-error @below {{owner_symbol must name the option's actual enclosing owner}}
        talos.sv.coverage.option <{node_id = 4 : i64, option_kind = 1 : i32, owner_kind = 1 : i32,
            owner_symbol = @root::@g::@p2, scope_kind = 0 : i32}> {
          talos.sv.expression.integer_literal <{constant_value = "1", node_id = 5 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        // expected-error @below {{owner_symbol must name the option's actual enclosing owner}}
        talos.sv.coverage.option <{node_id = 8 : i64, option_kind = 1 : i32, owner_kind = 0 : i32,
            owner_symbol = @root::@g, scope_kind = 0 : i32}> {
          talos.sv.expression.integer_literal <{constant_value = "1", node_id = 9 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
      }
      talos.sv.symbol.coverpoint @p2 <{expression_roles = [0 : i32], has_iff = false, node_id = 6 : i64,
          option_count = 0 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
      }> {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 7 : i64,
            semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
      }
    }
  }
}

// -----

module {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    talos.sv.type.covergroup_type @g1 <{constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@g1>
    }> {
      talos.sv.symbol.coverpoint @p1 <{expression_roles = [0 : i32], has_iff = false, node_id = 2 : i64,
          option_count = 0 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
      }> {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 3 : i64,
            semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
      }
      // expected-error @below {{cross target must belong to its enclosing covergroup or base-group chain}}
      talos.sv.symbol.cover_cross @x <{expression_roles = [], has_iff = false, node_id = 4 : i64,
          option_count = 0 : i64,
          target_count = 2 : i64,
          target_symbols = [@root::@g1::@p1, @root::@g2::@p2]}> {
      }
    }
    talos.sv.type.covergroup_type @g2 <{constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 5 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@g2>
    }> {
      talos.sv.symbol.coverpoint @p2 <{expression_roles = [0 : i32], has_iff = false, node_id = 6 : i64,
          option_count = 0 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
      }> {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 7 : i64,
            semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
      }
    }
  }
}

// -----

module {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    talos.sv.type.covergroup_type @g <{constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@g>
    }> {
      talos.sv.symbol.coverpoint @p1 <{expression_roles = [0 : i32], has_iff = false, node_id = 2 : i64,
          option_count = 0 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
      }> {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 3 : i64,
            semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
      }
      talos.sv.symbol.coverpoint @p2 <{expression_roles = [0 : i32], has_iff = false, node_id = 4 : i64,
          option_count = 0 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
      }> {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 5 : i64,
            semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
      }
      talos.sv.symbol.cover_cross @x1 <{expression_roles = [], has_iff = false, node_id = 6 : i64,
          option_count = 0 : i64, target_count = 2 : i64,
          target_symbols = [@root::@g::@p1, @root::@g::@p2]}> {
        // expected-error @below {{enclosing_cross_symbol must name the selector's enclosing cross}}
        talos.sv.bins.condition <{enclosing_cross_symbol = @root::@g::@x2, intersect_count = 0 : i64,
            node_id = 7 : i64, target_symbol = @root::@g::@p1}> {
        }
      }
      talos.sv.symbol.cover_cross @x2 <{expression_roles = [], has_iff = false, node_id = 8 : i64,
          option_count = 0 : i64, target_count = 2 : i64,
          target_symbols = [@root::@g::@p1, @root::@g::@p2]}> {
      }
    }
  }
}

// -----

module {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    talos.sv.type.covergroup_type @g <{constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@g>
    }> {
      talos.sv.symbol.coverpoint @p1 <{expression_roles = [0 : i32], has_iff = false, node_id = 2 : i64,
          option_count = 0 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
      }> {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 3 : i64,
            semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
      }
      talos.sv.symbol.coverpoint @p2 <{expression_roles = [0 : i32], has_iff = false, node_id = 4 : i64,
          option_count = 0 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
      }> {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 5 : i64,
            semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
      }
      talos.sv.symbol.coverpoint @p3 <{expression_roles = [0 : i32], has_iff = false, node_id = 6 : i64,
          option_count = 0 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
      }> {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 7 : i64,
            semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
      }
      talos.sv.symbol.cover_cross @x <{expression_roles = [], has_iff = false, node_id = 8 : i64,
          option_count = 0 : i64, target_count = 2 : i64,
          target_symbols = [@root::@g::@p1, @root::@g::@p2]}> {
        // expected-error @below {{binsof target must be one of the enclosing cross targets}}
        talos.sv.bins.condition <{enclosing_cross_symbol = @root::@g::@x, intersect_count = 0 : i64,
            node_id = 9 : i64, target_symbol = @root::@g::@p3}> {
        }
      }
    }
  }
}

// -----

module {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    talos.sv.type.covergroup_type @base <{constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 1 : i32, has_coverage_event = true,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@base>
    }> {
      talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 2 : i64}> {
      }
    }
    // expected-error @below {{inherited sampling form cannot duplicate its base timing child}}
    talos.sv.type.covergroup_type @derived <{base_group = !talos.covergroup_handle<@root::@base>,
        constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 4 : i32, has_coverage_event = true,
        node_id = 3 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@derived>
    }> {
      talos.sv.timing.signal_event <{edge_kind = 2 : i32, has_iff = false, node_id = 4 : i64}> {
      }
    }
  }
}

// -----

module attributes {coverage.language_version = 2017 : i32} {
  // expected-error @below {{option is not legal for this coverage owner and option scope}}
  talos.sv.coverage.option <{node_id = 0 : i64, option_kind = 8 : i32, owner_kind = 1 : i32,
      owner_symbol = @cp, scope_kind = 1 : i32}> {
    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 1 : i64,
        semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
    }
  }
}

// -----

// Coverage relationship references use the nearest semantic root even when
// another root in the same module contains identical leaf names.
module {
  talos.sv.symbol.root @root_a <{node_id = 0 : i64}> {
    talos.sv.type.covergroup_type @g <{constructor_argument_count = 1 : i64, constructor_formals = [@f],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@g>
    }> {
      talos.sv.symbol.formal_argument @f <{direction = 0 : i32, node_id = 2 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
      }> {
      }
    }
  }
  talos.sv.symbol.root @root_b <{node_id = 3 : i64}> {
    talos.sv.type.covergroup_type @g <{constructor_argument_count = 1 : i64, constructor_formals = [@f],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 4 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@g>
    }> {
      talos.sv.symbol.formal_argument @f <{direction = 0 : i32, node_id = 5 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
      }> {
      }
    }
  }
}

// -----

// A generic semantic reference cannot escape its root and bind to a matching
// leaf in another root.
module {
  talos.sv.symbol.root @root_a <{node_id = 0 : i64}> {
    // expected-error @below {{cannot resolve "referenced_symbol" @binding}}
    talos.sv.pattern.variable <{node_id = 1 : i64, referenced_path = "binding",
        referenced_symbol = @binding}> {
    }
  }
  talos.sv.symbol.root @root_b <{node_id = 2 : i64}> {
    talos.sv.symbol.pattern_var @binding <{lifetime = 0 : i32, node_id = 3 : i64, rand_mode = 0 : i32,
        semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
    }> {
    }
  }
}

// -----

// An unrelated target_symbol remains a generic semantic reference and may
// resolve to a module-sibling declaration.
module {
  talos.sv.symbol.variable @external_target <{lifetime = 0 : i32, node_id = 0 : i64, rand_mode = 0 : i32,
      semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
  }> {
  }
  talos.sv.symbol.root @root <{node_id = 1 : i64}> {
    talos.sv.statement.disable <{is_hierarchical = false, node_id = 2 : i64,
        target_path = "external_target", target_symbol = @external_target}> {
    }
  }
}

// -----

module {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    // expected-error @below {{constructor_formals cannot name coverage sample formals}}
    // expected-error @below {{sample_formals must be direct formals of this covergroup or its base-group chain}}
    talos.sv.type.covergroup_type @g <{constructor_argument_count = 1 : i64,
        constructor_formals = [@root::@g::@sample_formal],
        coverage_event_kind = 2 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 1 : i64,
        sample_formals = [@root::@g::@body::@copied_sample_formal],
        semantic_type = !talos.covergroup_handle<@root::@g>}> {
      talos.sv.symbol.formal_argument @sample_formal <{direction = 0 : i32, is_coverage_sample_formal, node_id = 2 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
      }> {
      }
      talos.sv.symbol.covergroup_body @body <{node_id = 3 : i64, option_count = 0 : i64}> {
        talos.sv.symbol.formal_argument @copied_sample_formal <{direction = 0 : i32, is_coverage_sample_formal, node_id = 4 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {
        }
      }
    }
  }
}

// -----

module {
  // expected-error @below {{clocking-event form requires one legal clocking-event timing child}}
  talos.sv.type.covergroup_type @g <{constructor_argument_count = 0 : i64, constructor_formals = [],
      coverage_event_kind = 1 : i32, has_coverage_event = true,
      node_id = 0 : i64, sample_formal_count = 0 : i64, sample_formals = [],
      semantic_type = !talos.covergroup_handle<@g>}> {
    talos.sv.timing.delay <{node_id = 1 : i64}> {
    }
  }
}

// -----

module attributes {coverage.language_version = 2017 : i32} {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    talos.sv.type.covergroup_type @base <{constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@base>
    }> {
    }
    // expected-error @below {{covergroup inheritance requires IEEE 1800-2023 or later}}
    talos.sv.type.covergroup_type @derived <{base_group = !talos.covergroup_handle<@root::@base>,
        constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 4 : i32, has_coverage_event = false,
        node_id = 2 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@derived>
    }> {
    }
  }
}

// -----

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    // expected-error @below {{base_group chain must be acyclic}}
    talos.sv.type.covergroup_type @self <{base_group = !talos.covergroup_handle<@root::@self>,
        constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 4 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@self>
    }> {
    }
  }
}

// -----

// The same typed option is legal in the IEEE 1800-2023 semantic context.
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    talos.sv.type.covergroup_type @g <{constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@g>
    }> {
      talos.sv.coverage.option <{node_id = 2 : i64, option_kind = 14 : i32, owner_kind = 0 : i32,
          owner_symbol = @root::@g, scope_kind = 1 : i32}> {
        talos.sv.expression.real_literal <{constant_value = "0.25", node_id = 3 : i64,
            semantic_type = !talos.real}> {
        }
      }
    }
  }
}

// -----

module attributes {coverage.language_version = 2017 : i32} {
  talos.sv.symbol.root @root <{node_id = 0 : i64}> {
    talos.sv.type.covergroup_type @g <{constructor_argument_count = 0 : i64, constructor_formals = [],
        coverage_event_kind = 0 : i32, has_coverage_event = false,
        node_id = 1 : i64, sample_formal_count = 0 : i64,
        sample_formals = [], semantic_type = !talos.covergroup_handle<@root::@g>
    }> {
      // expected-error @below {{coverage option requires IEEE 1800-2023 or later}}
      talos.sv.coverage.option <{node_id = 2 : i64, option_kind = 14 : i32, owner_kind = 0 : i32,
          owner_symbol = @root::@g, scope_kind = 1 : i32}> {
        talos.sv.expression.real_literal <{constant_value = "0.25", node_id = 3 : i64,
            semantic_type = !talos.real}> {
        }
      }
    }
  }
}
