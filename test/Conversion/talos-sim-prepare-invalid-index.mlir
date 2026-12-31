// RUN: talos-opt %s --talos-sim-prepare-inventory | FileCheck %s

// The two-state data spelling of a literal is zero. Index validity uses
// its original bits (7.4.5, 7.10.1, 11.5.1).
// CHECK-COUNT-6: invalid_index
// CHECK-NOT: invalid_index

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!word = !talos.ranged_packed_array<128 : 0 x !bit>
!row = !talos.ranged_unpacked_array<1 : 0 x !word>
!dyn = !talos.dynarray<!word>
!queue = !talos.queue<!word, 0>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.variable @p <{name = "p", hierarchical_name = "p", node_id = 2 : i64, semantic_type = !word}> {}
    talos.sv.symbol.variable @a <{name = "a", hierarchical_name = "a", node_id = 3 : i64, semantic_type = !row}> {}
    talos.sv.symbol.variable @d <{name = "d", hierarchical_name = "d", node_id = 4 : i64, semantic_type = !dyn}> {}
    talos.sv.symbol.variable @q <{name = "q", hierarchical_name = "q", node_id = 5 : i64, semantic_type = !queue}> {}
    talos.sv.expression.element_select <{node_id = 6 : i64, semantic_type = !bit}> {
      talos.sv.expression.named_value <{node_id = 7 : i64, referenced_symbol = @r::@p, referenced_path = "p", semantic_type = !word}> {}
      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 8 : i64, semantic_type = !bit}> attributes {two_state_pattern = "1'bx"} {}
    }
    talos.sv.expression.element_select <{node_id = 9 : i64, semantic_type = !word}> {
      talos.sv.expression.named_value <{node_id = 10 : i64, referenced_symbol = @r::@a, referenced_path = "a", semantic_type = !row}> {}
      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 11 : i64, semantic_type = !word}> attributes {two_state_pattern = "129'hz"} {}
    }
    talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !word}> {
      talos.sv.expression.named_value <{node_id = 13 : i64, referenced_symbol = @r::@d, referenced_path = "d", semantic_type = !dyn}> {}
      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 14 : i64, semantic_type = !bit}> attributes {two_state_pattern = "1'bz"} {}
    }
    talos.sv.expression.element_select <{node_id = 15 : i64, semantic_type = !word}> {
      talos.sv.expression.named_value <{node_id = 16 : i64, referenced_symbol = @r::@q, referenced_path = "q", semantic_type = !queue}> {}
      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 17 : i64, semantic_type = !bit}> attributes {two_state_pattern = "1'bx"} {}
    }
    talos.sv.expression.range_select <{node_id = 18 : i64, selection_kind = 0 : i32, semantic_type = !queue}> {
      talos.sv.expression.named_value <{node_id = 19 : i64, referenced_symbol = @r::@q, referenced_path = "q", semantic_type = !queue}> {}
      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 20 : i64, semantic_type = !bit}> attributes {two_state_pattern = "1'bx"} {}
      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 21 : i64, semantic_type = !bit}> attributes {two_state_pattern = "1'bz"} {}
    }
  }
}
