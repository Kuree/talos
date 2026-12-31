// RUN: talos-opt %s --lower-talos-to-sim=opt-level=1 | FileCheck %s
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s --check-prefix=O0

// O0-LABEL: simulation.func private @unit_0(
// O0: simulation.context.storage
// O0-LABEL: simulation.func private @unit_1(
// O0: simulation.context.storage
// O0-LABEL: simulation.func private @unit_2(

//   typedef struct { bit [7:0] a; real r; } pair_t;
//   function void members(input bit s, output pair_t y);
//     y.a = s; y.r = 0.5;
//   endfunction
//   function void elements(input bit s, output pair_t y [2]);
//     y[0].a = s; y[0].r = 0.5; y[1].a = s; y[1].r = 1.5;
//   endfunction
//   function void one_member(input bit s, output pair_t y);
//     y.a = s;
//   endfunction
// The bits between a and r hold no data, so a call that writes both members
// leaves nothing from the call before (IEEE 1800-2023 7.2.1, 13.4.2).

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NOT: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-NOT: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.context.storage

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.type.type_alias @s5.pair_t <{hierarchical_name = "top.pair_t", name = "pair_t", node_id = 5 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
        talos.sv.symbol.subroutine @s6.members <{default_lifetime = 1 : i32, hierarchical_name = "top.members", name = "members", node_id = 6 : i64, semantic_type = !talos.subroutine<(!bit, !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 7 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 10 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18::@s19.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 0 : i64} {
                  talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.members.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.members::@s8.y, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                }
                talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.members.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.members::@s7.s, semantic_type = !bit}> attributes {is_signed = false} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !talos.real}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 16 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18::@s20.r, semantic_type = !talos.real}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "r", packed_offset = 8 : i64} {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.members.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.members::@s8.y, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                }
                talos.sv.expression.real_literal <{constant_value = "0.5", node_id = 18 : i64, semantic_type = !talos.real}> attributes {is_signed = false, real_literal_spelling = "0.5"} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s7.s <{direction = 0 : i32, hierarchical_name = "top.members.s", lifetime = 1 : i32, name = "s", node_id = 19 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s8.y <{direction = 1 : i32, hierarchical_name = "top.members.y", lifetime = 1 : i32, name = "y", node_id = 20 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
        }
        talos.sv.symbol.subroutine @s9.elements <{default_lifetime = 1 : i32, hierarchical_name = "top.elements", name = "elements", node_id = 21 : i64, semantic_type = !talos.subroutine<(!bit, !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 22 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 25 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18::@s19.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 26 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.elements.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.elements::@s11.y, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64: 0>}]} {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 28 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
                talos.sv.expression.conversion <{node_id = 29 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.elements.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.elements::@s10.s, semantic_type = !bit}> attributes {is_signed = false} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !talos.real}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 33 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18::@s20.r, semantic_type = !talos.real}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "r", packed_offset = 8 : i64} {
                  talos.sv.expression.element_select <{node_id = 34 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.elements.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.elements::@s11.y, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64: 0>}]} {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
                talos.sv.expression.real_literal <{constant_value = "0.5", node_id = 37 : i64, semantic_type = !talos.real}> attributes {is_signed = false, real_literal_spelling = "0.5"} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 38 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 40 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18::@s19.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 0 : i64} {
                  talos.sv.expression.element_select <{node_id = 41 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.elements.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.elements::@s11.y, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64: 0>}]} {}
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 43 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
                talos.sv.expression.conversion <{node_id = 44 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.elements.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.elements::@s10.s, semantic_type = !bit}> attributes {is_signed = false} {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 46 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !talos.real}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 48 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18::@s20.r, semantic_type = !talos.real}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "r", packed_offset = 8 : i64} {
                  talos.sv.expression.element_select <{node_id = 49 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.elements.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.elements::@s11.y, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64: 0>}]} {}
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 51 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
                talos.sv.expression.real_literal <{constant_value = "1.5", node_id = 52 : i64, semantic_type = !talos.real}> attributes {is_signed = false, real_literal_spelling = "1.5"} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s10.s <{direction = 0 : i32, hierarchical_name = "top.elements.s", lifetime = 1 : i32, name = "s", node_id = 53 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s11.y <{direction = 1 : i32, hierarchical_name = "top.elements.y", lifetime = 1 : i32, name = "y", node_id = 54 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64: 0>}]} {}
        }
        talos.sv.symbol.subroutine @s12.one_member <{default_lifetime = 1 : i32, hierarchical_name = "top.one_member", name = "one_member", node_id = 55 : i64, semantic_type = !talos.subroutine<(!bit, !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 56 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 57 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
              talos.sv.expression.member_access <{node_id = 58 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18::@s19.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.one_member.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.one_member::@s14.y, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
              }
              talos.sv.expression.conversion <{node_id = 60 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.one_member.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.one_member::@s13.s, semantic_type = !bit}> attributes {is_signed = false} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s13.s <{direction = 0 : i32, hierarchical_name = "top.one_member.s", lifetime = 1 : i32, name = "s", node_id = 62 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s14.y <{direction = 1 : i32, hierarchical_name = "top.one_member.y", lifetime = 1 : i32, name = "y", node_id = 63 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
        }
        talos.sv.symbol.variable @s15.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 64 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
        talos.sv.symbol.variable @s16.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 65 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64: 0>}]} {}
        talos.sv.symbol.procedural_block @s17 <{hierarchical_name = "top", node_id = 66 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 67 : i64}> {
            talos.sv.statement.list <{node_id = 68 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 69 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "members", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 70 : i64, referenced_path = "top.members", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.members, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 71 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 72 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 73 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.a, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                    talos.sv.expression.empty_argument <{node_id = 75 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 76 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "elements", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 77 : i64, referenced_path = "top.elements", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.elements, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 78 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 79 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 80 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64: 0>}]} {
                    talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16.b, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64: 0>}]} {}
                    talos.sv.expression.empty_argument <{node_id = 82 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64: 0>}]} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 83 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "one_member", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 84 : i64, referenced_path = "top.one_member", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.one_member, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 85 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 86 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 87 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.a, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                    talos.sv.expression.empty_argument <{node_id = 89 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                  }
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s18 <{hierarchical_name = "top", node_id = 90 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 72, 72, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "r", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> {
          talos.sv.symbol.field @s19.a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.a", name = "a", node_id = 91 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> {}
          talos.sv.symbol.field @s20.r <{bit_offset = 8 : i64, field_index = 1 : i64, hierarchical_name = "top.r", name = "r", node_id = 92 : i64, semantic_type = !talos.real}> {}
        }
      }
    }
  }
}

