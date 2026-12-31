// RUN: talos-opt %s --test-talos-source-purity -o /dev/null 2>&1 | FileCheck %s

// Whole union members overlap. Only the fields of a structure need writes,
// including when storage has padding between them (7.2.1, 13.4.1).
!b = !talos.integral<1, false, false, 0 : 0, bit>
!l = !talos.integral<1, false, true, 0 : 0, logic>
!w = !talos.ranged_packed_array<64 : 0 x !l>
!v = !talos.ranged_packed_array<128 : 0 x !b>
!s = !talos.source_aggregate<"S", true, false, false, false, false, false, 2, 2, 2, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, type = !b},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !b}]>
!t = !talos.source_aggregate<"T", false, false, false, false, false, false, 0, 66, 66, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !b},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !w}]>
!u = !talos.source_aggregate<"U", true, true, false, false, true, false, 65, 65, 65, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !w},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !w}]>
!z = !talos.source_aggregate<"Z", false, true, false, false, false, false, 0, 129, 129, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !v},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !v}]>
module {
  // CHECK: packed_fields: pure
  talos.sv.symbol.subroutine @packed_fields <{name = "packed_fields", node_id = 1 : i64, subroutine_kind = 0 : i32, return_variable_symbol = @s, return_variable_path = "s"}> {
    talos.sv.statement.expression_statement <{node_id = 2 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 3 : i64, semantic_type = !b}> {
        talos.sv.expression.member_access <{node_id = 4 : i64, referenced_symbol = @a, referenced_path = "a", semantic_type = !b}> attributes {field_ordinal = 0 : i64} {
          talos.sv.expression.named_value <{node_id = 5 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !s}> {}
        }
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 6 : i64, semantic_type = !b}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !b}> {
        talos.sv.expression.member_access <{node_id = 9 : i64, referenced_symbol = @b, referenced_path = "b", semantic_type = !b}> attributes {field_ordinal = 1 : i64} {
          talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "s", referenced_symbol = @s, semantic_type = !s}> {}
        }
        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 11 : i64, semantic_type = !b}> {}
      }
    }
    talos.sv.symbol.variable @s <{lifetime = 1 : i32, name = "s", node_id = 12 : i64, semantic_type = !s}> {}
  }

  // CHECK: unpacked_fields: pure
  talos.sv.symbol.subroutine @unpacked_fields <{name = "unpacked_fields", node_id = 13 : i64, subroutine_kind = 0 : i32, return_variable_symbol = @t, return_variable_path = "t"}> {
    talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !b}> {
        talos.sv.expression.member_access <{node_id = 16 : i64, referenced_symbol = @a, referenced_path = "a", semantic_type = !b}> attributes {field_ordinal = 0 : i64} {
          talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "t", referenced_symbol = @t, semantic_type = !t}> {}
        }
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 18 : i64, semantic_type = !b}> {}
      }
    }
    talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !w}> {
        talos.sv.expression.member_access <{node_id = 21 : i64, referenced_symbol = @b, referenced_path = "b", semantic_type = !w}> attributes {field_ordinal = 1 : i64} {
          talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "t", referenced_symbol = @t, semantic_type = !t}> {}
        }
        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 23 : i64, semantic_type = !w}> {}
      }
    }
    talos.sv.symbol.variable @t <{lifetime = 1 : i32, name = "t", node_id = 24 : i64, semantic_type = !t}> {}
  }

  // CHECK: packed_union: pure
  talos.sv.symbol.subroutine @packed_union <{name = "packed_union", node_id = 25 : i64, subroutine_kind = 0 : i32, return_variable_symbol = @u, return_variable_path = "u"}> {
    talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 27 : i64, semantic_type = !w}> {
        talos.sv.expression.member_access <{node_id = 28 : i64, referenced_symbol = @a, referenced_path = "a", semantic_type = !w}> attributes {field_ordinal = 0 : i64} {
          talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "u", referenced_symbol = @u, semantic_type = !u}> {}
        }
        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 30 : i64, semantic_type = !w}> {}
      }
    }
    talos.sv.symbol.variable @u <{lifetime = 1 : i32, name = "u", node_id = 31 : i64, semantic_type = !u}> {}
  }

  // CHECK: unpacked_union: pure
  talos.sv.symbol.subroutine @unpacked_union <{name = "unpacked_union", node_id = 32 : i64, subroutine_kind = 0 : i32, return_variable_symbol = @z, return_variable_path = "z"}> {
    talos.sv.statement.expression_statement <{node_id = 33 : i64}> {
      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 34 : i64, semantic_type = !v}> {
        talos.sv.expression.member_access <{node_id = 35 : i64, referenced_symbol = @b, referenced_path = "b", semantic_type = !v}> attributes {field_ordinal = 1 : i64} {
          talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "z", referenced_symbol = @z, semantic_type = !z}> {}
        }
        talos.sv.expression.integer_literal <{constant_value = "0", node_id = 37 : i64, semantic_type = !v}> {}
      }
    }
    talos.sv.symbol.variable @z <{lifetime = 1 : i32, name = "z", node_id = 38 : i64, semantic_type = !z}> {}
  }
}
