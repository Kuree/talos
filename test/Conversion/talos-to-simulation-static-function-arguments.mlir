// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

//   typedef struct packed { bit [7:0] a, b; } pair_t;
//   function void branches(input bit s, output int y);
//     if (s) y = 1; else y = 2;
//   endfunction
//   function void members(input bit s, output pair_t y);
//     y.a = 1; if (s) y.b = 2; else y.b = 3;
//   endfunction
//   function void one_member(output pair_t y); y.a = 1; endfunction
//   function int again(input int n);
//     int d; if (n == 0) return 0; d = again(n - 1); return n;
//   endfunction
// An output that each path writes needs no variable of the design. One that
// keeps a part from the call before does, and so does an input that is read
// after a nested call (IEEE 1800-2023 6.21, 13.4.2).

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NOT: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-NOT: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[Y:.+]] = simulation.context.storage
// CHECK: %[[A:.+]] = simulation.ref.subelement %[[Y]]{{\[\[0\]\]}}
// CHECK: simulation.ref.store %{{.+}} to %[[A]]
// CHECK: %[[OLD:.+]] = simulation.ref.load %[[Y]]
// CHECK: simulation.return %[[OLD]]
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %[[ACTUAL:[^ :]+]]: i32
// CHECK: %[[N:.+]] = simulation.context.storage
// CHECK: simulation.ref.store %[[ACTUAL]] to %[[N]]
// CHECK: simulation.call @unit_3(
// CHECK: %[[LAST:.+]] = simulation.ref.load %[[N]]
// CHECK: simulation.return %[[LAST]]

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.type.type_alias @s5.pair_t <{hierarchical_name = "top.pair_t", name = "pair_t", node_id = 5 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
        talos.sv.symbol.subroutine @s6.branches <{default_lifetime = 1 : i32, hierarchical_name = "top.branches", name = "branches", node_id = 6 : i64, semantic_type = !talos.subroutine<(!bit, !int) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 7 : i64}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.branches.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.branches::@s7.s, semantic_type = !bit}> attributes {is_signed = false} {}
            talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.branches.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.branches::@s8.y, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.branches.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.branches::@s8.y, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s7.s <{direction = 0 : i32, hierarchical_name = "top.branches.s", lifetime = 1 : i32, name = "s", node_id = 17 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s8.y <{direction = 1 : i32, hierarchical_name = "top.branches.y", lifetime = 1 : i32, name = "y", node_id = 18 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s9.members <{default_lifetime = 1 : i32, hierarchical_name = "top.members", name = "members", node_id = 19 : i64, semantic_type = !talos.subroutine<(!bit, !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 20 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 23 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s21::@s22.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 8 : i64} {
                  talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.members.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.members::@s11.y, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                }
                talos.sv.expression.conversion <{node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {folded_constant = "8'd1", is_implicit = true, is_signed = false} {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 27 : i64}> {
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.members.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.members::@s10.s, semantic_type = !bit}> attributes {is_signed = false} {}
              talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 30 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 31 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s21::@s23.b, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "b", packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.members.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.members::@s11.y, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                  }
                  talos.sv.expression.conversion <{node_id = 33 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {folded_constant = "8'd2", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 34 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 37 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s21::@s23.b, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "b", packed_offset = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.members.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.members::@s11.y, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                  }
                  talos.sv.expression.conversion <{node_id = 39 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {folded_constant = "8'd3", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 40 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s10.s <{direction = 0 : i32, hierarchical_name = "top.members.s", lifetime = 1 : i32, name = "s", node_id = 41 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s11.y <{direction = 1 : i32, hierarchical_name = "top.members.y", lifetime = 1 : i32, name = "y", node_id = 42 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
        }
        talos.sv.symbol.subroutine @s12.one_member <{default_lifetime = 1 : i32, hierarchical_name = "top.one_member", name = "one_member", node_id = 43 : i64, semantic_type = !talos.subroutine<(!talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
              talos.sv.expression.member_access <{node_id = 46 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s21::@s22.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 8 : i64} {
                talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.one_member.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.one_member::@s13.y, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
              }
              talos.sv.expression.conversion <{node_id = 48 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {folded_constant = "8'd1", is_implicit = true, is_signed = false} {
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 49 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s13.y <{direction = 1 : i32, hierarchical_name = "top.one_member.y", lifetime = 1 : i32, name = "y", node_id = 50 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
        }
        talos.sv.symbol.subroutine @s14.again <{default_lifetime = 1 : i32, hierarchical_name = "top.again", name = "again", node_id = 51 : i64, return_variable_path = "top.again.again", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s14.again::@s16.again, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 52 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 53 : i64, referenced_path = "top.again.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.again::@s17.d}> {}
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 54 : i64}> {
              talos.sv.expression.binary_op <{node_id = 55 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.again.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.again::@s15.n, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 57 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
              talos.sv.statement.return <{node_id = 58 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 59 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 60 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 61 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.again.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.again::@s17.d, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "again", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 63 : i64, referenced_path = "top.again", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.again, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                  talos.sv.expression.binary_op <{node_id = 64 : i64, operator_kind = 1 : i32, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.again.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.again::@s15.n, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 66 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.statement.return <{node_id = 67 : i64}> {
              talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.again.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.again::@s15.n, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s15.n <{direction = 0 : i32, hierarchical_name = "top.again.n", lifetime = 1 : i32, name = "n", node_id = 69 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s16.again <{hierarchical_name = "top.again.again", is_compiler_generated, lifetime = 1 : i32, name = "again", node_id = 70 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s17.d <{hierarchical_name = "top.again.d", lifetime = 1 : i32, name = "d", node_id = 71 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.variable @s18.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 72 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s19.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 73 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
        talos.sv.symbol.procedural_block @s20 <{hierarchical_name = "top", node_id = 74 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 75 : i64}> {
            talos.sv.statement.list <{node_id = 76 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 77 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "branches", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 78 : i64, referenced_path = "top.branches", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.branches, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 79 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 80 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 81 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18.i, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.empty_argument <{node_id = 83 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 84 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "members", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 85 : i64, referenced_path = "top.members", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.members, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 86 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 87 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 88 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s19.p, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                    talos.sv.expression.empty_argument <{node_id = 90 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 91 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "one_member", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 92 : i64, referenced_path = "top.one_member", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.one_member, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 93 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s19.p, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                    talos.sv.expression.empty_argument <{node_id = 95 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.pair_t], path = array<i64>}]} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 96 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 97 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 98 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "again", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 99 : i64, referenced_path = "top.again", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.again, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 100 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
          }
        }
        talos.sv.type.packed_struct_type @s21 <{hierarchical_name = "top", node_id = 101 : i64, semantic_type = !talos.source_aggregate<"top", true, false, false, false, false, false, 16, 16, 16, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 8 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<7 : 0 x !bit>}]>}> {
          talos.sv.symbol.field @s22.a <{bit_offset = 8 : i64, field_index = 0 : i64, hierarchical_name = "top.a", name = "a", node_id = 102 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> {}
          talos.sv.symbol.field @s23.b <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.b", name = "b", node_id = 103 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> {}
        }
      }
    }
  }
}

