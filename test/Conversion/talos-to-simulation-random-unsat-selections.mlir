// REQUIRES: z3
// RUN: talos-opt %s -verify-diagnostics '--lower-talos-to-sim=opt-level=0' -o /dev/null

// IEEE 1800-2023 18.8, 18.9: rand_mode() on an element or member disables only
// that one, and with a non-constant index disables each element of its row.
// rand_mode(1) and constraint_mode(1) disable nothing. Always-active variables
// and constraints still make an impossible randomize() call warn.

!b = !talos.integral<1, false, false, 0 : 0, bit>
!i = !talos.integral<32, true, false, 31 : 0, int>
!b3 = !talos.ranged_packed_array<2 : 0 x !b>
!e = !talos.enum<"t.e", !b3>
!a1 = !talos.ranged_unpacked_array<0 : 1 x !e>
!a2 = !talos.ranged_unpacked_array<0 : 1 x !a1>
!pr = !talos.source_aggregate<"t", false, false, false, false, false, false, 0, 6, 6, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !e}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 1 : i32, type = !e}]>
!p = !talos.source_aggregate<"t", false, false, false, false, false, false, 0, 6, 6, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !e}, {name = "y", ordinal = 1 : i32, packed_offset = 0 : i64, type = !e}]>
!cK = !talos.class_handle<@r::@t::@K>
!cD = !talos.class_handle<@r::@t::@D>

module attributes {talos.enum_domains = [{names = ["E1", "E2"], type = !e, values = ["3'b1", "3'b10"]}]} {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @t <{name = "t", node_id = 3 : i64}> {
        talos.sv.symbol.parameter @ON <{constant_value = "1'b1", node_id = 4 : i64, semantic_type = !b}> {}
        talos.sv.type.unpacked_struct_type @st <{node_id = 5 : i64, semantic_type = !p}> {
          talos.sv.symbol.field @fx <{bit_offset = 0 : i64, field_index = 0 : i64, node_id = 6 : i64, semantic_type = !e}> {}
          talos.sv.symbol.field @fy <{bit_offset = 3 : i64, field_index = 1 : i64, node_id = 7 : i64, semantic_type = !e}> {}
        }

        // Positive cases: (a[1]==5 || m[1][0]==5 || p.x==5 || v==5) is unsat iff
        // sibling disables and mode(1) calls leave all four variables and c active.
        talos.sv.type.class_type @K <{bitstream_width = 27 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "K", node_id = 10 : i64, semantic_type = !cK}> {
          talos.sv.symbol.class_property @ka <{name = "a", node_id = 11 : i64, rand_mode = 1 : i32, semantic_type = !a1}> {}
          talos.sv.symbol.class_property @km <{name = "m", node_id = 12 : i64, rand_mode = 1 : i32, semantic_type = !a2}> {}
          talos.sv.symbol.class_property @kp <{name = "p", node_id = 13 : i64, rand_mode = 1 : i32, semantic_type = !pr}> {}
          talos.sv.symbol.class_property @kv <{name = "v", node_id = 14 : i64, rand_mode = 1 : i32, semantic_type = !e}> {}
          talos.sv.symbol.constraint_block @kc <{name = "c", node_id = 15 : i64}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 16 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 17 : i64}> {
                talos.sv.expression.binary_op <{node_id = 18 : i64, operator_kind = 20 : i32, semantic_type = !b}> {
                  talos.sv.expression.binary_op <{node_id = 19 : i64, operator_kind = 20 : i32, semantic_type = !b}> {
                    talos.sv.expression.binary_op <{node_id = 20 : i64, operator_kind = 20 : i32, semantic_type = !b}> {
                      talos.sv.expression.binary_op <{node_id = 21 : i64, operator_kind = 9 : i32, semantic_type = !b}> {
                        talos.sv.expression.element_select <{node_id = 22 : i64, semantic_type = !e}> {
                          talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "a", referenced_symbol = @r::@i::@t::@K::@ka, semantic_type = !a1}> {}
                          talos.sv.expression.integer_literal <{constant_value = "1", node_id = 24 : i64, semantic_type = !i}> {}
                        }
                        talos.sv.expression.integer_literal <{constant_value = "3'd5", node_id = 25 : i64, semantic_type = !b3}> {}
                      }
                      talos.sv.expression.binary_op <{node_id = 26 : i64, operator_kind = 9 : i32, semantic_type = !b}> {
                        talos.sv.expression.element_select <{node_id = 27 : i64, semantic_type = !e}> {
                          talos.sv.expression.element_select <{node_id = 28 : i64, semantic_type = !a1}> {
                            talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "m", referenced_symbol = @r::@i::@t::@K::@km, semantic_type = !a2}> {}
                            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 30 : i64, semantic_type = !i}> {}
                          }
                          talos.sv.expression.integer_literal <{constant_value = "0", node_id = 31 : i64, semantic_type = !i}> {}
                        }
                        talos.sv.expression.integer_literal <{constant_value = "3'd5", node_id = 32 : i64, semantic_type = !b3}> {}
                      }
                    }
                    talos.sv.expression.binary_op <{node_id = 33 : i64, operator_kind = 9 : i32, semantic_type = !b}> {
                      talos.sv.expression.member_access <{node_id = 34 : i64, referenced_path = "x", referenced_symbol = @r::@i::@t::@st::@fx, semantic_type = !e}> attributes {field_ordinal = 0 : i64} {
                        talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "p", referenced_symbol = @r::@i::@t::@K::@kp, semantic_type = !p}> {}
                      }
                      talos.sv.expression.integer_literal <{constant_value = "3'd5", node_id = 36 : i64, semantic_type = !b3}> {}
                    }
                  }
                  talos.sv.expression.binary_op <{node_id = 37 : i64, operator_kind = 9 : i32, semantic_type = !b}> {
                    talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "v", referenced_symbol = @r::@i::@t::@K::@kv, semantic_type = !e}> {}
                    talos.sv.expression.integer_literal <{constant_value = "3'd5", node_id = 39 : i64, semantic_type = !b3}> {}
                  }
                }
              }
            }
          }
          talos.sv.symbol.subroutine @kcm <{is_builtin, name = "constraint_mode", node_id = 40 : i64, semantic_type = !talos.subroutine<(!b) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
            talos.sv.statement.list <{node_id = 41 : i64}> {}
            talos.sv.symbol.formal_argument @kon <{direction = 0 : i32, node_id = 42 : i64, semantic_type = !b}> {}
          }
        }

        // Negative cases: any missed disable makes one conjunct unsat and warns.
        talos.sv.type.class_type @D <{bitstream_width = 62 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D", node_id = 50 : i64, semantic_type = !cD}> {
          talos.sv.symbol.class_property @da <{name = "a", node_id = 51 : i64, rand_mode = 1 : i32, semantic_type = !a1}> {}
          talos.sv.symbol.class_property @dd <{name = "d", node_id = 52 : i64, rand_mode = 1 : i32, semantic_type = !a1}> {}
          talos.sv.symbol.class_property @dm <{name = "m", node_id = 53 : i64, rand_mode = 1 : i32, semantic_type = !a2}> {}
          talos.sv.symbol.class_property @dp <{name = "p", node_id = 54 : i64, rand_mode = 1 : i32, semantic_type = !pr}> {}
          talos.sv.symbol.class_property @dx <{name = "x", node_id = 55 : i64, rand_mode = 1 : i32, semantic_type = !i}> {}
          talos.sv.symbol.constraint_block @dca <{name = "ca", node_id = 56 : i64}> {
            talos.sv.constraint.list <{item_count = 4 : i64, node_id = 57 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 58 : i64}> {
                talos.sv.expression.binary_op <{node_id = 59 : i64, operator_kind = 9 : i32, semantic_type = !b}> {
                  talos.sv.expression.element_select <{node_id = 60 : i64, semantic_type = !e}> {
                    talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "a", referenced_symbol = @r::@i::@t::@D::@da, semantic_type = !a1}> {}
                    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 62 : i64, semantic_type = !i}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "3'd5", node_id = 63 : i64, semantic_type = !b3}> {}
                }
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 64 : i64}> {
                talos.sv.expression.binary_op <{node_id = 65 : i64, operator_kind = 9 : i32, semantic_type = !b}> {
                  talos.sv.expression.element_select <{node_id = 66 : i64, semantic_type = !e}> {
                    talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "d", referenced_symbol = @r::@i::@t::@D::@dd, semantic_type = !a1}> {}
                    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 68 : i64, semantic_type = !i}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "3'd5", node_id = 69 : i64, semantic_type = !b3}> {}
                }
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 70 : i64}> {
                talos.sv.expression.binary_op <{node_id = 71 : i64, operator_kind = 9 : i32, semantic_type = !b}> {
                  talos.sv.expression.element_select <{node_id = 72 : i64, semantic_type = !e}> {
                    talos.sv.expression.element_select <{node_id = 73 : i64, semantic_type = !a1}> {
                      talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "m", referenced_symbol = @r::@i::@t::@D::@dm, semantic_type = !a2}> {}
                      talos.sv.expression.integer_literal <{constant_value = "1", node_id = 75 : i64, semantic_type = !i}> {}
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 76 : i64, semantic_type = !i}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "3'd5", node_id = 77 : i64, semantic_type = !b3}> {}
                }
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 78 : i64}> {
                talos.sv.expression.binary_op <{node_id = 79 : i64, operator_kind = 9 : i32, semantic_type = !b}> {
                  talos.sv.expression.member_access <{node_id = 80 : i64, referenced_path = "x", referenced_symbol = @r::@i::@t::@st::@fx, semantic_type = !e}> attributes {field_ordinal = 0 : i64} {
                    talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "p", referenced_symbol = @r::@i::@t::@D::@dp, semantic_type = !p}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "3'd5", node_id = 82 : i64, semantic_type = !b3}> {}
                }
              }
            }
          }
          talos.sv.symbol.constraint_block @dc1 <{name = "c1", node_id = 83 : i64}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 84 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 85 : i64}> {
                talos.sv.expression.binary_op <{node_id = 86 : i64, operator_kind = 10 : i32, semantic_type = !b}> {
                  talos.sv.expression.named_value <{node_id = 87 : i64, referenced_path = "x", referenced_symbol = @r::@i::@t::@D::@dx, semantic_type = !i}> {}
                  talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "x", referenced_symbol = @r::@i::@t::@D::@dx, semantic_type = !i}> {}
                }
              }
            }
          }
        }

        talos.sv.symbol.variable @vk <{lifetime = 1 : i32, name = "vk", node_id = 100 : i64, semantic_type = !cK}> {}
        talos.sv.symbol.variable @vd <{lifetime = 1 : i32, name = "vd", node_id = 101 : i64, semantic_type = !cD}> {}
        talos.sv.symbol.variable @idx <{lifetime = 1 : i32, name = "idx", node_id = 102 : i64, semantic_type = !i}> {}

        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "t", node_id = 103 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 104 : i64}> {
            // Positive: sibling element/member disables and mode(1) calls.
            talos.sv.statement.expression_statement <{node_id = 110 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 111 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.element_select <{node_id = 112 : i64, semantic_type = !e}> {
                  talos.sv.expression.member_access <{node_id = 113 : i64, referenced_path = "a", referenced_symbol = @r::@i::@t::@K::@ka, semantic_type = !a1}> {
                    talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "vk", referenced_symbol = @r::@i::@t::@vk, semantic_type = !cK}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 115 : i64, semantic_type = !i}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 116 : i64, semantic_type = !i}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 120 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 121 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.element_select <{node_id = 122 : i64, semantic_type = !e}> {
                  talos.sv.expression.element_select <{node_id = 123 : i64, semantic_type = !a1}> {
                    talos.sv.expression.member_access <{node_id = 124 : i64, referenced_path = "m", referenced_symbol = @r::@i::@t::@K::@km, semantic_type = !a2}> {
                      talos.sv.expression.named_value <{node_id = 125 : i64, referenced_path = "vk", referenced_symbol = @r::@i::@t::@vk, semantic_type = !cK}> {}
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 126 : i64, semantic_type = !i}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 127 : i64, semantic_type = !i}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 128 : i64, semantic_type = !i}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 130 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 131 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.member_access <{node_id = 132 : i64, referenced_path = "y", referenced_symbol = @r::@i::@t::@st::@fy, semantic_type = !e}> attributes {field_ordinal = 1 : i64} {
                  talos.sv.expression.member_access <{node_id = 133 : i64, referenced_path = "p", referenced_symbol = @r::@i::@t::@K::@kp, semantic_type = !p}> {
                    talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "vk", referenced_symbol = @r::@i::@t::@vk, semantic_type = !cK}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 135 : i64, semantic_type = !i}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 140 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 141 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.member_access <{node_id = 142 : i64, referenced_path = "v", referenced_symbol = @r::@i::@t::@K::@kv, semantic_type = !e}> {
                  talos.sv.expression.named_value <{node_id = 143 : i64, referenced_path = "vk", referenced_symbol = @r::@i::@t::@vk, semantic_type = !cK}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 144 : i64, semantic_type = !i}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 150 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "constraint_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 151 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.member_access <{node_id = 152 : i64, referenced_path = "c", referenced_symbol = @r::@i::@t::@K::@kc, semantic_type = !talos.void}> {
                  talos.sv.expression.named_value <{node_id = 153 : i64, referenced_path = "vk", referenced_symbol = @r::@i::@t::@vk, semantic_type = !cK}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 154 : i64, semantic_type = !i}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 160 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "constraint_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 161 : i64, referenced_symbol = @r::@i::@t::@K::@kcm, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 162 : i64, referenced_path = "vk", referenced_symbol = @r::@i::@t::@vk, semantic_type = !cK}> {}
                talos.sv.expression.named_value <{node_id = 163 : i64, referenced_path = "ON", referenced_symbol = @r::@i::@t::@ON, semantic_type = !b}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 165 : i64}> {
              // expected-warning @below {{these constraints cannot all hold}}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 166 : i64, semantic_type = !i, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 167 : i64, referenced_path = "vk", referenced_symbol = @r::@i::@t::@vk, semantic_type = !cK}> {}
              }
            }

            // Negative: matching element, dynamic index/column, matching member,
            // and dynamic constraint_mode suppress warnings.
            talos.sv.statement.expression_statement <{node_id = 200 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 201 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.element_select <{node_id = 202 : i64, semantic_type = !e}> {
                  talos.sv.expression.member_access <{node_id = 203 : i64, referenced_path = "a", referenced_symbol = @r::@i::@t::@D::@da, semantic_type = !a1}> {
                    talos.sv.expression.named_value <{node_id = 204 : i64, referenced_path = "vd", referenced_symbol = @r::@i::@t::@vd, semantic_type = !cD}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 205 : i64, semantic_type = !i}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 206 : i64, semantic_type = !i}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 207 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 208 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.element_select <{node_id = 209 : i64, semantic_type = !e}> {
                  talos.sv.expression.member_access <{node_id = 210 : i64, referenced_path = "d", referenced_symbol = @r::@i::@t::@D::@dd, semantic_type = !a1}> {
                    talos.sv.expression.named_value <{node_id = 211 : i64, referenced_path = "vd", referenced_symbol = @r::@i::@t::@vd, semantic_type = !cD}> {}
                  }
                  talos.sv.expression.named_value <{node_id = 212 : i64, referenced_path = "idx", referenced_symbol = @r::@i::@t::@idx, semantic_type = !i}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 213 : i64, semantic_type = !i}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 214 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 215 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.element_select <{node_id = 216 : i64, semantic_type = !e}> {
                  talos.sv.expression.element_select <{node_id = 217 : i64, semantic_type = !a1}> {
                    talos.sv.expression.member_access <{node_id = 218 : i64, referenced_path = "m", referenced_symbol = @r::@i::@t::@D::@dm, semantic_type = !a2}> {
                      talos.sv.expression.named_value <{node_id = 219 : i64, referenced_path = "vd", referenced_symbol = @r::@i::@t::@vd, semantic_type = !cD}> {}
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 220 : i64, semantic_type = !i}> {}
                  }
                  talos.sv.expression.named_value <{node_id = 221 : i64, referenced_path = "idx", referenced_symbol = @r::@i::@t::@idx, semantic_type = !i}> {}
                }
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 222 : i64, semantic_type = !i}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 223 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 224 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.member_access <{node_id = 225 : i64, referenced_path = "x", referenced_symbol = @r::@i::@t::@st::@fx, semantic_type = !e}> attributes {field_ordinal = 0 : i64} {
                  talos.sv.expression.member_access <{node_id = 226 : i64, referenced_path = "p", referenced_symbol = @r::@i::@t::@D::@dp, semantic_type = !p}> {
                    talos.sv.expression.named_value <{node_id = 227 : i64, referenced_path = "vd", referenced_symbol = @r::@i::@t::@vd, semantic_type = !cD}> {}
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 228 : i64, semantic_type = !i}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 229 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "constraint_mode", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 230 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.member_access <{node_id = 231 : i64, referenced_path = "c1", referenced_symbol = @r::@i::@t::@D::@dc1, semantic_type = !talos.void}> {
                  talos.sv.expression.named_value <{node_id = 232 : i64, referenced_path = "vd", referenced_symbol = @r::@i::@t::@vd, semantic_type = !cD}> {}
                }
                talos.sv.expression.named_value <{node_id = 233 : i64, referenced_path = "idx", referenced_symbol = @r::@i::@t::@idx, semantic_type = !i}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 234 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, is_void_casted, node_id = 235 : i64, semantic_type = !i, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 236 : i64, referenced_path = "vd", referenced_symbol = @r::@i::@t::@vd, semantic_type = !cD}> {}
              }
            }
          }
        }
      }
    }
  }
}
