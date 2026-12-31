// RUN: talos-opt %s --talos-sim-prepare-inventory | FileCheck %s

// Under --two-state, Slang's four-state elaborated_constant is not promoted to
// folded_constant because the running design evaluates the comparison in two
// states (6.3.1, 6.11.2).
// CHECK: talos.sv.expression.binary_op
// CHECK-NOT: folded_constant
// CHECK-SAME: elaborated_constant = "1'b0"

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!pair = !talos.ranged_packed_array<1 : 0 x !bit>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.expression.element_select <{node_id = 2 : i64, semantic_type = !bit}> {
      talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 3 : i64, semantic_type = !pair}> {}
      talos.sv.expression.binary_op <{node_id = 4 : i64, operator_kind = 11 : i32, semantic_type = !bit}> attributes {elaborated_constant = "1'b0"} {
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 5 : i64, semantic_type = !bit}> attributes {two_state_pattern = "1'bx"} {}
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 6 : i64, semantic_type = !bit}> {}
      }
    }
  }
}
