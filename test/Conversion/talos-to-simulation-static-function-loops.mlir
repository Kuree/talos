// RUN: talos-opt %s --lower-talos-to-sim=opt-level=1 | FileCheck %s
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s --check-prefix=O0

//   function void each_bit(input bit s, output bit [16383:0] y);
//     for (int i = 0; i < 16384; i++) y[i] = s;
//   endfunction
//   function void rows(input bit s, output bit [3:0] y [2]);
//     foreach (y[i]) for (int j = 3; j >= 0; j -= 1) if (s) y[i][j] = 1; else y[i][j] = 0;
//   endfunction
//   function void parts(input bit s, output bit [7:0] y);
//     for (int j = 0; j < 2; j++) y[j * 4 +: 4] = s;
//   endfunction
//   function void seven_bits(input bit s, output bit [7:0] y);
//     for (int i = 0; i < 7; i++) y[i] = s;
//   endfunction
//   function void one_branch(input bit s, output bit [7:0] y);
//     for (int i = 0; i < 8; i++) if (s) y[i] = 1;
//   endfunction
//   function void two_steps(input bit s, output bit [7:0] y);
//     for (int i = 0; i < 8; i++) begin y[i] = s; i++; end
//   endfunction
// Only each_bit and parts write a contiguous range covering the output
// with a single counted for-loop (IEEE 1800-2023 12.7.1, 13.4.2).
// At -O0 even these loops store directly through a reference.

// O0-LABEL: simulation.func private @unit_0(
// O0: simulation.context.storage
// O0-LABEL: simulation.func private @unit_1(
// O0-LABEL: simulation.func private @unit_2(
// O0: simulation.context.storage
// O0-LABEL: simulation.func private @unit_3(

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NOT: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-NOT: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: simulation.context.storage

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.subroutine @s5.each_bit <{default_lifetime = 1 : i32, hierarchical_name = "top.each_bit", name = "each_bit", node_id = 5 : i64, semantic_type = !talos.subroutine<(!bit, !talos.ranged_packed_array<16383 : 0 x !bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s5.each_bit::@s8, is_implicit_loop_scope, node_id = 6 : i64}> {
            talos.sv.statement.list <{node_id = 7 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 8 : i64, referenced_path = "top.each_bit.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.each_bit::@s8::@s9.i}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 9 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 10 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.each_bit.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.each_bit::@s8::@s9.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "16384", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 13 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.each_bit.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.each_bit::@s8::@s9.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                    talos.sv.expression.element_select <{node_id = 17 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.each_bit.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.each_bit::@s7.y, semantic_type = !talos.ranged_packed_array<16383 : 0 x !bit>}> attributes {is_signed = false} {}
                      talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.each_bit.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.each_bit::@s8::@s9.i, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.each_bit.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.each_bit::@s6.s, semantic_type = !bit}> attributes {is_signed = false} {}
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s6.s <{direction = 0 : i32, hierarchical_name = "top.each_bit.s", lifetime = 1 : i32, name = "s", node_id = 21 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s7.y <{direction = 1 : i32, hierarchical_name = "top.each_bit.y", lifetime = 1 : i32, name = "y", node_id = 22 : i64, semantic_type = !talos.ranged_packed_array<16383 : 0 x !bit>}> {}
          talos.sv.symbol.statement_block @s8 <{block_kind = 0 : i32, hierarchical_name = "top.each_bit", node_id = 23 : i64}> {
            talos.sv.symbol.variable @s9.i <{hierarchical_name = "top.each_bit.i", name = "i", node_id = 24 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.subroutine @s10.rows <{default_lifetime = 1 : i32, hierarchical_name = "top.rows", name = "rows", node_id = 26 : i64, semantic_type = !talos.subroutine<(!bit, !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !bit>>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s12, is_implicit_loop_scope, node_id = 27 : i64}> {
            talos.sv.statement.foreach_loop <{loop_dimensions = [{has_iterator = true, has_static_range = true, iterator_path = "top.rows.i", iterator_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s12::@s11.i, iterator_type = !int, left = 0 : i64, right = 1 : i64}], node_id = 28 : i64}> {
              talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.rows.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s14.y, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !bit>>}> attributes {is_signed = false} {}
              talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s12::@s15, is_implicit_loop_scope, node_id = 30 : i64}> {
                talos.sv.statement.list <{node_id = 31 : i64}> {
                  talos.sv.statement.variable_declaration <{node_id = 32 : i64, referenced_path = "top.rows.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s12::@s15::@s16.j}> {}
                  talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 33 : i64, step_count = 1 : i64}> {
                    talos.sv.expression.binary_op <{node_id = 34 : i64, operator_kind = 13 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.rows.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s12::@s15::@s16.j, semantic_type = !int}> attributes {is_signed = true} {}
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, operator_kind = 1 : i32, semantic_type = !int}> attributes {is_signed = true} {
                      talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.rows.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s12::@s15::@s16.j, semantic_type = !int}> attributes {is_signed = true} {}
                      talos.sv.expression.binary_op <{node_id = 39 : i64, operator_kind = 1 : i32, semantic_type = !int}> attributes {is_signed = true} {
                        talos.sv.expression.l_value_reference <{node_id = 40 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                        talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 41 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                    }
                    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 42 : i64}> {
                      talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.rows.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s13.s, semantic_type = !bit}> attributes {is_signed = false} {}
                      talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
                        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                          talos.sv.expression.element_select <{node_id = 46 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                            talos.sv.expression.element_select <{node_id = 47 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> attributes {is_signed = false} {
                              talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.rows.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s14.y, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !bit>>}> attributes {is_signed = false} {}
                              talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.rows.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s12::@s11.i, semantic_type = !int}> attributes {is_signed = true} {}
                            }
                            talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.rows.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s12::@s15::@s16.j, semantic_type = !int}> attributes {is_signed = true} {}
                          }
                          talos.sv.expression.conversion <{node_id = 51 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 52 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                          }
                        }
                      }
                      talos.sv.statement.expression_statement <{node_id = 53 : i64}> {
                        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 54 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                          talos.sv.expression.element_select <{node_id = 55 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                            talos.sv.expression.element_select <{node_id = 56 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> attributes {is_signed = false} {
                              talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.rows.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s14.y, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !bit>>}> attributes {is_signed = false} {}
                              talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.rows.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s12::@s11.i, semantic_type = !int}> attributes {is_signed = true} {}
                            }
                            talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.rows.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows::@s12::@s15::@s16.j, semantic_type = !int}> attributes {is_signed = true} {}
                          }
                          talos.sv.expression.conversion <{node_id = 60 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                            talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 61 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                          }
                        }
                      }
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s13.s <{direction = 0 : i32, hierarchical_name = "top.rows.s", lifetime = 1 : i32, name = "s", node_id = 62 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s14.y <{direction = 1 : i32, hierarchical_name = "top.rows.y", lifetime = 1 : i32, name = "y", node_id = 63 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !bit>>}> {}
          talos.sv.symbol.statement_block @s12 <{block_kind = 0 : i32, hierarchical_name = "top.rows", node_id = 64 : i64}> {
            talos.sv.symbol.iterator @s11.i <{array_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !bit>>, hierarchical_name = "top.rows.i", index_method_name = "", is_const, name = "i", node_id = 65 : i64, semantic_type = !int}> {}
            talos.sv.symbol.statement_block @s15 <{block_kind = 0 : i32, hierarchical_name = "top.rows", node_id = 66 : i64}> {
              talos.sv.symbol.variable @s16.j <{hierarchical_name = "top.rows.j", name = "j", node_id = 67 : i64, semantic_type = !int}> {
                talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 68 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
        }
        talos.sv.symbol.subroutine @s17.parts <{default_lifetime = 1 : i32, hierarchical_name = "top.parts", name = "parts", node_id = 69 : i64, semantic_type = !talos.subroutine<(!bit, !talos.ranged_packed_array<7 : 0 x !bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s17.parts::@s20, is_implicit_loop_scope, node_id = 70 : i64}> {
            talos.sv.statement.list <{node_id = 71 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 72 : i64, referenced_path = "top.parts.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.parts::@s20::@s21.j}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 73 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 74 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.parts.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.parts::@s20::@s21.j, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 76 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 77 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 78 : i64, referenced_path = "top.parts.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.parts::@s20::@s21.j, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.expression_statement <{node_id = 79 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 80 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> attributes {is_signed = false} {
                    talos.sv.expression.range_select <{node_id = 81 : i64, selection_kind = 1 : i32, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "top.parts.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.parts::@s19.y, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                      talos.sv.expression.binary_op <{node_id = 83 : i64, operator_kind = 2 : i32, semantic_type = !int}> attributes {is_signed = true} {
                        talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "top.parts.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.parts::@s20::@s21.j, semantic_type = !int}> attributes {is_signed = true} {}
                        talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 85 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 86 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                    talos.sv.expression.conversion <{node_id = 87 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "top.parts.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.parts::@s18.s, semantic_type = !bit}> attributes {is_signed = false} {}
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s18.s <{direction = 0 : i32, hierarchical_name = "top.parts.s", lifetime = 1 : i32, name = "s", node_id = 89 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s19.y <{direction = 1 : i32, hierarchical_name = "top.parts.y", lifetime = 1 : i32, name = "y", node_id = 90 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> {}
          talos.sv.symbol.statement_block @s20 <{block_kind = 0 : i32, hierarchical_name = "top.parts", node_id = 91 : i64}> {
            talos.sv.symbol.variable @s21.j <{hierarchical_name = "top.parts.j", name = "j", node_id = 92 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 93 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.subroutine @s22.seven_bits <{default_lifetime = 1 : i32, hierarchical_name = "top.seven_bits", name = "seven_bits", node_id = 94 : i64, semantic_type = !talos.subroutine<(!bit, !talos.ranged_packed_array<7 : 0 x !bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s22.seven_bits::@s25, is_implicit_loop_scope, node_id = 95 : i64}> {
            talos.sv.statement.list <{node_id = 96 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 97 : i64, referenced_path = "top.seven_bits.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.seven_bits::@s25::@s26.i}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 98 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 99 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 100 : i64, referenced_path = "top.seven_bits.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.seven_bits::@s25::@s26.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 101 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 102 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.seven_bits.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.seven_bits::@s25::@s26.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.expression_statement <{node_id = 104 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 105 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                    talos.sv.expression.element_select <{node_id = 106 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 107 : i64, referenced_path = "top.seven_bits.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.seven_bits::@s24.y, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                      talos.sv.expression.named_value <{node_id = 108 : i64, referenced_path = "top.seven_bits.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.seven_bits::@s25::@s26.i, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                    talos.sv.expression.named_value <{node_id = 109 : i64, referenced_path = "top.seven_bits.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.seven_bits::@s23.s, semantic_type = !bit}> attributes {is_signed = false} {}
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s23.s <{direction = 0 : i32, hierarchical_name = "top.seven_bits.s", lifetime = 1 : i32, name = "s", node_id = 110 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s24.y <{direction = 1 : i32, hierarchical_name = "top.seven_bits.y", lifetime = 1 : i32, name = "y", node_id = 111 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> {}
          talos.sv.symbol.statement_block @s25 <{block_kind = 0 : i32, hierarchical_name = "top.seven_bits", node_id = 112 : i64}> {
            talos.sv.symbol.variable @s26.i <{hierarchical_name = "top.seven_bits.i", name = "i", node_id = 113 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 114 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.subroutine @s27.one_branch <{default_lifetime = 1 : i32, hierarchical_name = "top.one_branch", name = "one_branch", node_id = 115 : i64, semantic_type = !talos.subroutine<(!bit, !talos.ranged_packed_array<7 : 0 x !bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s27.one_branch::@s30, is_implicit_loop_scope, node_id = 116 : i64}> {
            talos.sv.statement.list <{node_id = 117 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 118 : i64, referenced_path = "top.one_branch.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.one_branch::@s30::@s31.i}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 119 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 120 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 121 : i64, referenced_path = "top.one_branch.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.one_branch::@s30::@s31.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "8", is_declared_unsized = true, node_id = 122 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 123 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 124 : i64, referenced_path = "top.one_branch.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.one_branch::@s30::@s31.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 125 : i64}> {
                  talos.sv.expression.named_value <{node_id = 126 : i64, referenced_path = "top.one_branch.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.one_branch::@s28.s, semantic_type = !bit}> attributes {is_signed = false} {}
                  talos.sv.statement.expression_statement <{node_id = 127 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 128 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                      talos.sv.expression.element_select <{node_id = 129 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 130 : i64, referenced_path = "top.one_branch.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.one_branch::@s29.y, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                        talos.sv.expression.named_value <{node_id = 131 : i64, referenced_path = "top.one_branch.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.one_branch::@s30::@s31.i, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.expression.conversion <{node_id = 132 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                        talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 133 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s28.s <{direction = 0 : i32, hierarchical_name = "top.one_branch.s", lifetime = 1 : i32, name = "s", node_id = 134 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s29.y <{direction = 1 : i32, hierarchical_name = "top.one_branch.y", lifetime = 1 : i32, name = "y", node_id = 135 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> {}
          talos.sv.symbol.statement_block @s30 <{block_kind = 0 : i32, hierarchical_name = "top.one_branch", node_id = 136 : i64}> {
            talos.sv.symbol.variable @s31.i <{hierarchical_name = "top.one_branch.i", name = "i", node_id = 137 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 138 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.subroutine @s32.two_steps <{default_lifetime = 1 : i32, hierarchical_name = "top.two_steps", name = "two_steps", node_id = 139 : i64, semantic_type = !talos.subroutine<(!bit, !talos.ranged_packed_array<7 : 0 x !bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s32.two_steps::@s35, is_implicit_loop_scope, node_id = 140 : i64}> {
            talos.sv.statement.list <{node_id = 141 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 142 : i64, referenced_path = "top.two_steps.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.two_steps::@s35::@s36.i}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 143 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 144 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 145 : i64, referenced_path = "top.two_steps.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.two_steps::@s35::@s36.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "8", is_declared_unsized = true, node_id = 146 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 147 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 148 : i64, referenced_path = "top.two_steps.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.two_steps::@s35::@s36.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.block <{node_id = 149 : i64}> {
                  talos.sv.statement.list <{node_id = 150 : i64}> {
                    talos.sv.statement.expression_statement <{node_id = 151 : i64}> {
                      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 152 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                        talos.sv.expression.element_select <{node_id = 153 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                          talos.sv.expression.named_value <{node_id = 154 : i64, referenced_path = "top.two_steps.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.two_steps::@s34.y, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                          talos.sv.expression.named_value <{node_id = 155 : i64, referenced_path = "top.two_steps.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.two_steps::@s35::@s36.i, semantic_type = !int}> attributes {is_signed = true} {}
                        }
                        talos.sv.expression.named_value <{node_id = 156 : i64, referenced_path = "top.two_steps.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.two_steps::@s33.s, semantic_type = !bit}> attributes {is_signed = false} {}
                      }
                    }
                    talos.sv.statement.expression_statement <{node_id = 157 : i64}> {
                      talos.sv.expression.unary_op <{node_id = 158 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                        talos.sv.expression.named_value <{node_id = 159 : i64, referenced_path = "top.two_steps.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.two_steps::@s35::@s36.i, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s33.s <{direction = 0 : i32, hierarchical_name = "top.two_steps.s", lifetime = 1 : i32, name = "s", node_id = 160 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s34.y <{direction = 1 : i32, hierarchical_name = "top.two_steps.y", lifetime = 1 : i32, name = "y", node_id = 161 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> {}
          talos.sv.symbol.statement_block @s35 <{block_kind = 0 : i32, hierarchical_name = "top.two_steps", node_id = 162 : i64}> {
            talos.sv.symbol.variable @s36.i <{hierarchical_name = "top.two_steps.i", name = "i", node_id = 163 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 164 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.variable @wide <{hierarchical_name = "top.wide", lifetime = 1 : i32, name = "wide", node_id = 220 : i64, semantic_type = !talos.ranged_packed_array<16383 : 0 x !bit>}> {}
        talos.sv.symbol.variable @s37.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 165 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> {}
        talos.sv.symbol.variable @s38.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 166 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !bit>>}> {}
        talos.sv.symbol.procedural_block @s39 <{hierarchical_name = "top", node_id = 167 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 168 : i64}> {
            talos.sv.statement.list <{node_id = 169 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 170 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "each_bit", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 171 : i64, referenced_path = "top.each_bit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.each_bit, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 172 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 173 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 174 : i64, semantic_type = !talos.ranged_packed_array<16383 : 0 x !bit>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 175 : i64, referenced_path = "top.wide", referenced_symbol = @s1.$root::@s3.top::@s4.top::@wide, semantic_type = !talos.ranged_packed_array<16383 : 0 x !bit>}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 176 : i64, semantic_type = !talos.ranged_packed_array<16383 : 0 x !bit>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 177 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rows", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 178 : i64, referenced_path = "top.rows", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.rows, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 179 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 180 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 181 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !bit>>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 182 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s38.b, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !bit>>}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 183 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !bit>>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 184 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "parts", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 185 : i64, referenced_path = "top.parts", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.parts, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 186 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 187 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 188 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 189 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 190 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 191 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "seven_bits", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 192 : i64, referenced_path = "top.seven_bits", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.seven_bits, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 193 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 194 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 195 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 196 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 197 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 198 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "one_branch", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 199 : i64, referenced_path = "top.one_branch", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.one_branch, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 200 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 201 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 202 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 203 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 204 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 205 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "two_steps", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 206 : i64, referenced_path = "top.two_steps", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.two_steps, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 207 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 208 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 209 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 210 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                    talos.sv.expression.empty_argument <{node_id = 211 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}

