// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// One wait-read table governs live variables, current sampled values, clocked
// histories, event triggers, clocking block inputs, and automatic variables
// across types (15.5.3, 16.5.1, 16.9.3).

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!int = !talos.integral<32, true, false, 31 : 0, int>
!b8 = !talos.ranged_packed_array<7 : 0 x !bit>
!w72 = !talos.ranged_packed_array<71 : 0 x !logic>
!w130 = !talos.ranged_packed_array<129 : 0 x !logic>
!ps = !talos.source_aggregate<"top", true, false, false, false, true, false, 72, 72, 72, 0, [{name = "hi", ordinal = 0 : i32, packed_offset = 2 : i64, type = !talos.ranged_packed_array<69 : 0 x !logic>}, {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.ranged_packed_array<1 : 0 x !bit>}]>
!us = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 138, 138, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !b8}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !w130}]>

// NAMES: always_comb {history top.b, history top.w130, sample top.b, sample top.w130}
// NAMES-NEXT: always_comb {history top.ps}
// NAMES-NEXT: always_comb {sample top.us<8+130>, sample top.w72<71+1>, top.cb.b.$sampled}
// NAMES-NEXT: always_comb {trigger top.e}
// NAMES-NEXT: always_comb {history top.e, trigger top.e}
// NAMES-NEXT: always_comb {history top.cb.b.$sampled, top.cb.b.$sampled}
// NAMES-NEXT: @* {top.t.local_v}

// Value-change reads ($rose(b), $changed(w130)): subscribe to both current sample and prior history.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.suspend.any %arg2, %arg3, %arg4, %arg5 edges [0, 0, 0, 0] to

// $past(ps): subscribes only to the prior clocked history.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.suspend.change %arg2 to

// $sampled through const ref (72b->1b), unpacked struct member, and clocking input: published samples only.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.suspend.any %arg{{[0-9]+}}, %arg{{[0-9]+}}, %arg{{[0-9]+}} edges [0, 0, 0] to

// $sampled(e.triggered): live trigger observer without a history.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: !simulation.event
// CHECK: simulation.suspend.observe

// $rose(e.triggered): both live trigger and prior history.
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK-SAME: !simulation.event
// CHECK-SAME: !simulation.ref<i1>
// CHECK: simulation.suspend.observe

// $rose(cb.b): clocking input live and prior history.
// CHECK-LABEL: simulation.func private @unit_6(
// CHECK: simulation.suspend.any %arg2, %arg3 edges [0, 0] to

// $sampled(auto) inside a task: waits on the local variable in its activation.
// CHECK-LABEL: simulation.func private @unit_7(
// CHECK: %[[LOC:.*]] = simulation.ref.alloc {{.*}} -> !simulation.ref<i32>
// CHECK: simulation.suspend.change %[[LOC]] to

module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.type.unpacked_struct_type @tus <{node_id = 5 : i64, semantic_type = !us}> {
          talos.sv.symbol.field @a <{bit_offset = 0 : i64, field_index = 0 : i64, node_id = 6 : i64}> {}
          talos.sv.symbol.field @b <{bit_offset = 8 : i64, field_index = 1 : i64, node_id = 7 : i64}> {}
        }
        talos.sv.symbol.variable @clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, node_id = 8 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, node_id = 9 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @w72 <{hierarchical_name = "top.w72", lifetime = 1 : i32, node_id = 10 : i64, semantic_type = !w72}> {}
        talos.sv.symbol.variable @w130 <{hierarchical_name = "top.w130", lifetime = 1 : i32, node_id = 11 : i64, semantic_type = !w130}> {}
        talos.sv.symbol.variable @ps <{hierarchical_name = "top.ps", lifetime = 1 : i32, node_id = 12 : i64, semantic_type = !ps}> {}
        talos.sv.symbol.variable @us <{hierarchical_name = "top.us", lifetime = 1 : i32, node_id = 13 : i64, semantic_type = !us}> {}
        talos.sv.symbol.variable @e <{hierarchical_name = "top.e", lifetime = 1 : i32, node_id = 14 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.variable @o <{hierarchical_name = "top.o", lifetime = 1 : i32, node_id = 15 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @ol <{hierarchical_name = "top.ol", lifetime = 1 : i32, node_id = 16 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @ow <{hierarchical_name = "top.ow", lifetime = 1 : i32, node_id = 17 : i64, semantic_type = !w130}> {}
        talos.sv.symbol.variable @ops <{hierarchical_name = "top.ops", lifetime = 1 : i32, node_id = 18 : i64, semantic_type = !ps}> {}
        talos.sv.symbol.variable @oi <{lifetime = 1 : i32, name = "oi", node_id = 19 : i64, semantic_type = !int}> {}

        talos.sv.symbol.clocking_block @cb <{is_default = false, is_global = false, node_id = 20 : i64}> attributes {clocking_default_delay_sides = 1 : i32} {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 21 : i64}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.clk", referenced_symbol = @r::@t::@b::@clk, semantic_type = !bit}> {}
          }
          talos.sv.symbol.clock_var @cv_b <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.b", input_edge = 0 : i32, name = "b", node_id = 23 : i64, output_edge = 0 : i32, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.b", referenced_symbol = @r::@t::@b::@b, semantic_type = !bit}> {}
          }
          talos.sv.timing.one_step_delay <{node_id = 25 : i64}> {}
        }

        // function automatic logic ref_fn(const ref logic [71:0] v); return v[71]; endfunction
        talos.sv.symbol.subroutine @ref_fn <{name = "ref_fn", node_id = 30 : i64, semantic_type = !talos.subroutine<(!w72) -> !logic, false>, subroutine_kind = 0 : i32}> {
          talos.sv.symbol.formal_argument @v <{direction = 3 : i32, hierarchical_name = "top.ref_fn.v", node_id = 31 : i64, semantic_type = !w72}> {}
          talos.sv.symbol.variable @ret <{node_id = 36 : i64}> {}
          talos.sv.statement.return <{node_id = 32 : i64}> {
            talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.ref_fn.v", referenced_symbol = @r::@t::@b::@ref_fn::@v, semantic_type = !w72}> {}
              talos.sv.expression.integer_literal <{constant_value = "71", node_id = 35 : i64, semantic_type = !int}> {}
            }
          }
        }

        // unit_1: always_comb begin o = $rose(b); o = $changed(w130); end
        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "top", node_id = 40 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.list <{node_id = 41 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 43 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !bit}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$rose", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 45 : i64, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.b", referenced_symbol = @r::@t::@b::@b, semantic_type = !bit}> {}
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 47 : i64}> {
                    talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.clk", referenced_symbol = @r::@t::@b::@clk, semantic_type = !bit}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 52 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !bit}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$changed", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 54 : i64, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.w130", referenced_symbol = @r::@t::@b::@w130, semantic_type = !w130}> {}
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 56 : i64}> {
                    talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.clk", referenced_symbol = @r::@t::@b::@clk, semantic_type = !bit}> {}
                  }
                }
              }
            }
          }
        }

        // unit_2: always_comb ops = $past(ps);
        talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "top", node_id = 60 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 61 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 62 : i64, semantic_type = !ps}> {
              talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.ops", referenced_symbol = @r::@t::@b::@ops, semantic_type = !ps}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$past", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 64 : i64, semantic_type = !ps, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.ps", referenced_symbol = @r::@t::@b::@ps, semantic_type = !ps}> {}
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 66 : i64}> {
                  talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.clk", referenced_symbol = @r::@t::@b::@clk, semantic_type = !bit}> {}
                }
              }
            }
          }
        }

        // unit_3: always_comb begin ol = $sampled(ref_fn(w72)); ow = $sampled(us.b); o = $sampled(cb.b); end
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 70 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.list <{node_id = 71 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 72 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 73 : i64, semantic_type = !logic}> {
                talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.ol", referenced_symbol = @r::@t::@b::@ol, semantic_type = !logic}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 75 : i64, semantic_type = !logic, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "ref_fn", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 76 : i64, referenced_symbol = @r::@t::@b::@ref_fn, semantic_type = !logic, subroutine_kind = 0 : i32}> {
                    talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "top.w72", referenced_symbol = @r::@t::@b::@w72, semantic_type = !w72}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 81 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 82 : i64, semantic_type = !w130}> {
                talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "top.ow", referenced_symbol = @r::@t::@b::@ow, semantic_type = !w130}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 84 : i64, semantic_type = !w130, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.member_access <{node_id = 85 : i64, referenced_path = "top.b", referenced_symbol = @r::@t::@b::@tus::@b, semantic_type = !w130}> attributes {field_ordinal = 1 : i64} {
                    talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.us", referenced_symbol = @r::@t::@b::@us, semantic_type = !us}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 111 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 112 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "top.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !bit}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 114 : i64, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "top.cb.b", referenced_symbol = @r::@t::@b::@cb::@cv_b, semantic_type = !bit}> attributes {clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_source_path = "top.b", clocking_variable} {}
                }
              }
            }
          }
        }

        // unit_4: always_comb o = $sampled(e.triggered);
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "top", node_id = 90 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 91 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 92 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "top.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 94 : i64, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 95 : i64, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "top.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !talos.event}> {}
                }
              }
            }
          }
        }

        // unit_5: always_comb o = $rose(e.triggered);
        talos.sv.symbol.procedural_block @p4 <{hierarchical_name = "top", node_id = 100 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 101 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 102 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$rose", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 104 : i64, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 105 : i64, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 106 : i64, referenced_path = "top.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !talos.event}> {}
                }
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 107 : i64}> {
                  talos.sv.expression.named_value <{node_id = 108 : i64, referenced_path = "top.clk", referenced_symbol = @r::@t::@b::@clk, semantic_type = !bit}> {}
                }
              }
            }
          }
        }

        // unit_6: always_comb o = $rose(cb.b);
        talos.sv.symbol.procedural_block @p5 <{hierarchical_name = "top", node_id = 120 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 121 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 122 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 123 : i64, referenced_path = "top.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$rose", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 124 : i64, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 125 : i64, referenced_path = "top.cb.b", referenced_symbol = @r::@t::@b::@cb::@cv_b, semantic_type = !bit}> attributes {clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_source_path = "top.b", clocking_variable} {}
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 126 : i64}> {
                  talos.sv.expression.named_value <{node_id = 127 : i64, referenced_path = "top.clk", referenced_symbol = @r::@t::@b::@clk, semantic_type = !bit}> {}
                }
              }
            }
          }
        }

        // unit_7: task automatic t(); int local_v; @* oi = $sampled(local_v); endtask
        talos.sv.symbol.subroutine @t <{name = "t", node_id = 130 : i64, semantic_type = !talos.subroutine<() -> (), true>, subroutine_kind = 1 : i32}> {
          talos.sv.symbol.variable @lv <{node_id = 131 : i64, semantic_type = !int}> {}
          talos.sv.statement.list <{node_id = 132 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 133 : i64, referenced_path = "top.t.local_v", referenced_symbol = @r::@t::@b::@t::@lv}> {}
            talos.sv.statement.timed <{node_id = 134 : i64}> {
              talos.sv.timing.implicit_event <{node_id = 135 : i64}> {}
              talos.sv.statement.expression_statement <{node_id = 136 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 137 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 138 : i64, referenced_path = "top.oi", referenced_symbol = @r::@t::@b::@oi, semantic_type = !int}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 139 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                    talos.sv.expression.named_value <{node_id = 140 : i64, referenced_path = "top.t.local_v", referenced_symbol = @r::@t::@b::@t::@lv, semantic_type = !int}> {}
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 150 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 151 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "t", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 152 : i64, referenced_symbol = @r::@t::@b::@t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
          }
        }
      }
    }
  }
}
