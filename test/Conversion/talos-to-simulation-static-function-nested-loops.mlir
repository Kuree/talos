// RUN: talos-opt %s --lower-talos-to-sim=opt-level=1 | FileCheck %s

// A static output argument written completely by a nest of plain counted for
// loops, or by a counted for loop whose counter is only read (including as an
// input argument of a call), needs no persistent storage copy (IEEE 1800-2023
// 12.7.1, 13.4.2, 13.5.1, 13.5.2). A ref or inout argument, a gap in the loop
// nest, or branches that traverse the nest in opposite orders still retain it.

// ok: nested 2D (ascending x descending), linear 4*i+j, and input call arg.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-NOT: simulation.context.storage
// keep: ref arg (yr), inout arg (yi), loop gap (yg), opposite-order branches (yv).
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-COUNT-4: simulation.context.storage
// CHECK-NOT: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_5(

!i = !talos.integral<32, true, false, 31 : 0, int>
!b = !talos.integral<1, false, false, 0 : 0, bit>
!u4 = !talos.ranged_packed_array<3 : 0 x !b>
!u16 = !talos.ranged_packed_array<15 : 0 x !b>
!grid = !talos.ranged_packed_array<3 : 0 x !u4>

module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 3 : i64}> {
        // Helpers: inv(input int), br(ref int), bi(inout int).
        talos.sv.symbol.subroutine @f0 <{hierarchical_name = "t.inv", node_id = 10 : i64, semantic_type = !talos.subroutine<(!i) -> !b, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 11 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 12 : i64, semantic_type = !b}> {}
          }
          talos.sv.symbol.formal_argument @k0 <{direction = 0 : i32, hierarchical_name = "t.inv.k", node_id = 13 : i64, semantic_type = !i}> {}
        }
        talos.sv.symbol.subroutine @f1 <{hierarchical_name = "t.br", node_id = 14 : i64, semantic_type = !talos.subroutine<(!i) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 15 : i64}> {}
          talos.sv.symbol.formal_argument @k1 <{direction = 3 : i32, hierarchical_name = "t.br.k", node_id = 16 : i64, semantic_type = !i}> {}
        }
        talos.sv.symbol.subroutine @f2 <{hierarchical_name = "t.bi", node_id = 17 : i64, semantic_type = !talos.subroutine<(!i) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 18 : i64}> {}
          talos.sv.symbol.formal_argument @k2 <{direction = 2 : i32, hierarchical_name = "t.bi.k", node_id = 19 : i64, semantic_type = !i}> {}
        }

        // unit_3: for (i=0; i<4; ++i) { y3[i]=inv(i); for (j=3; j>=0; --j) { y1[i][j]=s; y2[4*i+j]=s; } }
        talos.sv.symbol.subroutine @ok <{default_lifetime = 1 : i32, hierarchical_name = "t.ok", node_id = 20 : i64, semantic_type = !talos.subroutine<(!b, !grid, !u16, !u4) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.block <{block_symbol = @r::@t::@b::@ok::@b3a, is_implicit_loop_scope, node_id = 21 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 22 : i64, referenced_path = "i", referenced_symbol = @r::@t::@b::@ok::@b3a::@i3}> {}
            talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 23 : i64, step_count = 1 : i64}> {
              talos.sv.expression.binary_op <{node_id = 24 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "i", referenced_symbol = @r::@t::@b::@ok::@b3a::@i3, semantic_type = !i}> {}
                talos.sv.expression.integer_literal <{constant_value = "4", node_id = 26 : i64, semantic_type = !i}> {}
              }
              talos.sv.expression.unary_op <{node_id = 27 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "i", referenced_symbol = @r::@t::@b::@ok::@b3a::@i3, semantic_type = !i}> {}
              }
              talos.sv.statement.list <{node_id = 29 : i64}> {
                talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !b}> {
                    talos.sv.expression.element_select <{node_id = 32 : i64, semantic_type = !b}> {
                      talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "t.ok.y3", referenced_symbol = @r::@t::@b::@ok::@y3, semantic_type = !u4}> {}
                      talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "i", referenced_symbol = @r::@t::@b::@ok::@b3a::@i3, semantic_type = !i}> {}
                    }
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "inv", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 35 : i64, referenced_symbol = @r::@t::@b::@f0, semantic_type = !b, subroutine_kind = 0 : i32}> {
                      talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "i", referenced_symbol = @r::@t::@b::@ok::@b3a::@i3, semantic_type = !i}> {}
                    }
                  }
                }
                talos.sv.statement.block <{block_symbol = @r::@t::@b::@ok::@b3b, is_implicit_loop_scope, node_id = 37 : i64}> {
                  talos.sv.statement.variable_declaration <{node_id = 38 : i64, referenced_path = "j", referenced_symbol = @r::@t::@b::@ok::@b3b::@j3}> {}
                  talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 39 : i64, step_count = 1 : i64}> {
                    talos.sv.expression.binary_op <{node_id = 40 : i64, operator_kind = 13 : i32, semantic_type = !b}> {
                      talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "j", referenced_symbol = @r::@t::@b::@ok::@b3b::@j3, semantic_type = !i}> {}
                      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 42 : i64, semantic_type = !i}> {}
                    }
                    talos.sv.expression.unary_op <{node_id = 43 : i64, operator_kind = 13 : i32, semantic_type = !i}> {
                      talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "j", referenced_symbol = @r::@t::@b::@ok::@b3b::@j3, semantic_type = !i}> {}
                    }
                    talos.sv.statement.list <{node_id = 45 : i64}> {
                      talos.sv.statement.expression_statement <{node_id = 46 : i64}> {
                        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !b}> {
                          talos.sv.expression.element_select <{node_id = 48 : i64, semantic_type = !b}> {
                            talos.sv.expression.element_select <{node_id = 49 : i64, semantic_type = !u4}> {
                              talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "t.ok.y1", referenced_symbol = @r::@t::@b::@ok::@y1, semantic_type = !grid}> {}
                              talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "i", referenced_symbol = @r::@t::@b::@ok::@b3a::@i3, semantic_type = !i}> {}
                            }
                            talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "j", referenced_symbol = @r::@t::@b::@ok::@b3b::@j3, semantic_type = !i}> {}
                          }
                          talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "t.ok.s", referenced_symbol = @r::@t::@b::@ok::@s3, semantic_type = !b}> {}
                        }
                      }
                      talos.sv.statement.expression_statement <{node_id = 54 : i64}> {
                        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 55 : i64, semantic_type = !b}> {
                          talos.sv.expression.element_select <{node_id = 56 : i64, semantic_type = !b}> {
                            talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "t.ok.y2", referenced_symbol = @r::@t::@b::@ok::@y2, semantic_type = !u16}> {}
                            talos.sv.expression.binary_op <{node_id = 58 : i64, operator_kind = 0 : i32, semantic_type = !i}> {
                              talos.sv.expression.binary_op <{node_id = 59 : i64, operator_kind = 2 : i32, semantic_type = !i}> {
                                talos.sv.expression.integer_literal <{constant_value = "4", node_id = 60 : i64, semantic_type = !i}> {}
                                talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "i", referenced_symbol = @r::@t::@b::@ok::@b3a::@i3, semantic_type = !i}> {}
                              }
                              talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "j", referenced_symbol = @r::@t::@b::@ok::@b3b::@j3, semantic_type = !i}> {}
                            }
                          }
                          talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "t.ok.s", referenced_symbol = @r::@t::@b::@ok::@s3, semantic_type = !b}> {}
                        }
                      }
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s3 <{direction = 0 : i32, hierarchical_name = "t.ok.s", node_id = 64 : i64, semantic_type = !b}> {}
          talos.sv.symbol.formal_argument @y1 <{direction = 1 : i32, hierarchical_name = "t.ok.y1", node_id = 65 : i64, semantic_type = !grid}> {}
          talos.sv.symbol.formal_argument @y2 <{direction = 1 : i32, hierarchical_name = "t.ok.y2", node_id = 66 : i64, semantic_type = !u16}> {}
          talos.sv.symbol.formal_argument @y3 <{direction = 1 : i32, hierarchical_name = "t.ok.y3", node_id = 67 : i64, semantic_type = !u4}> {}
          talos.sv.symbol.statement_block @b3a <{block_kind = 0 : i32, node_id = 68 : i64}> {
            talos.sv.symbol.variable @i3 <{node_id = 69 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 70 : i64, semantic_type = !i}> {}
            }
          }
          talos.sv.symbol.statement_block @b3b <{block_kind = 0 : i32, node_id = 71 : i64}> {
            talos.sv.symbol.variable @j3 <{node_id = 72 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "3", node_id = 73 : i64, semantic_type = !i}> {}
            }
          }
        }

        // unit_4: ref arg (yr), inout arg (yi), loop gap (yg), opposite-order branches (yv).
        talos.sv.symbol.subroutine @keep <{default_lifetime = 1 : i32, hierarchical_name = "t.keep", node_id = 100 : i64, semantic_type = !talos.subroutine<(!b, !u4, !u4, !grid, !grid) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 101 : i64}> {
            talos.sv.statement.block <{block_symbol = @r::@t::@b::@keep::@bk1, is_implicit_loop_scope, node_id = 102 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 103 : i64, referenced_path = "ir", referenced_symbol = @r::@t::@b::@keep::@bk1::@ir}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 104 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 105 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
                  talos.sv.expression.named_value <{node_id = 106 : i64, referenced_path = "ir", referenced_symbol = @r::@t::@b::@keep::@bk1::@ir, semantic_type = !i}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4", node_id = 107 : i64, semantic_type = !i}> {}
                }
                talos.sv.expression.unary_op <{node_id = 108 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                  talos.sv.expression.named_value <{node_id = 109 : i64, referenced_path = "ir", referenced_symbol = @r::@t::@b::@keep::@bk1::@ir, semantic_type = !i}> {}
                }
                talos.sv.statement.list <{node_id = 110 : i64}> {
                  talos.sv.statement.expression_statement <{node_id = 111 : i64}> {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "br", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 112 : i64, referenced_symbol = @r::@t::@b::@f1, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                      talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "ir", referenced_symbol = @r::@t::@b::@keep::@bk1::@ir, semantic_type = !i}> {}
                    }
                  }
                  talos.sv.statement.expression_statement <{node_id = 114 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 115 : i64, semantic_type = !b}> {
                      talos.sv.expression.element_select <{node_id = 116 : i64, semantic_type = !b}> {
                        talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "t.keep.yr", referenced_symbol = @r::@t::@b::@keep::@yr, semantic_type = !u4}> {}
                        talos.sv.expression.named_value <{node_id = 118 : i64, referenced_path = "ir", referenced_symbol = @r::@t::@b::@keep::@bk1::@ir, semantic_type = !i}> {}
                      }
                      talos.sv.expression.named_value <{node_id = 119 : i64, referenced_path = "t.keep.s", referenced_symbol = @r::@t::@b::@keep::@sk, semantic_type = !b}> {}
                    }
                  }
                }
              }
            }
            talos.sv.statement.block <{block_symbol = @r::@t::@b::@keep::@bk2, is_implicit_loop_scope, node_id = 120 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 121 : i64, referenced_path = "ii", referenced_symbol = @r::@t::@b::@keep::@bk2::@ii}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 122 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 123 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
                  talos.sv.expression.named_value <{node_id = 124 : i64, referenced_path = "ii", referenced_symbol = @r::@t::@b::@keep::@bk2::@ii, semantic_type = !i}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4", node_id = 125 : i64, semantic_type = !i}> {}
                }
                talos.sv.expression.unary_op <{node_id = 126 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                  talos.sv.expression.named_value <{node_id = 127 : i64, referenced_path = "ii", referenced_symbol = @r::@t::@b::@keep::@bk2::@ii, semantic_type = !i}> {}
                }
                talos.sv.statement.list <{node_id = 128 : i64}> {
                  talos.sv.statement.expression_statement <{node_id = 129 : i64}> {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "bi", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 130 : i64, referenced_symbol = @r::@t::@b::@f2, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                      talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 131 : i64, semantic_type = !i}> {
                        talos.sv.expression.named_value <{node_id = 132 : i64, referenced_path = "ii", referenced_symbol = @r::@t::@b::@keep::@bk2::@ii, semantic_type = !i}> {}
                        talos.sv.expression.empty_argument <{node_id = 133 : i64, semantic_type = !i}> {}
                      }
                    }
                  }
                  talos.sv.statement.expression_statement <{node_id = 134 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 135 : i64, semantic_type = !b}> {
                      talos.sv.expression.element_select <{node_id = 136 : i64, semantic_type = !b}> {
                        talos.sv.expression.named_value <{node_id = 137 : i64, referenced_path = "t.keep.yi", referenced_symbol = @r::@t::@b::@keep::@yi, semantic_type = !u4}> {}
                        talos.sv.expression.named_value <{node_id = 138 : i64, referenced_path = "ii", referenced_symbol = @r::@t::@b::@keep::@bk2::@ii, semantic_type = !i}> {}
                      }
                      talos.sv.expression.named_value <{node_id = 139 : i64, referenced_path = "t.keep.s", referenced_symbol = @r::@t::@b::@keep::@sk, semantic_type = !b}> {}
                    }
                  }
                }
              }
            }
            talos.sv.statement.block <{block_symbol = @r::@t::@b::@keep::@bk3, is_implicit_loop_scope, node_id = 140 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 141 : i64, referenced_path = "ig", referenced_symbol = @r::@t::@b::@keep::@bk3::@ig}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 142 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 143 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
                  talos.sv.expression.named_value <{node_id = 144 : i64, referenced_path = "ig", referenced_symbol = @r::@t::@b::@keep::@bk3::@ig, semantic_type = !i}> {}
                  talos.sv.expression.integer_literal <{constant_value = "4", node_id = 145 : i64, semantic_type = !i}> {}
                }
                talos.sv.expression.unary_op <{node_id = 146 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                  talos.sv.expression.named_value <{node_id = 147 : i64, referenced_path = "ig", referenced_symbol = @r::@t::@b::@keep::@bk3::@ig, semantic_type = !i}> {}
                }
                talos.sv.statement.list <{node_id = 148 : i64}> {
                  talos.sv.statement.block <{block_symbol = @r::@t::@b::@keep::@bk4, is_implicit_loop_scope, node_id = 149 : i64}> {
                    talos.sv.statement.variable_declaration <{node_id = 150 : i64, referenced_path = "jg", referenced_symbol = @r::@t::@b::@keep::@bk4::@jg}> {}
                    talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 151 : i64, step_count = 1 : i64}> {
                      talos.sv.expression.binary_op <{node_id = 152 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
                        talos.sv.expression.named_value <{node_id = 153 : i64, referenced_path = "jg", referenced_symbol = @r::@t::@b::@keep::@bk4::@jg, semantic_type = !i}> {}
                        talos.sv.expression.integer_literal <{constant_value = "3", node_id = 154 : i64, semantic_type = !i}> {}
                      }
                      talos.sv.expression.unary_op <{node_id = 155 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                        talos.sv.expression.named_value <{node_id = 156 : i64, referenced_path = "jg", referenced_symbol = @r::@t::@b::@keep::@bk4::@jg, semantic_type = !i}> {}
                      }
                      talos.sv.statement.expression_statement <{node_id = 157 : i64}> {
                        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 158 : i64, semantic_type = !b}> {
                          talos.sv.expression.element_select <{node_id = 159 : i64, semantic_type = !b}> {
                            talos.sv.expression.element_select <{node_id = 160 : i64, semantic_type = !u4}> {
                              talos.sv.expression.named_value <{node_id = 161 : i64, referenced_path = "t.keep.yg", referenced_symbol = @r::@t::@b::@keep::@yg, semantic_type = !grid}> {}
                              talos.sv.expression.named_value <{node_id = 162 : i64, referenced_path = "ig", referenced_symbol = @r::@t::@b::@keep::@bk3::@ig, semantic_type = !i}> {}
                            }
                            talos.sv.expression.named_value <{node_id = 163 : i64, referenced_path = "jg", referenced_symbol = @r::@t::@b::@keep::@bk4::@jg, semantic_type = !i}> {}
                          }
                          talos.sv.expression.named_value <{node_id = 164 : i64, referenced_path = "t.keep.s", referenced_symbol = @r::@t::@b::@keep::@sk, semantic_type = !b}> {}
                        }
                      }
                    }
                  }
                  talos.sv.statement.block <{block_symbol = @r::@t::@b::@keep::@bk5, is_implicit_loop_scope, node_id = 165 : i64}> {
                    talos.sv.statement.variable_declaration <{node_id = 166 : i64, referenced_path = "jv", referenced_symbol = @r::@t::@b::@keep::@bk5::@jv}> {}
                    talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 167 : i64, step_count = 1 : i64}> {
                      talos.sv.expression.binary_op <{node_id = 168 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
                        talos.sv.expression.named_value <{node_id = 169 : i64, referenced_path = "jv", referenced_symbol = @r::@t::@b::@keep::@bk5::@jv, semantic_type = !i}> {}
                        talos.sv.expression.integer_literal <{constant_value = "4", node_id = 170 : i64, semantic_type = !i}> {}
                      }
                      talos.sv.expression.unary_op <{node_id = 171 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                        talos.sv.expression.named_value <{node_id = 172 : i64, referenced_path = "jv", referenced_symbol = @r::@t::@b::@keep::@bk5::@jv, semantic_type = !i}> {}
                      }
                      talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 173 : i64}> {
                        talos.sv.expression.named_value <{node_id = 174 : i64, referenced_path = "t.keep.s", referenced_symbol = @r::@t::@b::@keep::@sk, semantic_type = !b}> {}
                        talos.sv.statement.expression_statement <{node_id = 175 : i64}> {
                          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 176 : i64, semantic_type = !b}> {
                            talos.sv.expression.element_select <{node_id = 177 : i64, semantic_type = !b}> {
                              talos.sv.expression.element_select <{node_id = 178 : i64, semantic_type = !u4}> {
                                talos.sv.expression.named_value <{node_id = 179 : i64, referenced_path = "t.keep.yv", referenced_symbol = @r::@t::@b::@keep::@yv, semantic_type = !grid}> {}
                                talos.sv.expression.named_value <{node_id = 180 : i64, referenced_path = "ig", referenced_symbol = @r::@t::@b::@keep::@bk3::@ig, semantic_type = !i}> {}
                              }
                              talos.sv.expression.named_value <{node_id = 181 : i64, referenced_path = "jv", referenced_symbol = @r::@t::@b::@keep::@bk5::@jv, semantic_type = !i}> {}
                            }
                            talos.sv.expression.named_value <{node_id = 182 : i64, referenced_path = "t.keep.s", referenced_symbol = @r::@t::@b::@keep::@sk, semantic_type = !b}> {}
                          }
                        }
                        talos.sv.statement.expression_statement <{node_id = 183 : i64}> {
                          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 184 : i64, semantic_type = !b}> {
                            talos.sv.expression.element_select <{node_id = 185 : i64, semantic_type = !b}> {
                              talos.sv.expression.element_select <{node_id = 186 : i64, semantic_type = !u4}> {
                                talos.sv.expression.named_value <{node_id = 187 : i64, referenced_path = "t.keep.yv", referenced_symbol = @r::@t::@b::@keep::@yv, semantic_type = !grid}> {}
                                talos.sv.expression.binary_op <{node_id = 188 : i64, operator_kind = 1 : i32, semantic_type = !i}> {
                                  talos.sv.expression.integer_literal <{constant_value = "3", node_id = 189 : i64, semantic_type = !i}> {}
                                  talos.sv.expression.named_value <{node_id = 190 : i64, referenced_path = "ig", referenced_symbol = @r::@t::@b::@keep::@bk3::@ig, semantic_type = !i}> {}
                                }
                              }
                              talos.sv.expression.named_value <{node_id = 191 : i64, referenced_path = "jv", referenced_symbol = @r::@t::@b::@keep::@bk5::@jv, semantic_type = !i}> {}
                            }
                            talos.sv.expression.named_value <{node_id = 192 : i64, referenced_path = "t.keep.s", referenced_symbol = @r::@t::@b::@keep::@sk, semantic_type = !b}> {}
                          }
                        }
                      }
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @sk <{direction = 0 : i32, hierarchical_name = "t.keep.s", node_id = 193 : i64, semantic_type = !b}> {}
          talos.sv.symbol.formal_argument @yr <{direction = 1 : i32, hierarchical_name = "t.keep.yr", node_id = 194 : i64, semantic_type = !u4}> {}
          talos.sv.symbol.formal_argument @yi <{direction = 1 : i32, hierarchical_name = "t.keep.yi", node_id = 195 : i64, semantic_type = !u4}> {}
          talos.sv.symbol.formal_argument @yg <{direction = 1 : i32, hierarchical_name = "t.keep.yg", node_id = 196 : i64, semantic_type = !grid}> {}
          talos.sv.symbol.formal_argument @yv <{direction = 1 : i32, hierarchical_name = "t.keep.yv", node_id = 197 : i64, semantic_type = !grid}> {}
          talos.sv.symbol.statement_block @bk1 <{block_kind = 0 : i32, node_id = 198 : i64}> {
            talos.sv.symbol.variable @ir <{node_id = 199 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 200 : i64, semantic_type = !i}> {}
            }
          }
          talos.sv.symbol.statement_block @bk2 <{block_kind = 0 : i32, node_id = 201 : i64}> {
            talos.sv.symbol.variable @ii <{node_id = 202 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 203 : i64, semantic_type = !i}> {}
            }
          }
          talos.sv.symbol.statement_block @bk3 <{block_kind = 0 : i32, node_id = 204 : i64}> {
            talos.sv.symbol.variable @ig <{node_id = 205 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 206 : i64, semantic_type = !i}> {}
            }
          }
          talos.sv.symbol.statement_block @bk4 <{block_kind = 0 : i32, node_id = 207 : i64}> {
            talos.sv.symbol.variable @jg <{node_id = 208 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 209 : i64, semantic_type = !i}> {}
            }
          }
          talos.sv.symbol.statement_block @bk5 <{block_kind = 0 : i32, node_id = 210 : i64}> {
            talos.sv.symbol.variable @jv <{node_id = 211 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 212 : i64, semantic_type = !i}> {}
            }
          }
        }

        talos.sv.symbol.variable @g <{hierarchical_name = "t.g", lifetime = 1 : i32, node_id = 220 : i64, semantic_type = !grid}> {}
        talos.sv.symbol.variable @w <{hierarchical_name = "t.w", lifetime = 1 : i32, node_id = 221 : i64, semantic_type = !u16}> {}
        talos.sv.symbol.variable @q <{hierarchical_name = "t.q", lifetime = 1 : i32, node_id = 222 : i64, semantic_type = !u4}> {}
        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "t", node_id = 223 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 224 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 225 : i64}> {
              talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "ok", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 226 : i64, referenced_symbol = @r::@t::@b::@ok, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 227 : i64, semantic_type = !b}> {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 228 : i64, semantic_type = !grid}> {
                  talos.sv.expression.named_value <{node_id = 229 : i64, referenced_path = "t.g", referenced_symbol = @r::@t::@b::@g, semantic_type = !grid}> {}
                  talos.sv.expression.empty_argument <{node_id = 230 : i64, semantic_type = !grid}> {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 231 : i64, semantic_type = !u16}> {
                  talos.sv.expression.named_value <{node_id = 232 : i64, referenced_path = "t.w", referenced_symbol = @r::@t::@b::@w, semantic_type = !u16}> {}
                  talos.sv.expression.empty_argument <{node_id = 233 : i64, semantic_type = !u16}> {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 234 : i64, semantic_type = !u4}> {
                  talos.sv.expression.named_value <{node_id = 235 : i64, referenced_path = "t.q", referenced_symbol = @r::@t::@b::@q, semantic_type = !u4}> {}
                  talos.sv.expression.empty_argument <{node_id = 236 : i64, semantic_type = !u4}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 240 : i64}> {
              talos.sv.expression.call <{argument_count = 5 : i64, callee_name = "keep", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 241 : i64, referenced_symbol = @r::@t::@b::@keep, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 242 : i64, semantic_type = !b}> {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 243 : i64, semantic_type = !u4}> {
                  talos.sv.expression.named_value <{node_id = 244 : i64, referenced_path = "t.q", referenced_symbol = @r::@t::@b::@q, semantic_type = !u4}> {}
                  talos.sv.expression.empty_argument <{node_id = 245 : i64, semantic_type = !u4}> {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 246 : i64, semantic_type = !u4}> {
                  talos.sv.expression.named_value <{node_id = 247 : i64, referenced_path = "t.q", referenced_symbol = @r::@t::@b::@q, semantic_type = !u4}> {}
                  talos.sv.expression.empty_argument <{node_id = 248 : i64, semantic_type = !u4}> {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 249 : i64, semantic_type = !grid}> {
                  talos.sv.expression.named_value <{node_id = 250 : i64, referenced_path = "t.g", referenced_symbol = @r::@t::@b::@g, semantic_type = !grid}> {}
                  talos.sv.expression.empty_argument <{node_id = 251 : i64, semantic_type = !grid}> {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 252 : i64, semantic_type = !grid}> {
                  talos.sv.expression.named_value <{node_id = 253 : i64, referenced_path = "t.g", referenced_symbol = @r::@t::@b::@g, semantic_type = !grid}> {}
                  talos.sv.expression.empty_argument <{node_id = 254 : i64, semantic_type = !grid}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
