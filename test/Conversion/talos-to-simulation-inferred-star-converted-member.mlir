// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s

// @* waits for the whole variable that holds a union, also when the only read
// goes through a member that converts the bits (IEEE 1800-2023 7.3.1, 9.4.2.2).
// Covers unpacked array (a), packed struct (p), unpacked struct (s), and queue (q).
// CHECK: {{^}}@* {t.a, t.p, t.q, t.s}{{$}}

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!b130 = !talos.ranged_packed_array<129 : 0 x !bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!l130 = !talos.ranged_packed_array<129 : 0 x !logic>
!union = !talos.source_aggregate<"t", true, true, false, false, true, false, 130, 130, 130, 0, [{name = "c", ordinal = 0 : i32, packed_offset = 0 : i64, type = !b130}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l130}]>
!array = !talos.ranged_unpacked_array<0 : 1 x !union>
!packed = !talos.source_aggregate<"t", true, false, false, false, true, false, 131, 131, 131, 0, [{name = "h", ordinal = 0 : i32, packed_offset = 130 : i64, type = !logic}, {name = "u", ordinal = 1 : i32, packed_offset = 0 : i64, type = !union}]>
!int = !talos.integral<32, true, false, 31 : 0, int>
!struct = !talos.source_aggregate<"t", false, false, false, false, false, false, 0, 162, 162, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, type = !int}, {name = "u", ordinal = 1 : i32, packed_offset = 0 : i64, type = !union}]>
!queue = !talos.queue<!union, 0>

talos.sv.symbol.root @r <{node_id = 1 : i64}> {
  talos.sv.symbol.instance @t <{name = "t", node_id = 2 : i64}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 3 : i64}> {
      talos.sv.symbol.variable @a <{hierarchical_name = "t.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !array}> {}
      talos.sv.symbol.variable @p <{hierarchical_name = "t.p", lifetime = 1 : i32, name = "p", node_id = 5 : i64, semantic_type = !packed}> {}
      talos.sv.symbol.variable @s <{hierarchical_name = "t.s", lifetime = 1 : i32, name = "s", node_id = 6 : i64, semantic_type = !struct}> {}
      talos.sv.symbol.variable @q <{hierarchical_name = "t.q", lifetime = 1 : i32, name = "q", node_id = 7 : i64, semantic_type = !queue}> {}
      talos.sv.symbol.variable @o <{hierarchical_name = "t.o", lifetime = 1 : i32, name = "o", node_id = 8 : i64, semantic_type = !bit}> {}
      talos.sv.symbol.procedural_block @pb <{hierarchical_name = "t", node_id = 9 : i64, procedure_kind = 2 : i32}> {
        talos.sv.statement.timed <{node_id = 10 : i64}> {
          talos.sv.timing.implicit_event <{node_id = 11 : i64}> {}
          talos.sv.statement.list <{node_id = 12 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 16 : i64, semantic_type = !bit}> {
                  talos.sv.expression.member_access <{node_id = 17 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@tu::@fc, semantic_type = !b130}> attributes {field_ordinal = 0 : i64, member_name = "c", packed_offset = 0 : i64} {
                    talos.sv.expression.element_select <{node_id = 18 : i64, semantic_type = !union}> {
                      talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !array}> {}
                      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 20 : i64, semantic_type = !int}> {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", node_id = 21 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 25 : i64, semantic_type = !bit}> {
                  talos.sv.expression.member_access <{node_id = 26 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@tu::@fc, semantic_type = !b130}> attributes {field_ordinal = 0 : i64, member_name = "c", packed_offset = 0 : i64} {
                    talos.sv.expression.member_access <{node_id = 27 : i64, referenced_path = "t.u", referenced_symbol = @r::@t::@b::@tp::@fpu, semantic_type = !union}> attributes {field_ordinal = 1 : i64, member_name = "u", packed_offset = 0 : i64} {
                      talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "t.p", referenced_symbol = @r::@t::@b::@p, semantic_type = !packed}> {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", node_id = 29 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !bit}> {
                  talos.sv.expression.member_access <{node_id = 34 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@tu::@fc, semantic_type = !b130}> attributes {field_ordinal = 0 : i64, member_name = "c", packed_offset = 0 : i64} {
                    talos.sv.expression.member_access <{node_id = 35 : i64, referenced_path = "t.u", referenced_symbol = @r::@t::@b::@ts::@fsu, semantic_type = !union}> attributes {field_ordinal = 1 : i64, member_name = "u", packed_offset = 32 : i64} {
                      talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "t.s", referenced_symbol = @r::@t::@b::@s, semantic_type = !struct}> {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", node_id = 37 : i64, semantic_type = !int}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 38 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 41 : i64, semantic_type = !bit}> {
                  talos.sv.expression.member_access <{node_id = 42 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@tu::@fc, semantic_type = !b130}> attributes {field_ordinal = 0 : i64, member_name = "c", packed_offset = 0 : i64} {
                    talos.sv.expression.element_select <{node_id = 43 : i64, semantic_type = !union}> {
                      talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "t.q", referenced_symbol = @r::@t::@b::@q, semantic_type = !queue}> {}
                      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 45 : i64, semantic_type = !int}> {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", node_id = 46 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
      }
      talos.sv.type.packed_union_type @tu <{node_id = 50 : i64, semantic_type = !union}> {
        talos.sv.symbol.field @fc <{bit_offset = 0 : i64, field_index = 0 : i64, name = "c", node_id = 51 : i64, semantic_type = !b130}> {}
        talos.sv.symbol.field @fr <{bit_offset = 0 : i64, field_index = 1 : i64, name = "r", node_id = 52 : i64, semantic_type = !l130}> {}
      }
      talos.sv.type.packed_struct_type @tp <{node_id = 53 : i64, semantic_type = !packed}> {
        talos.sv.symbol.field @fh <{bit_offset = 130 : i64, field_index = 0 : i64, name = "h", node_id = 54 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.field @fpu <{bit_offset = 0 : i64, field_index = 1 : i64, name = "u", node_id = 55 : i64, semantic_type = !union}> {}
      }
      talos.sv.type.unpacked_struct_type @ts <{node_id = 56 : i64, semantic_type = !struct}> {
        talos.sv.symbol.field @fk <{bit_offset = 0 : i64, field_index = 0 : i64, name = "k", node_id = 57 : i64, semantic_type = !int}> {}
        talos.sv.symbol.field @fsu <{bit_offset = 32 : i64, field_index = 1 : i64, name = "u", node_id = 58 : i64, semantic_type = !union}> {}
      }
    }
  }
}
