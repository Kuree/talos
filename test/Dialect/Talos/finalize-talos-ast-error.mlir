// RUN: not talos-opt --finalize-talos-ast %s 2>&1 | FileCheck %s

module {
  talos.sv.symbol.variable @unresolved <{
    lifetime = 0 : i32, node_id = 0 : i64, rand_mode = 0 : i32,
    semantic_type = !talos.error<false>
  }> {
  }
}

// CHECK: failed to finalize operation 'talos.sv.symbol.variable'
