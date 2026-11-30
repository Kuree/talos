// RUN: talos-opt %s --split-input-file --verify-diagnostics -o /dev/null

module {
  // expected-error @+1 {{implicit loop scope requires a sequential block and exact block symbol}}
  talos.sv.statement.block <{is_implicit_loop_scope, node_id = 1 : i64}> {
    talos.sv.statement.for_loop <{initializer_count = 0 : i64, has_condition = false, step_count = 0 : i64, node_id = 2 : i64}> {
      talos.sv.statement.empty <{node_id = 3 : i64}> {}
    }
  }
}

// -----

module {
  // expected-error @+1 {{implicit loop scope requires one loop after its declarations}}
  talos.sv.statement.block <{is_implicit_loop_scope, block_symbol = @scope, node_id = 1 : i64}> {

  }
}

// -----

module {
  // expected-error @+1 {{implicit for scope requires local loop declarations}}
  talos.sv.statement.block <{is_implicit_loop_scope, block_symbol = @scope, node_id = 1 : i64}> {
    talos.sv.statement.for_loop <{initializer_count = 0 : i64, has_condition = false, step_count = 0 : i64, node_id = 2 : i64}> {
      talos.sv.statement.empty <{node_id = 3 : i64}> {}
    }
  }
}

// -----

module {
  // expected-error @+1 {{implicit for scope requires local loop declarations}}
  talos.sv.statement.block <{is_implicit_loop_scope, block_symbol = @scope, node_id = 1 : i64}> {
    talos.sv.statement.for_loop <{has_local_variables = true, initializer_count = 0 : i64, has_condition = false, step_count = 0 : i64, node_id = 2 : i64}> {
      talos.sv.statement.empty <{node_id = 3 : i64}> {}
    }
  }
}

// -----

module {
  // expected-error @+1 {{implicit loop scope prefix must contain only variable declarations}}
  talos.sv.statement.block <{is_implicit_loop_scope, block_symbol = @scope, node_id = 1 : i64}> {
    talos.sv.statement.for_loop <{initializer_count = 0 : i64, has_condition = false, step_count = 0 : i64, node_id = 2 : i64}> {
      talos.sv.statement.empty <{node_id = 3 : i64}> {}
    }
    talos.sv.statement.for_loop <{initializer_count = 0 : i64, has_condition = false, step_count = 0 : i64, node_id = 4 : i64}> {
      talos.sv.statement.empty <{node_id = 5 : i64}> {}
    }
  }
}

// -----

module {
  // expected-error @+1 {{local loop declarations and expression initializers are mutually exclusive}}
  talos.sv.statement.for_loop <{has_local_variables = true, initializer_count = 1 : i64, has_condition = false, step_count = 0 : i64, node_id = 1 : i64}> {
    talos.sv.statement.empty <{node_id = 2 : i64}> {}
    talos.sv.statement.empty <{node_id = 3 : i64}> {}
  }
}
