// RUN: talos-opt --finalize-talos-ast --split-input-file -verify-diagnostics %s
// RUN: talos-opt --lower-talos-to-sim --split-input-file -verify-diagnostics %s

module {
  // expected-error @below {{failed to finalize operation 'talos.sv.symbol.variable'}}
  talos.sv.symbol.variable @unresolved <{
    lifetime = 0 : i32, node_id = 0 : i64, rand_mode = 0 : i32,
    semantic_type = !talos.error<false>
  }> {
  }
}

// -----

module {
  // expected-error @below {{failed to finalize operation 'talos.sv.symbol.variable'}}
  talos.sv.symbol.variable @nested_unresolved <{
    lifetime = 0 : i32, node_id = 1 : i64, rand_mode = 0 : i32,
    semantic_type = !talos.ranged_unpacked_array<3 : 0 x !talos.error<false>>
  }> {
  }
}

// -----

// expected-error @below {{module attribute contains an unresolved error type}}
module attributes {test.bad_type = !talos.error<false>} {
}

// -----

module {
  // expected-error @below {{failed to finalize operation 'talos.sv.symbol.variable'}}
  talos.sv.symbol.variable @discardable_unresolved <{
    lifetime = 0 : i32, node_id = 2 : i64, rand_mode = 0 : i32,
    semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
  }> attributes {extra = !talos.error<false>} {
  }
}

// -----

module {
  // expected-error @below {{failed to finalize operation 'func.func'}}
  func.func @arg_unresolved(%arg0: !talos.error<false>) {
    func.return
  }
}
