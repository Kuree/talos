// RUN: talos-opt %s --verify-diagnostics -o /dev/null

// A default disable applies to concurrent assertions (IEEE 1800-2023
// 16.15, lrm-2023.txt:32213–32215). Expect is procedural (16.17,
// 32685–32687) and accepts an explicit disable within its property.
module {
  // expected-error @+1 {{expect cannot inherit a default disable iff}}
  talos.sv.statement.concurrent_assertion <{assertion_kind = 5 : i32, has_default_disable = true, has_fail_action = false, has_pass_action = false, node_id = 1 : i64}> {}
}
