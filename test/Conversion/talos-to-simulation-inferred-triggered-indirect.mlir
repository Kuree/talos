// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// .triggered of an event chosen by ?:, copied into a local variable, or passed
// in an array/struct/container by value propagates to the underlying event
// sources (IEEE 1800-2023 15.5.3).

!b = !talos.integral<1, false, false, 0 : 0, bit>
!i = !talos.integral<32, true, false, 31 : 0, int>
!ev = !talos.event
!qev = !talos.queue<!ev, 0>
!dev = !talos.dynarray<!ev>
!mev = !talos.assoc<!talos.string, !ev, false>
!aev = !talos.ranged_unpacked_array<0 : 1 x !ev>
!sw = !talos.source_aggregate<"t", false, false, false, false, false, false, 0, 96, 96, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, type = !i}, {name = "e", ordinal = 1 : i32, packed_offset = 0 : i64, type = !ev}]>

// NAMES: always_comb {t.arr<0+64>, t.da, t.m, t.q, t.s<0+32>, t.sel, trigger t.a, trigger t.arr<64+64>, trigger t.b, trigger t.da[0], trigger t.m["k"], trigger t.q[0], trigger t.s<32+64>}
// NAMES-NEXT: always_comb {t.sel, trigger t.a, trigger t.b}
// NAMES-NEXT: @* {t.sel, trigger t.a, trigger t.b}
// NAMES-NEXT: always_comb {trigger t.a, trigger t.b}

// Each block watches the underlying events' triggers via computed event watches.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: simulation.suspend.observe

module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{name = "t", node_id = 3 : i64}> {
        talos.sv.type.unpacked_struct_type @tsw <{node_id = 4 : i64, semantic_type = !sw}> {
          talos.sv.symbol.field @fk <{bit_offset = 0 : i64, field_index = 0 : i64, node_id = 5 : i64}> {}
          talos.sv.symbol.field @fe <{bit_offset = 32 : i64, field_index = 1 : i64, node_id = 6 : i64}> {}
        }
        talos.sv.symbol.variable @va <{lifetime = 1 : i32, name = "a", node_id = 10 : i64, semantic_type = !ev}> {}
        talos.sv.symbol.variable @vb <{lifetime = 1 : i32, name = "b", node_id = 11 : i64, semantic_type = !ev}> {}
        talos.sv.symbol.variable @vsel <{lifetime = 1 : i32, name = "sel", node_id = 12 : i64, semantic_type = !b}> {}
        talos.sv.symbol.variable @vq <{lifetime = 1 : i32, name = "q", node_id = 13 : i64, semantic_type = !qev}> {}
        talos.sv.symbol.variable @vda <{lifetime = 1 : i32, name = "da", node_id = 14 : i64, semantic_type = !dev}> {}
        talos.sv.symbol.variable @vm <{lifetime = 1 : i32, name = "m", node_id = 15 : i64, semantic_type = !mev}> {}
        talos.sv.symbol.variable @varr <{hierarchical_name = "t.arr", lifetime = 1 : i32, node_id = 16 : i64, semantic_type = !aev}> {}
        talos.sv.symbol.variable @vs <{hierarchical_name = "t.s", lifetime = 1 : i32, node_id = 17 : i64, semantic_type = !sw}> {}
        talos.sv.symbol.variable @vo <{lifetime = 1 : i32, name = "o", node_id = 18 : i64, semantic_type = !b}> {}

        // take(e, da, m, arr, w): exercises .triggered on scalar, dynarray, assoc, unpacked array, struct args.
        talos.sv.symbol.subroutine @take <{name = "take", node_id = 20 : i64, semantic_type = !talos.subroutine<(!ev, !dev, !mev, !aev, !sw) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.symbol.formal_argument @ae <{direction = 0 : i32, hierarchical_name = "t.take.e", node_id = 21 : i64, semantic_type = !ev}> {}
          talos.sv.symbol.formal_argument @ad <{direction = 0 : i32, hierarchical_name = "t.take.d", node_id = 22 : i64, semantic_type = !dev}> {}
          talos.sv.symbol.formal_argument @am <{direction = 0 : i32, hierarchical_name = "t.take.m", node_id = 23 : i64, semantic_type = !mev}> {}
          talos.sv.symbol.formal_argument @aa <{direction = 0 : i32, hierarchical_name = "t.take.a", node_id = 24 : i64, semantic_type = !aev}> {}
          talos.sv.symbol.formal_argument @aw <{direction = 0 : i32, hierarchical_name = "t.take.w", node_id = 25 : i64, semantic_type = !sw}> {}
          talos.sv.statement.list <{node_id = 26 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@vo, semantic_type = !b}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 30 : i64, semantic_type = !b, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "t.take.e", referenced_symbol = @r::@t::@b::@take::@ae, semantic_type = !ev}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@vo, semantic_type = !b}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 35 : i64, semantic_type = !b, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.element_select <{node_id = 36 : i64, semantic_type = !ev}> {
                    talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "t.take.d", referenced_symbol = @r::@t::@b::@take::@ad, semantic_type = !dev}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 38 : i64, semantic_type = !i}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 40 : i64, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@vo, semantic_type = !b}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 42 : i64, semantic_type = !b, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.element_select <{node_id = 43 : i64, semantic_type = !ev}> {
                    talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "t.take.m", referenced_symbol = @r::@t::@b::@take::@am, semantic_type = !mev}> {}
                    talos.sv.expression.string_literal <{constant_value = "k", node_id = 45 : i64, semantic_type = !talos.string}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 46 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@vo, semantic_type = !b}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 49 : i64, semantic_type = !b, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.element_select <{node_id = 50 : i64, semantic_type = !ev}> {
                    talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "t.take.a", referenced_symbol = @r::@t::@b::@take::@aa, semantic_type = !aev}> {}
                    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 52 : i64, semantic_type = !i}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 53 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 54 : i64, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@vo, semantic_type = !b}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 56 : i64, semantic_type = !b, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.member_access <{node_id = 57 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@tsw::@fe, semantic_type = !ev}> attributes {field_ordinal = 1 : i64} {
                    talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "t.take.w", referenced_symbol = @r::@t::@b::@take::@aw, semantic_type = !sw}> {}
                  }
                }
              }
            }
          }
        }

        // take_q(es): returns es[0].triggered (used for both queue var and '{a, b}).
        talos.sv.symbol.subroutine @take_q <{name = "take_q", node_id = 60 : i64, semantic_type = !talos.subroutine<(!qev) -> !b, false>, subroutine_kind = 0 : i32}> {
          talos.sv.symbol.formal_argument @aq <{direction = 0 : i32, hierarchical_name = "t.take_q.es", node_id = 61 : i64, semantic_type = !qev}> {}
          talos.sv.statement.return <{node_id = 62 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 63 : i64, semantic_type = !b, subroutine_kind = 0 : i32}> {
              talos.sv.expression.element_select <{node_id = 64 : i64, semantic_type = !ev}> {
                talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "t.take_q.es", referenced_symbol = @r::@t::@b::@take_q::@aq, semantic_type = !qev}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 66 : i64, semantic_type = !i}> {}
              }
            }
          }
        }

        // always_comb begin take(sel ? b : a, da, m, arr, s); o = take_q(q); end
        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "t", node_id = 70 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.list <{node_id = 71 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 72 : i64}> {
              talos.sv.expression.call <{argument_count = 5 : i64, callee_name = "take", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 73 : i64, referenced_symbol = @r::@t::@b::@take, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 74 : i64, semantic_type = !ev}> {
                  talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "t.sel", referenced_symbol = @r::@t::@b::@vsel, semantic_type = !b}> {}
                  talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "t.b", referenced_symbol = @r::@t::@b::@vb, semantic_type = !ev}> {}
                  talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@va, semantic_type = !ev}> {}
                }
                talos.sv.expression.named_value <{node_id = 78 : i64, referenced_path = "t.da", referenced_symbol = @r::@t::@b::@vda, semantic_type = !dev}> {}
                talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "t.m", referenced_symbol = @r::@t::@b::@vm, semantic_type = !mev}> {}
                talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "t.arr", referenced_symbol = @r::@t::@b::@varr, semantic_type = !aev}> {}
                talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "t.s", referenced_symbol = @r::@t::@b::@vs, semantic_type = !sw}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 82 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 83 : i64, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@vo, semantic_type = !b}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "take_q", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 85 : i64, referenced_symbol = @r::@t::@b::@take_q, semantic_type = !b, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "t.q", referenced_symbol = @r::@t::@b::@vq, semantic_type = !qev}> {}
                }
              }
            }
          }
        }

        // always_comb begin automatic event tmp = sel ? b : a; o = tmp.triggered; end
        talos.sv.symbol.statement_block @sb1 <{block_kind = 0 : i32, node_id = 90 : i64}> {
          talos.sv.symbol.variable @tmp1 <{node_id = 91 : i64, semantic_type = !ev}> {
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 92 : i64, semantic_type = !ev}> {
              talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "t.sel", referenced_symbol = @r::@t::@b::@vsel, semantic_type = !b}> {}
              talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "t.b", referenced_symbol = @r::@t::@b::@vb, semantic_type = !ev}> {}
              talos.sv.expression.named_value <{node_id = 95 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@va, semantic_type = !ev}> {}
            }
          }
        }
        talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "t", node_id = 96 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.block <{node_id = 97 : i64}> {
            talos.sv.statement.list <{node_id = 98 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 99 : i64, referenced_path = "t.sb1.tmp", referenced_symbol = @r::@t::@b::@sb1::@tmp1}> {}
              talos.sv.statement.expression_statement <{node_id = 100 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 101 : i64, semantic_type = !b}> {
                  talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@vo, semantic_type = !b}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 103 : i64, semantic_type = !b, subroutine_kind = 0 : i32}> {
                    talos.sv.expression.named_value <{node_id = 104 : i64, referenced_path = "t.sb1.tmp", referenced_symbol = @r::@t::@b::@sb1::@tmp1, semantic_type = !ev}> {}
                  }
                }
              }
            }
          }
        }

        // always @* begin automatic event tmp = sel ? b : a; o = tmp.triggered; end
        talos.sv.symbol.statement_block @sb2 <{block_kind = 0 : i32, node_id = 110 : i64}> {
          talos.sv.symbol.variable @tmp2 <{node_id = 111 : i64, semantic_type = !ev}> {
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 112 : i64, semantic_type = !ev}> {
              talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "t.sel", referenced_symbol = @r::@t::@b::@vsel, semantic_type = !b}> {}
              talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "t.b", referenced_symbol = @r::@t::@b::@vb, semantic_type = !ev}> {}
              talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@va, semantic_type = !ev}> {}
            }
          }
        }
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "t", node_id = 116 : i64, procedure_kind = 2 : i32}> {
          talos.sv.statement.timed <{node_id = 117 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 118 : i64}> {}
            talos.sv.statement.block <{node_id = 119 : i64}> {
              talos.sv.statement.list <{node_id = 120 : i64}> {
                talos.sv.statement.variable_declaration <{node_id = 121 : i64, referenced_path = "t.sb2.tmp", referenced_symbol = @r::@t::@b::@sb2::@tmp2}> {}
                talos.sv.statement.expression_statement <{node_id = 122 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 123 : i64, semantic_type = !b}> {
                    talos.sv.expression.named_value <{node_id = 124 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@vo, semantic_type = !b}> {}
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 125 : i64, semantic_type = !b, subroutine_kind = 0 : i32}> {
                      talos.sv.expression.named_value <{node_id = 126 : i64, referenced_path = "t.sb2.tmp", referenced_symbol = @r::@t::@b::@sb2::@tmp2, semantic_type = !ev}> {}
                    }
                  }
                }
              }
            }
          }
        }

        // always_comb o = take_q('{a, b});
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "t", node_id = 130 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 131 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 132 : i64, semantic_type = !b}> {
              talos.sv.expression.named_value <{node_id = 133 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@vo, semantic_type = !b}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "take_q", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 134 : i64, referenced_symbol = @r::@t::@b::@take_q, semantic_type = !b, subroutine_kind = 0 : i32}> {
                talos.sv.expression.simple_assignment_pattern <{node_id = 135 : i64, semantic_type = !qev}> {
                  talos.sv.expression.named_value <{node_id = 136 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@va, semantic_type = !ev}> {}
                  talos.sv.expression.named_value <{node_id = 137 : i64, referenced_path = "t.b", referenced_symbol = @r::@t::@b::@vb, semantic_type = !ev}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
