// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' --verify-diagnostics -o /dev/null

module {
  talos.sv.symbol.definition @leaf_def <{definition_kind = 0 : i32,
      hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance_array @bad <{array_range = array<i64: 1, 0>,
        hierarchical_name = "bad", name = "bad", node_id = 2 : i64
    }> {
      talos.sv.symbol.instance_array @left <{
          array_range = array<i64: 0, 1>, hierarchical_name = "bad",
          node_id = 3 : i64}> {
        talos.sv.symbol.instance @left_0 <{hierarchical_name = "bad[0][0]",
            is_uninstantiated = false, node_id = 4 : i64,
            referenced_path = "leaf", referenced_symbol = @leaf_def
        }> {}
        talos.sv.symbol.instance @left_1 <{hierarchical_name = "bad[0][1]",
            is_uninstantiated = false, node_id = 5 : i64,
            referenced_path = "leaf", referenced_symbol = @leaf_def
        }> {}
      }
      // expected-error @+1 {{instance-array branches have mismatched dimension ranges}}
      talos.sv.symbol.instance_array @right <{
          array_range = array<i64: 1, 0>, hierarchical_name = "bad",
          node_id = 6 : i64}> {
        talos.sv.symbol.instance @right_0 <{hierarchical_name = "bad[1][0]",
            is_uninstantiated = false, node_id = 7 : i64,
            referenced_path = "leaf", referenced_symbol = @leaf_def
        }> {}
        talos.sv.symbol.instance @right_1 <{hierarchical_name = "bad[1][1]",
            is_uninstantiated = false, node_id = 8 : i64,
            referenced_path = "leaf", referenced_symbol = @leaf_def
        }> {}
      }
    }
  }
}

// -----

module {
  talos.sv.symbol.definition @leaf_def <{definition_kind = 0 : i32,
      hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    // expected-error @+1 {{instance-array dimension has 1 elements but its source range requires 2}}
    talos.sv.symbol.instance_array @short <{array_range = array<i64: 1, 0>,
        hierarchical_name = "short", name = "short", node_id = 2 : i64
    }> {
      talos.sv.symbol.instance @only <{hierarchical_name = "short[0]",
          is_uninstantiated = false, node_id = 3 : i64,
          referenced_path = "leaf", referenced_symbol = @leaf_def
      }> {}
    }
  }
}

// -----

module {
  talos.sv.symbol.definition @leaf_def <{definition_kind = 0 : i32,
      hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    // expected-error @+1 {{instance-array dimension mixes nested arrays and leaves}}
    talos.sv.symbol.instance_array @mixed <{array_range = array<i64: 1, 0>,
        hierarchical_name = "mixed", name = "mixed", node_id = 2 : i64
    }> {
      talos.sv.symbol.instance_array @nested <{
          array_range = array<i64: 0, 0>, hierarchical_name = "mixed",
          node_id = 3 : i64}> {
        talos.sv.symbol.instance @nested_leaf <{hierarchical_name = "mixed[0][0]",
            is_uninstantiated = false, node_id = 4 : i64,
            referenced_path = "leaf", referenced_symbol = @leaf_def
        }> {}
      }
      talos.sv.symbol.instance @direct_leaf <{hierarchical_name = "mixed[1]",
          is_uninstantiated = false, node_id = 5 : i64,
          referenced_path = "leaf", referenced_symbol = @leaf_def
      }> {}
    }
  }
}

// -----

module {
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 0 : i64}> {
    // expected-error @+1 {{generate-array source indices do not match its elements}}
    talos.sv.symbol.generate_block_array @g <{
        array_indices = array<i64: -3, 5>, hierarchical_name = "g",
        name = "g", node_id = 1 : i64}> {
      talos.sv.symbol.generate_block @g_neg3 <{hierarchical_name = "g[-3]",
          node_id = 2 : i64}> {}
    }
  }
}

// -----

module {
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 0 : i64}> {
    talos.sv.symbol.generate_block_array @inactive <{
        array_indices = array<i64: -3, 5>, hierarchical_name = "inactive",
        name = "inactive", node_id = 1 : i64}> {
      // expected-error @+1 {{generate-array contains an uninstantiated indexed element}}
      talos.sv.symbol.generate_block @inactive_neg3 <{
        hierarchical_name = "inactive[-3]",
        node_id = 2 : i64
      }> attributes {
        is_uninstantiated = true
      } {}
      talos.sv.symbol.generate_block @inactive_5 <{
        hierarchical_name = "inactive[5]",
        node_id = 3 : i64
      }> attributes {
        is_uninstantiated = false
      } {}
    }
  }
}

// -----

module {
  talos.sv.symbol.definition @leaf_def <{definition_kind = 0 : i32,
      hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance_array @missing <{array_range = array<i64: 0, 0>,
        hierarchical_name = "missing", name = "missing", node_id = 2 : i64
    }> {
      // expected-error @+1 {{instance-array dimension requires an exact source range}}
      talos.sv.symbol.instance_array @inner <{
          hierarchical_name = "missing", node_id = 3 : i64
      }> {
        talos.sv.symbol.instance @leaf <{
            hierarchical_name = "missing[0][0]", is_uninstantiated = false,
            node_id = 4 : i64, referenced_path = "leaf",
            referenced_symbol = @leaf_def}> {}
      }
    }
  }
}

// -----

module {
  talos.sv.symbol.definition @leaf_def <{definition_kind = 0 : i32,
      hierarchical_name = "leaf", name = "leaf", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance_array @ragged <{array_range = array<i64: 1, 0>,
        hierarchical_name = "ragged", name = "ragged", node_id = 2 : i64
    }> {
      talos.sv.symbol.instance_array @shallow <{
          array_range = array<i64: 0, 0>, hierarchical_name = "ragged",
          node_id = 3 : i64}> {
        talos.sv.symbol.instance @shallow_leaf <{
            hierarchical_name = "ragged[0][0]", is_uninstantiated = false,
            node_id = 4 : i64, referenced_path = "leaf",
            referenced_symbol = @leaf_def}> {}
      }
      talos.sv.symbol.instance_array @deep <{
          array_range = array<i64: 0, 0>, hierarchical_name = "ragged",
          node_id = 5 : i64}> {
        talos.sv.symbol.instance_array @deeper <{
            array_range = array<i64: 0, 0>, hierarchical_name = "ragged",
            node_id = 6 : i64}> {
          // expected-error @+1 {{instance-array branches have mismatched terminal ranks}}
          talos.sv.symbol.instance @deep_leaf <{
              hierarchical_name = "ragged[1][0][0]",
              is_uninstantiated = false, node_id = 7 : i64,
              referenced_path = "leaf", referenced_symbol = @leaf_def
          }> {}
        }
      }
    }
  }
}

// -----

module {
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 0 : i64}> {
    // expected-error @+1 {{generate-array source indices must be unique}}
    talos.sv.symbol.generate_block_array @duplicate <{
        array_indices = array<i64: 5, 5>, hierarchical_name = "duplicate",
        name = "duplicate", node_id = 1 : i64}> {
      talos.sv.symbol.generate_block @first <{
          hierarchical_name = "duplicate[5]", node_id = 2 : i64
      }> {}
      talos.sv.symbol.generate_block @second <{
          hierarchical_name = "duplicate[5]", node_id = 3 : i64
      }> {}
    }
  }
}
