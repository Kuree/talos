// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s

// @* waits for the whole variable that holds a union, also when the only read
// goes through a member that converts the bits (IEEE 1800-2023 7.3.1, 9.4.2.2).
//   always @* b = a[0].c[7];    // unpacked array of packed unions
//   always @* b = p.u.c[7];     // packed struct
//   always @* b = s.u.c[7];     // unpacked struct
//   always @* b = q[0].c[7];    // queue
// CHECK: @* {top.a}
// CHECK-NEXT: @* {top.p}
// CHECK-NEXT: @* {top.s}
// CHECK-NEXT: @* {top.q}

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!b130 = !talos.ranged_packed_array<129 : 0 x !bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!l130 = !talos.ranged_packed_array<129 : 0 x !logic>
!union = !talos.source_aggregate<"top", true, true, false, false, true, false, 130, 130, 130, 0, [{name = "c", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !b130}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !l130}]>
!array = !talos.ranged_unpacked_array<0 : 1 x !union>
!packed = !talos.source_aggregate<"top", true, false, false, false, true, false, 131, 131, 131, 0, [{name = "h", ordinal = 0 : i32, packed_offset = 130 : i64, rand_mode = 0 : i32, type = !logic}, {name = "u", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !union}]>
!int = !talos.integral<32, true, false, 31 : 0, int>
!struct = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 162, 162, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "u", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !union}]>
!queue = !talos.queue<!union, 0>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s8.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 8 : i64, semantic_type = !array}> {}
        talos.sv.symbol.variable @s9.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 9 : i64, semantic_type = !packed}> {}
        talos.sv.symbol.variable @s10.s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 10 : i64, semantic_type = !struct}> {}
        talos.sv.symbol.variable @s11.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 11 : i64, semantic_type = !queue}> {}
        talos.sv.symbol.variable @s12.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 12 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 14 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 15 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.b, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 19 : i64, semantic_type = !bit}> {
                  talos.sv.expression.member_access <{node_id = 20 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17::@s18.c, semantic_type = !b130}> attributes {field_ordinal = 0 : i64, member_name = "c", packed_offset = 0 : i64} {
                    talos.sv.expression.element_select <{node_id = 21 : i64, semantic_type = !union}> {
                      talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !array}> {}
                      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 23 : i64, semantic_type = !int}> {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", node_id = 24 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 25 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 26 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 27 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 28 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.b, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 31 : i64, semantic_type = !bit}> {
                  talos.sv.expression.member_access <{node_id = 32 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17::@s18.c, semantic_type = !b130}> attributes {field_ordinal = 0 : i64, member_name = "c", packed_offset = 0 : i64} {
                    talos.sv.expression.member_access <{node_id = 33 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20::@s22.u, semantic_type = !union}> attributes {field_ordinal = 1 : i64, member_name = "u", packed_offset = 0 : i64} {
                      talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.p, semantic_type = !packed}> {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", node_id = 35 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 36 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 37 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 38 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 40 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.b, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 42 : i64, semantic_type = !bit}> {
                  talos.sv.expression.member_access <{node_id = 43 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17::@s18.c, semantic_type = !b130}> attributes {field_ordinal = 0 : i64, member_name = "c", packed_offset = 0 : i64} {
                    talos.sv.expression.member_access <{node_id = 44 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23::@s25.u, semantic_type = !union}> attributes {field_ordinal = 1 : i64, member_name = "u", packed_offset = 32 : i64} {
                      talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.s, semantic_type = !struct}> {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", node_id = 46 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 47 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 48 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 49 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.b, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 53 : i64, semantic_type = !bit}> {
                  talos.sv.expression.member_access <{node_id = 54 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17::@s18.c, semantic_type = !b130}> attributes {field_ordinal = 0 : i64, member_name = "c", packed_offset = 0 : i64} {
                    talos.sv.expression.element_select <{node_id = 55 : i64, semantic_type = !union}> {
                      talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.q, semantic_type = !queue}> {}
                      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 57 : i64, semantic_type = !int}> {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", node_id = 58 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
        talos.sv.type.packed_union_type @s17 <{hierarchical_name = "top", node_id = 59 : i64, semantic_type = !union}> {
          talos.sv.symbol.field @s18.c <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.c", name = "c", node_id = 60 : i64, semantic_type = !b130}> {}
          talos.sv.symbol.field @s19.r <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.r", name = "r", node_id = 61 : i64, semantic_type = !l130}> {}
        }
        talos.sv.type.packed_struct_type @s20 <{hierarchical_name = "top", node_id = 62 : i64, semantic_type = !packed}> {
          talos.sv.symbol.field @s21.h <{bit_offset = 130 : i64, field_index = 0 : i64, hierarchical_name = "top.h", name = "h", node_id = 63 : i64, semantic_type = !logic}> {}
          talos.sv.symbol.field @s22.u <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.u", name = "u", node_id = 64 : i64, semantic_type = !union}> {}
        }
        talos.sv.type.unpacked_struct_type @s23 <{hierarchical_name = "top", node_id = 65 : i64, semantic_type = !struct}> {
          talos.sv.symbol.field @s24.k <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.k", name = "k", node_id = 66 : i64, semantic_type = !int}> {}
          talos.sv.symbol.field @s25.u <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.u", name = "u", node_id = 67 : i64, semantic_type = !union}> {}
        }
      }
    }
  }
}
