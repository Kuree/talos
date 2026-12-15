// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 11.5.3: always_comb watches the longest static
// prefix of what it reads. A whole dynamic array passed by value or by ref,
// or reduced with a method, is read with its elements, which change in place:
// each block watches the array, not only the variable holding it. Past the
// dynamic index i, the prefix is qa, so the third block watches both queues;
// qb holds more than a wait can watch, so the fourth block watches the queue
// i selects, and i. A tagged union keeps each member in storage of its own
// (7.3): the fifth block watches its queue member through the function.
// The sixth reads qb at k = 3 and then at k = 4, and watches both queues.
//
//   module top;
//     typedef union tagged { int d[$]; int k; } u_t;
//     int q[$]; int qa[2][$]; int qb[65][$]; u_t v;
//     int i, y1, y2, y3, y4, y5, y6;
//     function automatic int g(int r[$]); return r[1]; endfunction
//     function automatic int h(const ref int r[$]); return r[1]; endfunction
//     function automatic int gv(); return v.d[0]; endfunction
//     always_comb y1 = g(q);
//     always_comb y2 = h(qa[1]);
//     always_comb y3 = qa[i].sum();
//     always_comb y4 = qb[i].sum();
//     always_comb y5 = gv();
//     always_comb begin
//       automatic int k = 3;
//       y6 = qb[k].sum();
//       k = 4;
//       y6 += qb[k].sum();
//     end
//   endmodule

!int = !talos.integral<32, true, false, 31 : 0, int>
!queue = !talos.queue<!int, 0>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s6.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 6 : i64, semantic_type = !queue}> {
        }
        talos.sv.symbol.variable @s7.qa <{hierarchical_name = "top.qa", lifetime = 1 : i32, name = "qa", node_id = 7 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !queue>}> {
        }
        talos.sv.symbol.variable @s8.qb <{hierarchical_name = "top.qb", lifetime = 1 : i32, name = "qb", node_id = 8 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 64 x !queue>}> {
        }
        talos.sv.symbol.variable @s9.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 9 : i64, semantic_type = !talos.source_aggregate<"top", false, true, true, false, false, false, 0, 32, 32, 0, [{name = "d", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !queue}, {name = "k", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>}> {
        }
        talos.sv.symbol.variable @s10.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 10 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s11.y1 <{hierarchical_name = "top.y1", lifetime = 1 : i32, name = "y1", node_id = 11 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s12.y2 <{hierarchical_name = "top.y2", lifetime = 1 : i32, name = "y2", node_id = 12 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s13.y3 <{hierarchical_name = "top.y3", lifetime = 1 : i32, name = "y3", node_id = 13 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s14.y4 <{hierarchical_name = "top.y4", lifetime = 1 : i32, name = "y4", node_id = 14 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s15.y5 <{hierarchical_name = "top.y5", lifetime = 1 : i32, name = "y5", node_id = 15 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s16.y6 <{hierarchical_name = "top.y6", lifetime = 1 : i32, name = "y6", node_id = 16 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.subroutine @s17.g <{hierarchical_name = "top.g", name = "g", node_id = 17 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s17.g::@s19.g, semantic_type = !talos.subroutine<(!queue) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 18 : i64}> {
            talos.sv.expression.element_select <{node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.g.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.g::@s18.r, semantic_type = !queue}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 21 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s18.r <{direction = 0 : i32, hierarchical_name = "top.g.r", name = "r", node_id = 22 : i64, semantic_type = !queue}> {
          }
          talos.sv.symbol.variable @s19.g <{hierarchical_name = "top.g.g", is_compiler_generated, name = "g", node_id = 23 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.subroutine @s20.h <{hierarchical_name = "top.h", name = "h", node_id = 24 : i64, return_variable_path = "top.h.h", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s20.h::@s22.h, semantic_type = !talos.subroutine<(!queue) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 25 : i64}> {
            talos.sv.expression.element_select <{node_id = 26 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.h.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.h::@s21.r, semantic_type = !queue}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 28 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s21.r <{direction = 3 : i32, hierarchical_name = "top.h.r", is_const, name = "r", node_id = 29 : i64, semantic_type = !queue}> {
          }
          talos.sv.symbol.variable @s22.h <{hierarchical_name = "top.h.h", is_compiler_generated, name = "h", node_id = 30 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.subroutine @s23.gv <{hierarchical_name = "top.gv", name = "gv", node_id = 31 : i64, return_variable_path = "top.gv.gv", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s23.gv::@s24.gv, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 32 : i64}> {
            talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.member_access <{node_id = 34 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s33::@s34.d, semantic_type = !queue}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "d", packed_offset = 0 : i64} {
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.v, semantic_type = !talos.source_aggregate<"top", false, true, true, false, false, false, 0, 32, 32, 0, [{name = "d", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !queue}, {name = "k", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s24.gv <{hierarchical_name = "top.gv.gv", is_compiler_generated, name = "gv", node_id = 37 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.procedural_block @s25 <{hierarchical_name = "top", node_id = 38 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 40 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.y1", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.y1, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 42 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.g, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.q, semantic_type = !queue}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s26 <{hierarchical_name = "top", node_id = 44 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 45 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 46 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.y2", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.y2, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "h", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 48 : i64, referenced_path = "top.h", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.h, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.element_select <{node_id = 49 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.qa", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.qa, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !queue>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 51 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s27 <{hierarchical_name = "top", node_id = 52 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 53 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 54 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.y3", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.y3, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 56 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.element_select <{node_id = 57 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.qa", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.qa, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !queue>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.i, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s28 <{hierarchical_name = "top", node_id = 60 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 61 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 62 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.y4", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.y4, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 64 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.element_select <{node_id = 65 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.qb", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.qb, semantic_type = !talos.ranged_unpacked_array<0 : 64 x !queue>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.i, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s29 <{hierarchical_name = "top", node_id = 68 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 69 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 70 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 71 : i64, referenced_path = "top.y5", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.y5, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "gv", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 72 : i64, referenced_path = "top.gv", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23.gv, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s30 <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 73 : i64}> {
          talos.sv.symbol.variable @s31.k <{hierarchical_name = "top.k", name = "k", node_id = 74 : i64, semantic_type = !int}> {
            talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 75 : i64, semantic_type = !int}> attributes {is_signed = true} {
            }
          }
        }
        talos.sv.symbol.procedural_block @s32 <{hierarchical_name = "top", node_id = 76 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s30, node_id = 77 : i64}> {
            talos.sv.statement.list <{node_id = 78 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 79 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s30::@s31.k}> {
              }
              talos.sv.statement.expression_statement <{node_id = 80 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 81 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "top.y6", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16.y6, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 83 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                    talos.sv.expression.element_select <{node_id = 84 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "top.qb", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.qb, semantic_type = !talos.ranged_unpacked_array<0 : 64 x !queue>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s30::@s31.k, semantic_type = !int}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 87 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 88 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s30::@s31.k, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 90 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 91 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 92 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "top.y6", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16.y6, semantic_type = !int}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.binary_op <{node_id = 94 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.l_value_reference <{node_id = 95 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 96 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                      talos.sv.expression.element_select <{node_id = 97 : i64, semantic_type = !queue}> attributes {is_signed = false} {
                        talos.sv.expression.named_value <{node_id = 98 : i64, referenced_path = "top.qb", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.qb, semantic_type = !talos.ranged_unpacked_array<0 : 64 x !queue>}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.named_value <{node_id = 99 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s30::@s31.k, semantic_type = !int}> attributes {is_signed = true} {
                        }
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_union_type @s33 <{hierarchical_name = "top", node_id = 100 : i64, semantic_type = !talos.source_aggregate<"top", false, true, true, false, false, false, 0, 32, 32, 0, [{name = "d", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !queue}, {name = "k", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}]>}> {
          talos.sv.symbol.field @s34.d <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.d", name = "d", node_id = 101 : i64, semantic_type = !queue}> {
          }
          talos.sv.symbol.field @s35.k <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.k", name = "k", node_id = 102 : i64, semantic_type = !int}> {
          }
        }
      }
    }
  }
}


// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[Q:arg[0-9]+]]: !simulation.ref<!simulation.queue<i32, 0>>
// CHECK: simulation.call
// CHECK: simulation.ref.store %{{[0-9]+}} to %{{arg[0-9]+}} {simulation.continuous_store}
// CHECK-NEXT: %[[QLOADED:[0-9]+]] = simulation.ref.load %[[Q]]
// CHECK-NEXT: %[[QWATCH:[0-9]+]] = simulation.managed.watch container_size %[[QLOADED]]
// CHECK-NEXT: simulation.suspend.any %[[Q]], %[[QWATCH]] edges [0, 0] to

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[QA:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_array<
// CHECK: %[[SECOND:[0-9]+]] = simulation.ref.subelement %[[QA]]{{\[\[}}1{{\]\]}}
// CHECK: simulation.ref.store %{{[0-9]+}} to %{{arg[0-9]+}} {simulation.continuous_store}
// CHECK-NEXT: %[[SLOADED:[0-9]+]] = simulation.ref.load %[[SECOND]]
// CHECK-NEXT: %[[SWATCH:[0-9]+]] = simulation.managed.watch container_size %[[SLOADED]]
// CHECK-NEXT: simulation.suspend.any %[[SECOND]], %[[SWATCH]] edges [0, 0] to

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[ARRAY:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_array<
// CHECK: %{{[0-9]+}} = simulation.ref.load %[[I:arg[0-9]+]] : !simulation.ref<i32>
// CHECK-NEXT: arith.extsi
// CHECK-NEXT: simulation.ref.array_element %[[ARRAY]][
// CHECK: simulation.ref.store %{{[0-9]+}} to %{{arg[0-9]+}} {simulation.continuous_store}
// CHECK-NEXT: %[[E0:[0-9]+]] = simulation.ref.subelement %[[ARRAY]]{{\[\[}}0{{\]\]}}
// CHECK-NEXT: %[[L0:[0-9]+]] = simulation.ref.load %[[E0]]
// CHECK-NEXT: %[[W0:[0-9]+]] = simulation.managed.watch container_size %[[L0]]
// CHECK-NEXT: %[[E1:[0-9]+]] = simulation.ref.subelement %[[ARRAY]]{{\[\[}}1{{\]\]}}
// CHECK-NEXT: %[[L1:[0-9]+]] = simulation.ref.load %[[E1]]
// CHECK-NEXT: %[[W1:[0-9]+]] = simulation.managed.watch container_size %[[L1]]
// CHECK-NEXT: simulation.suspend.any %[[ARRAY]], %[[I]], %[[W0]], %[[W1]] edges [0, 0, 0, 0] to

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[QB:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_array<
// CHECK: %{{[0-9]+}} = simulation.ref.load %[[J:arg[0-9]+]] : !simulation.ref<i32>
// CHECK-NEXT: arith.extsi
// CHECK-NEXT: %[[CURRENT:[0-9]+]] = simulation.ref.array_element %[[QB]][
// CHECK: simulation.ref.store %{{[0-9]+}} to %{{arg[0-9]+}} {simulation.continuous_store}
// CHECK-NEXT: %[[CLOADED:[0-9]+]] = simulation.ref.load %[[CURRENT]]
// CHECK-NEXT: %[[CWATCH:[0-9]+]] = simulation.managed.watch container_size %[[CLOADED]]
// CHECK-NEXT: simulation.suspend.any %[[QB]], %[[J]], %[[CWATCH]] edges [0, 0, 0] to

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[V:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_union<
// CHECK: simulation.ref.store %{{[0-9]+}} to %{{arg[0-9]+}} {simulation.continuous_store}
// CHECK-NEXT: %[[D:[0-9]+]] = simulation.ref.subelement %[[V]]{{\[\[}}0{{\]\]}}
// CHECK-NEXT: %[[DLOADED:[0-9]+]] = simulation.ref.load %[[D]]
// CHECK-NEXT: %[[DWATCH:[0-9]+]] = simulation.managed.watch container_size %[[DLOADED]]
// CHECK-NEXT: simulation.suspend.any %[[V]], %[[DWATCH]] edges [0, 0] to

// CHECK: simulation.func private @{{unit_[0-9]+}}(%arg0: !simulation.context {{[^,]*}}, %[[QK:arg[0-9]+]]: !simulation.ref<!simulation.unpacked_array<
// CHECK: %[[THIRD:[0-9]+]] = simulation.ref.subelement %[[QK]]{{\[\[}}3{{\]\]}}
// CHECK: %[[FOURTH:[0-9]+]] = simulation.ref.subelement %[[QK]]{{\[\[}}4{{\]\]}}
// CHECK: simulation.ref.store %{{[0-9]+}} to %{{arg[0-9]+}} {simulation.continuous_store}
// CHECK-NEXT: %[[L3:[0-9]+]] = simulation.ref.load %[[THIRD]]
// CHECK-NEXT: %[[W3:[0-9]+]] = simulation.managed.watch container_size %[[L3]]
// CHECK-NEXT: %[[L4:[0-9]+]] = simulation.ref.load %[[FOURTH]]
// CHECK-NEXT: %[[W4:[0-9]+]] = simulation.managed.watch container_size %[[L4]]
// CHECK-NEXT: simulation.suspend.any %[[QK]], %[[W3]], %[[W4]] edges [0, 0, 0] to
