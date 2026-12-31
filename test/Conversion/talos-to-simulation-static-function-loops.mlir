// RUN: talos-opt %s --lower-talos-to-sim=opt-level=1 | FileCheck %s
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s --check-prefix=O0

// A static output argument written completely by one counted for-loop (16384
// single bits or indexed part-selects +:) needs no persistent storage at -O1,
// while -O0 keeps storage (IEEE 1800-2023 12.7.1, 13.4.2). A foreach over an
// unpacked array, a gap (7 of 8 bits), a one-sided if, or a modified counter
// (extra i++) still retain storage at -O1.

// O0-LABEL: simulation.func private @unit_0(
// O0-COUNT-2: simulation.context.storage
// O0-LABEL: simulation.func private @unit_1(

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NOT: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-COUNT-4: simulation.context.storage
// CHECK-NOT: simulation.context.storage
// CHECK-LABEL: simulation.func private @unit_2(

!i = !talos.integral<32, true, false, 31 : 0, int>
!b = !talos.integral<1, false, false, 0 : 0, bit>
!u4 = !talos.ranged_packed_array<3 : 0 x !b>
!u8 = !talos.ranged_packed_array<7 : 0 x !b>
!u16k = !talos.ranged_packed_array<16383 : 0 x !b>
!ua = !talos.ranged_unpacked_array<0 : 1 x !u4>

module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", node_id = 3 : i64}> {
        // unit_0: full 16384-bit loop (y1) and indexed part-select loop (y2).
        talos.sv.symbol.subroutine @ok <{default_lifetime = 1 : i32, hierarchical_name = "t.ok", node_id = 10 : i64, semantic_type = !talos.subroutine<(!b, !u16k, !u8) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 11 : i64}> {
            talos.sv.statement.block <{block_symbol = @r::@t::@b::@ok::@b1, is_implicit_loop_scope, node_id = 12 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 13 : i64, referenced_path = "i", referenced_symbol = @r::@t::@b::@ok::@b1::@i1}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 14 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 15 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "i", referenced_symbol = @r::@t::@b::@ok::@b1::@i1, semantic_type = !i}> {}
                  talos.sv.expression.integer_literal <{constant_value = "16384", node_id = 17 : i64, semantic_type = !i}> {}
                }
                talos.sv.expression.unary_op <{node_id = 18 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "i", referenced_symbol = @r::@t::@b::@ok::@b1::@i1, semantic_type = !i}> {}
                }
                talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !b}> {
                    talos.sv.expression.element_select <{node_id = 22 : i64, semantic_type = !b}> {
                      talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "t.ok.y1", referenced_symbol = @r::@t::@b::@ok::@y1, semantic_type = !u16k}> {}
                      talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "i", referenced_symbol = @r::@t::@b::@ok::@b1::@i1, semantic_type = !i}> {}
                    }
                    talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "t.ok.s", referenced_symbol = @r::@t::@b::@ok::@s0, semantic_type = !b}> {}
                  }
                }
              }
            }
            talos.sv.statement.block <{block_symbol = @r::@t::@b::@ok::@b2, is_implicit_loop_scope, node_id = 26 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 27 : i64, referenced_path = "j", referenced_symbol = @r::@t::@b::@ok::@b2::@j1}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 28 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 29 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
                  talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "j", referenced_symbol = @r::@t::@b::@ok::@b2::@j1, semantic_type = !i}> {}
                  talos.sv.expression.integer_literal <{constant_value = "2", node_id = 31 : i64, semantic_type = !i}> {}
                }
                talos.sv.expression.unary_op <{node_id = 32 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "j", referenced_symbol = @r::@t::@b::@ok::@b2::@j1, semantic_type = !i}> {}
                }
                talos.sv.statement.expression_statement <{node_id = 34 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 35 : i64, semantic_type = !u4}> {
                    talos.sv.expression.range_select <{node_id = 36 : i64, selection_kind = 1 : i32, semantic_type = !u4}> {
                      talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "t.ok.y2", referenced_symbol = @r::@t::@b::@ok::@y2, semantic_type = !u8}> {}
                      talos.sv.expression.binary_op <{node_id = 38 : i64, operator_kind = 2 : i32, semantic_type = !i}> {
                        talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "j", referenced_symbol = @r::@t::@b::@ok::@b2::@j1, semantic_type = !i}> {}
                        talos.sv.expression.integer_literal <{constant_value = "4", node_id = 40 : i64, semantic_type = !i}> {}
                      }
                      talos.sv.expression.integer_literal <{constant_value = "4", node_id = 41 : i64, semantic_type = !i}> {}
                    }
                    talos.sv.expression.conversion <{node_id = 42 : i64, semantic_type = !u4}> {
                      talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "t.ok.s", referenced_symbol = @r::@t::@b::@ok::@s0, semantic_type = !b}> {}
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s0 <{direction = 0 : i32, hierarchical_name = "t.ok.s", node_id = 44 : i64, semantic_type = !b}> {}
          talos.sv.symbol.formal_argument @y1 <{direction = 1 : i32, hierarchical_name = "t.ok.y1", node_id = 45 : i64, semantic_type = !u16k}> {}
          talos.sv.symbol.formal_argument @y2 <{direction = 1 : i32, hierarchical_name = "t.ok.y2", node_id = 46 : i64, semantic_type = !u8}> {}
          talos.sv.symbol.statement_block @b1 <{block_kind = 0 : i32, node_id = 47 : i64}> {
            talos.sv.symbol.variable @i1 <{node_id = 48 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 49 : i64, semantic_type = !i}> {}
            }
          }
          talos.sv.symbol.statement_block @b2 <{block_kind = 0 : i32, node_id = 50 : i64}> {
            talos.sv.symbol.variable @j1 <{node_id = 51 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 52 : i64, semantic_type = !i}> {}
            }
          }
        }

        // unit_1: foreach/unpacked (yr), 7-of-8 gap (y7), one-sided if (yb), extra i++ (yt).
        talos.sv.symbol.subroutine @keep <{default_lifetime = 1 : i32, hierarchical_name = "t.keep", node_id = 60 : i64, semantic_type = !talos.subroutine<(!b, !ua, !u8, !u8, !u8) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 61 : i64}> {
            talos.sv.statement.block <{block_symbol = @r::@t::@b::@keep::@br, is_implicit_loop_scope, node_id = 62 : i64}> {
              talos.sv.statement.foreach_loop <{loop_dimensions = [{has_iterator = true, has_static_range = true, iterator_path = "ir", iterator_symbol = @r::@t::@b::@keep::@br::@ir, iterator_type = !i, left = 0 : i64, right = 1 : i64}], node_id = 63 : i64}> {
                talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "t.keep.yr", referenced_symbol = @r::@t::@b::@keep::@yr, semantic_type = !ua}> {}
                talos.sv.statement.block <{block_symbol = @r::@t::@b::@keep::@brj, is_implicit_loop_scope, node_id = 65 : i64}> {
                  talos.sv.statement.variable_declaration <{node_id = 66 : i64, referenced_path = "jr", referenced_symbol = @r::@t::@b::@keep::@brj::@jr}> {}
                  talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 67 : i64, step_count = 1 : i64}> {
                    talos.sv.expression.binary_op <{node_id = 68 : i64, operator_kind = 13 : i32, semantic_type = !b}> {
                      talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "jr", referenced_symbol = @r::@t::@b::@keep::@brj::@jr, semantic_type = !i}> {}
                      talos.sv.expression.integer_literal <{constant_value = "0", node_id = 70 : i64, semantic_type = !i}> {}
                    }
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 71 : i64, operator_kind = 1 : i32, semantic_type = !i}> {
                      talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "jr", referenced_symbol = @r::@t::@b::@keep::@brj::@jr, semantic_type = !i}> {}
                      talos.sv.expression.binary_op <{node_id = 73 : i64, operator_kind = 1 : i32, semantic_type = !i}> {
                        talos.sv.expression.l_value_reference <{node_id = 74 : i64, semantic_type = !i}> {}
                        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 75 : i64, semantic_type = !i}> {}
                      }
                    }
                    talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 76 : i64}> {
                      talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "t.keep.s", referenced_symbol = @r::@t::@b::@keep::@s1, semantic_type = !b}> {}
                      talos.sv.statement.expression_statement <{node_id = 78 : i64}> {
                        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 79 : i64, semantic_type = !b}> {
                          talos.sv.expression.element_select <{node_id = 80 : i64, semantic_type = !b}> {
                            talos.sv.expression.element_select <{node_id = 81 : i64, semantic_type = !u4}> {
                              talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "t.keep.yr", referenced_symbol = @r::@t::@b::@keep::@yr, semantic_type = !ua}> {}
                              talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "ir", referenced_symbol = @r::@t::@b::@keep::@br::@ir, semantic_type = !i}> {}
                            }
                            talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "jr", referenced_symbol = @r::@t::@b::@keep::@brj::@jr, semantic_type = !i}> {}
                          }
                          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 85 : i64, semantic_type = !b}> {}
                        }
                      }
                      talos.sv.statement.expression_statement <{node_id = 86 : i64}> {
                        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 87 : i64, semantic_type = !b}> {
                          talos.sv.expression.element_select <{node_id = 88 : i64, semantic_type = !b}> {
                            talos.sv.expression.element_select <{node_id = 89 : i64, semantic_type = !u4}> {
                              talos.sv.expression.named_value <{node_id = 90 : i64, referenced_path = "t.keep.yr", referenced_symbol = @r::@t::@b::@keep::@yr, semantic_type = !ua}> {}
                              talos.sv.expression.named_value <{node_id = 91 : i64, referenced_path = "ir", referenced_symbol = @r::@t::@b::@keep::@br::@ir, semantic_type = !i}> {}
                            }
                            talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "jr", referenced_symbol = @r::@t::@b::@keep::@brj::@jr, semantic_type = !i}> {}
                          }
                          talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 93 : i64, semantic_type = !b}> {}
                        }
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.block <{block_symbol = @r::@t::@b::@keep::@b7, is_implicit_loop_scope, node_id = 100 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 101 : i64, referenced_path = "i7", referenced_symbol = @r::@t::@b::@keep::@b7::@i7}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 102 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 103 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
                  talos.sv.expression.named_value <{node_id = 104 : i64, referenced_path = "i7", referenced_symbol = @r::@t::@b::@keep::@b7::@i7, semantic_type = !i}> {}
                  talos.sv.expression.integer_literal <{constant_value = "7", node_id = 105 : i64, semantic_type = !i}> {}
                }
                talos.sv.expression.unary_op <{node_id = 106 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                  talos.sv.expression.named_value <{node_id = 107 : i64, referenced_path = "i7", referenced_symbol = @r::@t::@b::@keep::@b7::@i7, semantic_type = !i}> {}
                }
                talos.sv.statement.expression_statement <{node_id = 108 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 109 : i64, semantic_type = !b}> {
                    talos.sv.expression.element_select <{node_id = 110 : i64, semantic_type = !b}> {
                      talos.sv.expression.named_value <{node_id = 111 : i64, referenced_path = "t.keep.y7", referenced_symbol = @r::@t::@b::@keep::@y7, semantic_type = !u8}> {}
                      talos.sv.expression.named_value <{node_id = 112 : i64, referenced_path = "i7", referenced_symbol = @r::@t::@b::@keep::@b7::@i7, semantic_type = !i}> {}
                    }
                    talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "t.keep.s", referenced_symbol = @r::@t::@b::@keep::@s1, semantic_type = !b}> {}
                  }
                }
              }
            }
            talos.sv.statement.block <{block_symbol = @r::@t::@b::@keep::@bb, is_implicit_loop_scope, node_id = 120 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 121 : i64, referenced_path = "ib", referenced_symbol = @r::@t::@b::@keep::@bb::@ib}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 122 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 123 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
                  talos.sv.expression.named_value <{node_id = 124 : i64, referenced_path = "ib", referenced_symbol = @r::@t::@b::@keep::@bb::@ib, semantic_type = !i}> {}
                  talos.sv.expression.integer_literal <{constant_value = "8", node_id = 125 : i64, semantic_type = !i}> {}
                }
                talos.sv.expression.unary_op <{node_id = 126 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                  talos.sv.expression.named_value <{node_id = 127 : i64, referenced_path = "ib", referenced_symbol = @r::@t::@b::@keep::@bb::@ib, semantic_type = !i}> {}
                }
                talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 128 : i64}> {
                  talos.sv.expression.named_value <{node_id = 129 : i64, referenced_path = "t.keep.s", referenced_symbol = @r::@t::@b::@keep::@s1, semantic_type = !b}> {}
                  talos.sv.statement.expression_statement <{node_id = 130 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 131 : i64, semantic_type = !b}> {
                      talos.sv.expression.element_select <{node_id = 132 : i64, semantic_type = !b}> {
                        talos.sv.expression.named_value <{node_id = 133 : i64, referenced_path = "t.keep.yb", referenced_symbol = @r::@t::@b::@keep::@yb, semantic_type = !u8}> {}
                        talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "ib", referenced_symbol = @r::@t::@b::@keep::@bb::@ib, semantic_type = !i}> {}
                      }
                      talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 135 : i64, semantic_type = !b}> {}
                    }
                  }
                }
              }
            }
            talos.sv.statement.block <{block_symbol = @r::@t::@b::@keep::@bt, is_implicit_loop_scope, node_id = 140 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 141 : i64, referenced_path = "it", referenced_symbol = @r::@t::@b::@keep::@bt::@it}> {}
              talos.sv.statement.for_loop <{has_condition = true, has_local_variables = true, initializer_count = 0 : i64, node_id = 142 : i64, step_count = 1 : i64}> {
                talos.sv.expression.binary_op <{node_id = 143 : i64, operator_kind = 16 : i32, semantic_type = !b}> {
                  talos.sv.expression.named_value <{node_id = 144 : i64, referenced_path = "it", referenced_symbol = @r::@t::@b::@keep::@bt::@it, semantic_type = !i}> {}
                  talos.sv.expression.integer_literal <{constant_value = "8", node_id = 145 : i64, semantic_type = !i}> {}
                }
                talos.sv.expression.unary_op <{node_id = 146 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                  talos.sv.expression.named_value <{node_id = 147 : i64, referenced_path = "it", referenced_symbol = @r::@t::@b::@keep::@bt::@it, semantic_type = !i}> {}
                }
                talos.sv.statement.list <{node_id = 148 : i64}> {
                  talos.sv.statement.expression_statement <{node_id = 149 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 150 : i64, semantic_type = !b}> {
                      talos.sv.expression.element_select <{node_id = 151 : i64, semantic_type = !b}> {
                        talos.sv.expression.named_value <{node_id = 152 : i64, referenced_path = "t.keep.yt", referenced_symbol = @r::@t::@b::@keep::@yt, semantic_type = !u8}> {}
                        talos.sv.expression.named_value <{node_id = 153 : i64, referenced_path = "it", referenced_symbol = @r::@t::@b::@keep::@bt::@it, semantic_type = !i}> {}
                      }
                      talos.sv.expression.named_value <{node_id = 154 : i64, referenced_path = "t.keep.s", referenced_symbol = @r::@t::@b::@keep::@s1, semantic_type = !b}> {}
                    }
                  }
                  talos.sv.statement.expression_statement <{node_id = 155 : i64}> {
                    talos.sv.expression.unary_op <{node_id = 156 : i64, operator_kind = 12 : i32, semantic_type = !i}> {
                      talos.sv.expression.named_value <{node_id = 157 : i64, referenced_path = "it", referenced_symbol = @r::@t::@b::@keep::@bt::@it, semantic_type = !i}> {}
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s1 <{direction = 0 : i32, hierarchical_name = "t.keep.s", node_id = 160 : i64, semantic_type = !b}> {}
          talos.sv.symbol.formal_argument @yr <{direction = 1 : i32, hierarchical_name = "t.keep.yr", node_id = 161 : i64, semantic_type = !ua}> {}
          talos.sv.symbol.formal_argument @y7 <{direction = 1 : i32, hierarchical_name = "t.keep.y7", node_id = 162 : i64, semantic_type = !u8}> {}
          talos.sv.symbol.formal_argument @yb <{direction = 1 : i32, hierarchical_name = "t.keep.yb", node_id = 163 : i64, semantic_type = !u8}> {}
          talos.sv.symbol.formal_argument @yt <{direction = 1 : i32, hierarchical_name = "t.keep.yt", node_id = 164 : i64, semantic_type = !u8}> {}
          talos.sv.symbol.statement_block @br <{block_kind = 0 : i32, node_id = 165 : i64}> {
            talos.sv.symbol.iterator @ir <{array_type = !ua, index_method_name = "", node_id = 166 : i64}> {}
          }
          talos.sv.symbol.statement_block @brj <{block_kind = 0 : i32, node_id = 167 : i64}> {
            talos.sv.symbol.variable @jr <{node_id = 168 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "3", node_id = 169 : i64, semantic_type = !i}> {}
            }
          }
          talos.sv.symbol.statement_block @b7 <{block_kind = 0 : i32, node_id = 170 : i64}> {
            talos.sv.symbol.variable @i7 <{node_id = 171 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 172 : i64, semantic_type = !i}> {}
            }
          }
          talos.sv.symbol.statement_block @bb <{block_kind = 0 : i32, node_id = 173 : i64}> {
            talos.sv.symbol.variable @ib <{node_id = 174 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 175 : i64, semantic_type = !i}> {}
            }
          }
          talos.sv.symbol.statement_block @bt <{block_kind = 0 : i32, node_id = 176 : i64}> {
            talos.sv.symbol.variable @it <{node_id = 177 : i64, semantic_type = !i}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 178 : i64, semantic_type = !i}> {}
            }
          }
        }

        talos.sv.symbol.variable @w <{hierarchical_name = "t.w", lifetime = 1 : i32, node_id = 200 : i64, semantic_type = !u16k}> {}
        talos.sv.symbol.variable @a <{hierarchical_name = "t.a", lifetime = 1 : i32, node_id = 201 : i64, semantic_type = !u8}> {}
        talos.sv.symbol.variable @u <{hierarchical_name = "t.u", lifetime = 1 : i32, node_id = 202 : i64, semantic_type = !ua}> {}
        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "t", node_id = 203 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 204 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 205 : i64}> {
              talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "ok", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 206 : i64, referenced_symbol = @r::@t::@b::@ok, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 207 : i64, semantic_type = !b}> {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 208 : i64, semantic_type = !u16k}> {
                  talos.sv.expression.named_value <{node_id = 209 : i64, referenced_path = "t.w", referenced_symbol = @r::@t::@b::@w, semantic_type = !u16k}> {}
                  talos.sv.expression.empty_argument <{node_id = 210 : i64, semantic_type = !u16k}> {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 211 : i64, semantic_type = !u8}> {
                  talos.sv.expression.named_value <{node_id = 212 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !u8}> {}
                  talos.sv.expression.empty_argument <{node_id = 213 : i64, semantic_type = !u8}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 220 : i64}> {
              talos.sv.expression.call <{argument_count = 5 : i64, callee_name = "keep", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 221 : i64, referenced_symbol = @r::@t::@b::@keep, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 222 : i64, semantic_type = !b}> {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 223 : i64, semantic_type = !ua}> {
                  talos.sv.expression.named_value <{node_id = 224 : i64, referenced_path = "t.u", referenced_symbol = @r::@t::@b::@u, semantic_type = !ua}> {}
                  talos.sv.expression.empty_argument <{node_id = 225 : i64, semantic_type = !ua}> {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 226 : i64, semantic_type = !u8}> {
                  talos.sv.expression.named_value <{node_id = 227 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !u8}> {}
                  talos.sv.expression.empty_argument <{node_id = 228 : i64, semantic_type = !u8}> {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 229 : i64, semantic_type = !u8}> {
                  talos.sv.expression.named_value <{node_id = 230 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !u8}> {}
                  talos.sv.expression.empty_argument <{node_id = 231 : i64, semantic_type = !u8}> {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 232 : i64, semantic_type = !u8}> {
                  talos.sv.expression.named_value <{node_id = 233 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !u8}> {}
                  talos.sv.expression.empty_argument <{node_id = 234 : i64, semantic_type = !u8}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
