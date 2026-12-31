// RUN: talos-opt %s --lower-talos-to-sim=opt-level=1 | FileCheck %s

// A static output argument written completely by a nest of plain counted for
// loops, or by a counted for loop whose counter is only read (including as an
// input argument of a call), needs no persistent storage copy (IEEE 1800-2023
// 12.7.1, 13.4.2, 13.5.1, 13.5.2). A ref or inout argument, a gap in the loop
// nest, or branches that traverse the nest in opposite orders still retain the
// earlier value.

// unit_0: inv(input bit [7:0] v, input int k)
// unit_1: bump_ref(ref int k)
// unit_2: bump_inout(inout int k)

// unit_3: nested 2D (ascending outer x descending inner) writes all 16 bits.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-NOT: simulation.context.storage
// unit_4: nested 2D linear index 4*i + j writes all 16 bits.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-NOT: simulation.context.storage
// unit_5: counter passed as input argument to inv(a, i) writes all 8 bits.
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK-NOT: simulation.context.storage
// unit_6: counter passed as ref argument must retain storage.
// CHECK-LABEL: simulation.func private @unit_6(
// CHECK: simulation.context.storage
// unit_7: counter passed as inout argument must retain storage.
// CHECK-LABEL: simulation.func private @unit_7(
// CHECK: simulation.context.storage
// unit_8: nested loop with gap (j < 3 of 4) must retain storage.
// CHECK-LABEL: simulation.func private @unit_8(
// CHECK: simulation.context.storage
// unit_9: branches writing same interval in opposite outer order must retain.
// CHECK-LABEL: simulation.func private @unit_9(
// CHECK: simulation.context.storage

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!byte = !talos.ranged_packed_array<7 : 0 x !bit>
!word = !talos.ranged_packed_array<15 : 0 x !bit>
!grid = !talos.ranged_packed_array<3 : 0 x !talos.ranged_packed_array<3 : 0 x !bit>>
!row = !talos.ranged_packed_array<3 : 0 x !bit>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        // unit_0: function automatic bit inv(input bit [7:0] v, input int k); return v[k];
        talos.sv.symbol.subroutine @s5.inv <{hierarchical_name = "top.inv", name = "inv", node_id = 5 : i64, return_variable_path = "top.inv.inv", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.inv::@s8.inv, semantic_type = !talos.subroutine<(!byte, !int) -> !bit, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 6 : i64}> {
            talos.sv.expression.element_select <{node_id = 7 : i64, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.inv.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.inv::@s6.v, semantic_type = !byte}> attributes {is_signed = false} {}
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.inv.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.inv::@s7.k, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s6.v <{direction = 0 : i32, hierarchical_name = "top.inv.v", name = "v", node_id = 10 : i64, semantic_type = !byte}> {}
          talos.sv.symbol.formal_argument @s7.k <{direction = 0 : i32, hierarchical_name = "top.inv.k", name = "k", node_id = 11 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s8.inv <{hierarchical_name = "top.inv.inv", is_compiler_generated, name = "inv", node_id = 12 : i64, semantic_type = !bit}> {}
        }
        // unit_1: function automatic void bump_ref(ref int k); k = k + 1;
        talos.sv.symbol.subroutine @s9.bump_ref <{hierarchical_name = "top.bump_ref", name = "bump_ref", node_id = 13 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.bump_ref.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.bump_ref::@s10.k, semantic_type = !int}> attributes {is_signed = true} {}
              talos.sv.expression.binary_op <{node_id = 17 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.bump_ref.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.bump_ref::@s10.k, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s10.k <{direction = 3 : i32, hierarchical_name = "top.bump_ref.k", name = "k", node_id = 20 : i64, semantic_type = !int}> {}
        }
        // unit_2: function automatic void bump_inout(inout int k); k = k + 1;
        talos.sv.symbol.subroutine @s11.bump_inout <{hierarchical_name = "top.bump_inout", name = "bump_inout", node_id = 21 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.bump_inout.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.bump_inout::@s12.k, semantic_type = !int}> attributes {is_signed = true} {}
              talos.sv.expression.binary_op <{node_id = 25 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.bump_inout.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.bump_inout::@s12.k, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 27 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s12.k <{direction = 2 : i32, hierarchical_name = "top.bump_inout.k", name = "k", node_id = 28 : i64, semantic_type = !int}> {}
        }
        // unit_3: nested_2d(input bit s, output bit [3:0][3:0] y)
        talos.sv.symbol.subroutine @s13.nested_2d <{default_lifetime = 1 : i32, hierarchical_name = "top.nested_2d", name = "nested_2d", node_id = 29 : i64, semantic_type = !talos.subroutine<(!bit, !grid) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s16, is_implicit_loop_scope, node_id = 30 : i64}> {
            talos.sv.statement.list <{node_id = 31 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 32 : i64, referenced_path = "top.nested_2d.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s16::@s17.i}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 33 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 34 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.nested_2d.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s16::@s17.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 37 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.nested_2d.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s16::@s17.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s16::@s18, is_implicit_loop_scope, node_id = 39 : i64}> {
                  talos.sv.statement.list <{node_id = 40 : i64}> {
                    talos.sv.statement.variable_declaration <{node_id = 41 : i64, referenced_path = "top.nested_2d.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s16::@s18::@s19.j}> {}
                    talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 42 : i64, step_count = 1 : i64}> {
                      talos.sv.expression.binary_op <{node_id = 43 : i64, operator_kind = 13 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.nested_2d.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s16::@s18::@s19.j, semantic_type = !int}> attributes {is_signed = true} {}
                        talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 45 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.expression.unary_op <{node_id = 46 : i64, operator_kind = 13 : i32, semantic_type = !int}> attributes {is_signed = true} {
                        talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.nested_2d.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s16::@s18::@s19.j, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.statement.expression_statement <{node_id = 48 : i64}> {
                        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 49 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                          talos.sv.expression.element_select <{node_id = 50 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                            talos.sv.expression.element_select <{node_id = 51 : i64, semantic_type = !row}> attributes {is_signed = false} {
                              talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.nested_2d.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s15.y, semantic_type = !grid}> attributes {is_signed = false} {}
                              talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.nested_2d.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s16::@s17.i, semantic_type = !int}> attributes {is_signed = true} {}
                            }
                            talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.nested_2d.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s16::@s18::@s19.j, semantic_type = !int}> attributes {is_signed = true} {}
                          }
                          talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.nested_2d.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d::@s14.s, semantic_type = !bit}> attributes {is_signed = false} {}
                        }
                      }
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s14.s <{direction = 0 : i32, hierarchical_name = "top.nested_2d.s", lifetime = 1 : i32, name = "s", node_id = 56 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s15.y <{direction = 1 : i32, hierarchical_name = "top.nested_2d.y", lifetime = 1 : i32, name = "y", node_id = 57 : i64, semantic_type = !grid}> {}
          talos.sv.symbol.statement_block @s16 <{block_kind = 0 : i32, hierarchical_name = "top.nested_2d", node_id = 58 : i64}> {
            talos.sv.symbol.variable @s17.i <{hierarchical_name = "top.nested_2d.i", name = "i", node_id = 59 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 60 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
            talos.sv.symbol.statement_block @s18 <{block_kind = 0 : i32, hierarchical_name = "top.nested_2d", node_id = 61 : i64}> {
              talos.sv.symbol.variable @s19.j <{hierarchical_name = "top.nested_2d.j", name = "j", node_id = 62 : i64, semantic_type = !int}> {
                talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 63 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
        }
        // unit_4: linear_2d(input bit s, output bit [15:0] y) -- y[4*i + j] = s
        talos.sv.symbol.subroutine @s20.linear_2d <{default_lifetime = 1 : i32, hierarchical_name = "top.linear_2d", name = "linear_2d", node_id = 64 : i64, semantic_type = !talos.subroutine<(!bit, !word) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s23, is_implicit_loop_scope, node_id = 65 : i64}> {
            talos.sv.statement.list <{node_id = 66 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 67 : i64, referenced_path = "top.linear_2d.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s23::@s24.i}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 68 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 69 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "top.linear_2d.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s23::@s24.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 71 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 72 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "top.linear_2d.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s23::@s24.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s23::@s25, is_implicit_loop_scope, node_id = 74 : i64}> {
                  talos.sv.statement.list <{node_id = 75 : i64}> {
                    talos.sv.statement.variable_declaration <{node_id = 76 : i64, referenced_path = "top.linear_2d.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s23::@s25::@s26.j}> {}
                    talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 77 : i64, step_count = 1 : i64}> {
                      talos.sv.expression.binary_op <{node_id = 78 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "top.linear_2d.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s23::@s25::@s26.j, semantic_type = !int}> attributes {is_signed = true} {}
                        talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 80 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.expression.unary_op <{node_id = 81 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                        talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "top.linear_2d.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s23::@s25::@s26.j, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.statement.expression_statement <{node_id = 83 : i64}> {
                        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 84 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                          talos.sv.expression.element_select <{node_id = 85 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                            talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.linear_2d.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s22.y, semantic_type = !word}> attributes {is_signed = false} {}
                            talos.sv.expression.binary_op <{node_id = 87 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                              talos.sv.expression.binary_op <{node_id = 88 : i64, operator_kind = 2 : i32, semantic_type = !int}> attributes {is_signed = true} {
                                talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 89 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                                talos.sv.expression.named_value <{node_id = 90 : i64, referenced_path = "top.linear_2d.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s23::@s24.i, semantic_type = !int}> attributes {is_signed = true} {}
                              }
                              talos.sv.expression.named_value <{node_id = 91 : i64, referenced_path = "top.linear_2d.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s23::@s25::@s26.j, semantic_type = !int}> attributes {is_signed = true} {}
                            }
                          }
                          talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "top.linear_2d.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d::@s21.s, semantic_type = !bit}> attributes {is_signed = false} {}
                        }
                      }
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s21.s <{direction = 0 : i32, hierarchical_name = "top.linear_2d.s", lifetime = 1 : i32, name = "s", node_id = 93 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s22.y <{direction = 1 : i32, hierarchical_name = "top.linear_2d.y", lifetime = 1 : i32, name = "y", node_id = 94 : i64, semantic_type = !word}> {}
          talos.sv.symbol.statement_block @s23 <{block_kind = 0 : i32, hierarchical_name = "top.linear_2d", node_id = 95 : i64}> {
            talos.sv.symbol.variable @s24.i <{hierarchical_name = "top.linear_2d.i", name = "i", node_id = 96 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 97 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
            talos.sv.symbol.statement_block @s25 <{block_kind = 0 : i32, hierarchical_name = "top.linear_2d", node_id = 98 : i64}> {
              talos.sv.symbol.variable @s26.j <{hierarchical_name = "top.linear_2d.j", name = "j", node_id = 99 : i64, semantic_type = !int}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 100 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
        }
        // unit_5: input_arg(input bit [7:0] a, output bit [7:0] y) -- y[i] = inv(a, i)
        talos.sv.symbol.subroutine @s27.input_arg <{default_lifetime = 1 : i32, hierarchical_name = "top.input_arg", name = "input_arg", node_id = 101 : i64, semantic_type = !talos.subroutine<(!byte, !byte) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s27.input_arg::@s30, is_implicit_loop_scope, node_id = 102 : i64}> {
            talos.sv.statement.list <{node_id = 103 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 104 : i64, referenced_path = "top.input_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.input_arg::@s30::@s31.i}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 105 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 106 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 107 : i64, referenced_path = "top.input_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.input_arg::@s30::@s31.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "8", is_declared_unsized = true, node_id = 108 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 109 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 110 : i64, referenced_path = "top.input_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.input_arg::@s30::@s31.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.expression_statement <{node_id = 111 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 112 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                    talos.sv.expression.element_select <{node_id = 113 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "top.input_arg.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.input_arg::@s29.y, semantic_type = !byte}> attributes {is_signed = false} {}
                      talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "top.input_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.input_arg::@s30::@s31.i, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                    talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "inv", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 116 : i64, referenced_path = "top.inv", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.inv, semantic_type = !bit, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "top.input_arg.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.input_arg::@s28.a, semantic_type = !byte}> attributes {is_signed = false} {}
                      talos.sv.expression.named_value <{node_id = 118 : i64, referenced_path = "top.input_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.input_arg::@s30::@s31.i, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s28.a <{direction = 0 : i32, hierarchical_name = "top.input_arg.a", lifetime = 1 : i32, name = "a", node_id = 119 : i64, semantic_type = !byte}> {}
          talos.sv.symbol.formal_argument @s29.y <{direction = 1 : i32, hierarchical_name = "top.input_arg.y", lifetime = 1 : i32, name = "y", node_id = 120 : i64, semantic_type = !byte}> {}
          talos.sv.symbol.statement_block @s30 <{block_kind = 0 : i32, hierarchical_name = "top.input_arg", node_id = 121 : i64}> {
            talos.sv.symbol.variable @s31.i <{hierarchical_name = "top.input_arg.i", name = "i", node_id = 122 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 123 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
        // unit_6: ref_arg(input bit s, output bit [7:0] y) -- bump_ref(i); y[i] = s
        talos.sv.symbol.subroutine @s32.ref_arg <{default_lifetime = 1 : i32, hierarchical_name = "top.ref_arg", name = "ref_arg", node_id = 124 : i64, semantic_type = !talos.subroutine<(!bit, !byte) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s32.ref_arg::@s35, is_implicit_loop_scope, node_id = 125 : i64}> {
            talos.sv.statement.list <{node_id = 126 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 127 : i64, referenced_path = "top.ref_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.ref_arg::@s35::@s36.i}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 128 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 129 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 130 : i64, referenced_path = "top.ref_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.ref_arg::@s35::@s36.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "8", is_declared_unsized = true, node_id = 131 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 132 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 133 : i64, referenced_path = "top.ref_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.ref_arg::@s35::@s36.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.list <{node_id = 134 : i64}> {
                  talos.sv.statement.expression_statement <{node_id = 135 : i64}> {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "bump_ref", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 136 : i64, referenced_path = "top.bump_ref", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.bump_ref, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                      talos.sv.expression.named_value <{node_id = 137 : i64, referenced_path = "top.ref_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.ref_arg::@s35::@s36.i, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                  talos.sv.statement.expression_statement <{node_id = 138 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 139 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                      talos.sv.expression.element_select <{node_id = 140 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 141 : i64, referenced_path = "top.ref_arg.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.ref_arg::@s34.y, semantic_type = !byte}> attributes {is_signed = false} {}
                        talos.sv.expression.named_value <{node_id = 142 : i64, referenced_path = "top.ref_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.ref_arg::@s35::@s36.i, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.expression.named_value <{node_id = 143 : i64, referenced_path = "top.ref_arg.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.ref_arg::@s33.s, semantic_type = !bit}> attributes {is_signed = false} {}
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s33.s <{direction = 0 : i32, hierarchical_name = "top.ref_arg.s", lifetime = 1 : i32, name = "s", node_id = 144 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s34.y <{direction = 1 : i32, hierarchical_name = "top.ref_arg.y", lifetime = 1 : i32, name = "y", node_id = 145 : i64, semantic_type = !byte}> {}
          talos.sv.symbol.statement_block @s35 <{block_kind = 0 : i32, hierarchical_name = "top.ref_arg", node_id = 146 : i64}> {
            talos.sv.symbol.variable @s36.i <{hierarchical_name = "top.ref_arg.i", name = "i", node_id = 147 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 148 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
        // unit_7: inout_arg(input bit s, output bit [7:0] y) -- bump_inout(i); y[i] = s
        talos.sv.symbol.subroutine @s37.inout_arg <{default_lifetime = 1 : i32, hierarchical_name = "top.inout_arg", name = "inout_arg", node_id = 149 : i64, semantic_type = !talos.subroutine<(!bit, !byte) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s37.inout_arg::@s40, is_implicit_loop_scope, node_id = 150 : i64}> {
            talos.sv.statement.list <{node_id = 151 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 152 : i64, referenced_path = "top.inout_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.inout_arg::@s40::@s41.i}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 153 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 154 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 155 : i64, referenced_path = "top.inout_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.inout_arg::@s40::@s41.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "8", is_declared_unsized = true, node_id = 156 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 157 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 158 : i64, referenced_path = "top.inout_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.inout_arg::@s40::@s41.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.list <{node_id = 159 : i64}> {
                  talos.sv.statement.expression_statement <{node_id = 160 : i64}> {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "bump_inout", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 161 : i64, referenced_path = "top.bump_inout", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.bump_inout, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 162 : i64, semantic_type = !int}> attributes {is_signed = true} {
                        talos.sv.expression.named_value <{node_id = 163 : i64, referenced_path = "top.inout_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.inout_arg::@s40::@s41.i, semantic_type = !int}> attributes {is_signed = true} {}
                        talos.sv.expression.empty_argument <{node_id = 164 : i64, semantic_type = !int}> {}
                      }
                    }
                  }
                  talos.sv.statement.expression_statement <{node_id = 165 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 166 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                      talos.sv.expression.element_select <{node_id = 167 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 168 : i64, referenced_path = "top.inout_arg.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.inout_arg::@s39.y, semantic_type = !byte}> attributes {is_signed = false} {}
                        talos.sv.expression.named_value <{node_id = 169 : i64, referenced_path = "top.inout_arg.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.inout_arg::@s40::@s41.i, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.expression.named_value <{node_id = 170 : i64, referenced_path = "top.inout_arg.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.inout_arg::@s38.s, semantic_type = !bit}> attributes {is_signed = false} {}
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s38.s <{direction = 0 : i32, hierarchical_name = "top.inout_arg.s", lifetime = 1 : i32, name = "s", node_id = 171 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s39.y <{direction = 1 : i32, hierarchical_name = "top.inout_arg.y", lifetime = 1 : i32, name = "y", node_id = 172 : i64, semantic_type = !byte}> {}
          talos.sv.symbol.statement_block @s40 <{block_kind = 0 : i32, hierarchical_name = "top.inout_arg", node_id = 173 : i64}> {
            talos.sv.symbol.variable @s41.i <{hierarchical_name = "top.inout_arg.i", name = "i", node_id = 174 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 175 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
        // unit_8: nested_gap(input bit s, output bit [3:0][3:0] y) -- j < 3 leaves column 3 unwritten
        talos.sv.symbol.subroutine @s42.nested_gap <{default_lifetime = 1 : i32, hierarchical_name = "top.nested_gap", name = "nested_gap", node_id = 176 : i64, semantic_type = !talos.subroutine<(!bit, !grid) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s45, is_implicit_loop_scope, node_id = 177 : i64}> {
            talos.sv.statement.list <{node_id = 178 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 179 : i64, referenced_path = "top.nested_gap.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s45::@s46.i}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 180 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 181 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 182 : i64, referenced_path = "top.nested_gap.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s45::@s46.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 183 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 184 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 185 : i64, referenced_path = "top.nested_gap.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s45::@s46.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s45::@s47, is_implicit_loop_scope, node_id = 186 : i64}> {
                  talos.sv.statement.list <{node_id = 187 : i64}> {
                    talos.sv.statement.variable_declaration <{node_id = 188 : i64, referenced_path = "top.nested_gap.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s45::@s47::@s48.j}> {}
                    talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 189 : i64, step_count = 1 : i64}> {
                      talos.sv.expression.binary_op <{node_id = 190 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 191 : i64, referenced_path = "top.nested_gap.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s45::@s47::@s48.j, semantic_type = !int}> attributes {is_signed = true} {}
                        talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 192 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.expression.unary_op <{node_id = 193 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                        talos.sv.expression.named_value <{node_id = 194 : i64, referenced_path = "top.nested_gap.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s45::@s47::@s48.j, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.statement.expression_statement <{node_id = 195 : i64}> {
                        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 196 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                          talos.sv.expression.element_select <{node_id = 197 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                            talos.sv.expression.element_select <{node_id = 198 : i64, semantic_type = !row}> attributes {is_signed = false} {
                              talos.sv.expression.named_value <{node_id = 199 : i64, referenced_path = "top.nested_gap.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s44.y, semantic_type = !grid}> attributes {is_signed = false} {}
                              talos.sv.expression.named_value <{node_id = 200 : i64, referenced_path = "top.nested_gap.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s45::@s46.i, semantic_type = !int}> attributes {is_signed = true} {}
                            }
                            talos.sv.expression.named_value <{node_id = 201 : i64, referenced_path = "top.nested_gap.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s45::@s47::@s48.j, semantic_type = !int}> attributes {is_signed = true} {}
                          }
                          talos.sv.expression.named_value <{node_id = 202 : i64, referenced_path = "top.nested_gap.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap::@s43.s, semantic_type = !bit}> attributes {is_signed = false} {}
                        }
                      }
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s43.s <{direction = 0 : i32, hierarchical_name = "top.nested_gap.s", lifetime = 1 : i32, name = "s", node_id = 203 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s44.y <{direction = 1 : i32, hierarchical_name = "top.nested_gap.y", lifetime = 1 : i32, name = "y", node_id = 204 : i64, semantic_type = !grid}> {}
          talos.sv.symbol.statement_block @s45 <{block_kind = 0 : i32, hierarchical_name = "top.nested_gap", node_id = 205 : i64}> {
            talos.sv.symbol.variable @s46.i <{hierarchical_name = "top.nested_gap.i", name = "i", node_id = 206 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 207 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
            talos.sv.symbol.statement_block @s47 <{block_kind = 0 : i32, hierarchical_name = "top.nested_gap", node_id = 208 : i64}> {
              talos.sv.symbol.variable @s48.j <{hierarchical_name = "top.nested_gap.j", name = "j", node_id = 209 : i64, semantic_type = !int}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 210 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
        }
        // unit_9: nested_reverse_branch(input bit s, output bit [3:0][3:0] y)
        talos.sv.symbol.subroutine @s49.nested_rev <{default_lifetime = 1 : i32, hierarchical_name = "top.nested_rev", name = "nested_rev", node_id = 211 : i64, semantic_type = !talos.subroutine<(!bit, !grid) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52, is_implicit_loop_scope, node_id = 212 : i64}> {
            talos.sv.statement.list <{node_id = 213 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 214 : i64, referenced_path = "top.nested_rev.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52::@s53.i}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 215 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 216 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 217 : i64, referenced_path = "top.nested_rev.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52::@s53.i, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 218 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.unary_op <{node_id = 219 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 220 : i64, referenced_path = "top.nested_rev.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52::@s53.i, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52::@s54, is_implicit_loop_scope, node_id = 221 : i64}> {
                  talos.sv.statement.list <{node_id = 222 : i64}> {
                    talos.sv.statement.variable_declaration <{node_id = 223 : i64, referenced_path = "top.nested_rev.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52::@s54::@s55.j}> {}
                    talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 224 : i64, step_count = 1 : i64}> {
                      talos.sv.expression.binary_op <{node_id = 225 : i64, operator_kind = 16 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 226 : i64, referenced_path = "top.nested_rev.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52::@s54::@s55.j, semantic_type = !int}> attributes {is_signed = true} {}
                        talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 227 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.expression.unary_op <{node_id = 228 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                        talos.sv.expression.named_value <{node_id = 229 : i64, referenced_path = "top.nested_rev.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52::@s54::@s55.j, semantic_type = !int}> attributes {is_signed = true} {}
                      }
                      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 230 : i64}> {
                        talos.sv.expression.named_value <{node_id = 231 : i64, referenced_path = "top.nested_rev.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s50.s, semantic_type = !bit}> attributes {is_signed = false} {}
                        talos.sv.statement.expression_statement <{node_id = 232 : i64}> {
                          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 233 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                            talos.sv.expression.element_select <{node_id = 234 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                              talos.sv.expression.element_select <{node_id = 235 : i64, semantic_type = !row}> attributes {is_signed = false} {
                                talos.sv.expression.named_value <{node_id = 236 : i64, referenced_path = "top.nested_rev.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s51.y, semantic_type = !grid}> attributes {is_signed = false} {}
                                talos.sv.expression.named_value <{node_id = 237 : i64, referenced_path = "top.nested_rev.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52::@s53.i, semantic_type = !int}> attributes {is_signed = true} {}
                              }
                              talos.sv.expression.named_value <{node_id = 238 : i64, referenced_path = "top.nested_rev.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52::@s54::@s55.j, semantic_type = !int}> attributes {is_signed = true} {}
                            }
                            talos.sv.expression.named_value <{node_id = 239 : i64, referenced_path = "top.nested_rev.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s50.s, semantic_type = !bit}> attributes {is_signed = false} {}
                          }
                        }
                        talos.sv.statement.expression_statement <{node_id = 240 : i64}> {
                          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 241 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                            talos.sv.expression.element_select <{node_id = 242 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                              talos.sv.expression.element_select <{node_id = 243 : i64, semantic_type = !row}> attributes {is_signed = false} {
                                talos.sv.expression.named_value <{node_id = 244 : i64, referenced_path = "top.nested_rev.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s51.y, semantic_type = !grid}> attributes {is_signed = false} {}
                                talos.sv.expression.binary_op <{node_id = 245 : i64, operator_kind = 1 : i32, semantic_type = !int}> attributes {is_signed = true} {
                                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 246 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                                  talos.sv.expression.named_value <{node_id = 247 : i64, referenced_path = "top.nested_rev.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52::@s53.i, semantic_type = !int}> attributes {is_signed = true} {}
                                }
                              }
                              talos.sv.expression.named_value <{node_id = 248 : i64, referenced_path = "top.nested_rev.j", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s52::@s54::@s55.j, semantic_type = !int}> attributes {is_signed = true} {}
                            }
                            talos.sv.expression.named_value <{node_id = 249 : i64, referenced_path = "top.nested_rev.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev::@s50.s, semantic_type = !bit}> attributes {is_signed = false} {}
                          }
                        }
                      }
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s50.s <{direction = 0 : i32, hierarchical_name = "top.nested_rev.s", lifetime = 1 : i32, name = "s", node_id = 250 : i64, semantic_type = !bit}> {}
          talos.sv.symbol.formal_argument @s51.y <{direction = 1 : i32, hierarchical_name = "top.nested_rev.y", lifetime = 1 : i32, name = "y", node_id = 251 : i64, semantic_type = !grid}> {}
          talos.sv.symbol.statement_block @s52 <{block_kind = 0 : i32, hierarchical_name = "top.nested_rev", node_id = 252 : i64}> {
            talos.sv.symbol.variable @s53.i <{hierarchical_name = "top.nested_rev.i", name = "i", node_id = 253 : i64, semantic_type = !int}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 254 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
            talos.sv.symbol.statement_block @s54 <{block_kind = 0 : i32, hierarchical_name = "top.nested_rev", node_id = 255 : i64}> {
              talos.sv.symbol.variable @s55.j <{hierarchical_name = "top.nested_rev.j", name = "j", node_id = 256 : i64, semantic_type = !int}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 257 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
        }
        talos.sv.symbol.variable @s56.g <{hierarchical_name = "top.g", lifetime = 1 : i32, name = "g", node_id = 258 : i64, semantic_type = !grid}> {}
        talos.sv.symbol.variable @s57.w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 259 : i64, semantic_type = !word}> {}
        talos.sv.symbol.variable @s58.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 260 : i64, semantic_type = !byte}> {}
        talos.sv.symbol.procedural_block @s59 <{hierarchical_name = "top", node_id = 261 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 262 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 263 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "nested_2d", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 264 : i64, referenced_path = "top.nested_2d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.nested_2d, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 265 : i64, semantic_type = !bit}> {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 266 : i64, semantic_type = !grid}> {
                  talos.sv.expression.named_value <{node_id = 267 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s56.g, semantic_type = !grid}> {}
                  talos.sv.expression.empty_argument <{node_id = 268 : i64, semantic_type = !grid}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 269 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "linear_2d", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 270 : i64, referenced_path = "top.linear_2d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.linear_2d, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 271 : i64, semantic_type = !bit}> {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 272 : i64, semantic_type = !word}> {
                  talos.sv.expression.named_value <{node_id = 273 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s57.w, semantic_type = !word}> {}
                  talos.sv.expression.empty_argument <{node_id = 274 : i64, semantic_type = !word}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 275 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "input_arg", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 276 : i64, referenced_path = "top.input_arg", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s27.input_arg, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 277 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s58.b, semantic_type = !byte}> {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 278 : i64, semantic_type = !byte}> {
                  talos.sv.expression.named_value <{node_id = 279 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s58.b, semantic_type = !byte}> {}
                  talos.sv.expression.empty_argument <{node_id = 280 : i64, semantic_type = !byte}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 281 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "ref_arg", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 282 : i64, referenced_path = "top.ref_arg", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s32.ref_arg, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 283 : i64, semantic_type = !bit}> {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 284 : i64, semantic_type = !byte}> {
                  talos.sv.expression.named_value <{node_id = 285 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s58.b, semantic_type = !byte}> {}
                  talos.sv.expression.empty_argument <{node_id = 286 : i64, semantic_type = !byte}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 287 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "inout_arg", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 288 : i64, referenced_path = "top.inout_arg", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.inout_arg, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 289 : i64, semantic_type = !bit}> {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 290 : i64, semantic_type = !byte}> {
                  talos.sv.expression.named_value <{node_id = 291 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s58.b, semantic_type = !byte}> {}
                  talos.sv.expression.empty_argument <{node_id = 292 : i64, semantic_type = !byte}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 293 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "nested_gap", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 294 : i64, referenced_path = "top.nested_gap", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.nested_gap, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 295 : i64, semantic_type = !bit}> {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 296 : i64, semantic_type = !grid}> {
                  talos.sv.expression.named_value <{node_id = 297 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s56.g, semantic_type = !grid}> {}
                  talos.sv.expression.empty_argument <{node_id = 298 : i64, semantic_type = !grid}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 299 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "nested_rev", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 300 : i64, referenced_path = "top.nested_rev", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s49.nested_rev, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 301 : i64, semantic_type = !bit}> {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 302 : i64, semantic_type = !grid}> {
                  talos.sv.expression.named_value <{node_id = 303 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s56.g, semantic_type = !grid}> {}
                  talos.sv.expression.empty_argument <{node_id = 304 : i64, semantic_type = !grid}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
