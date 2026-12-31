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
!pstruct = !talos.source_aggregate<"top", true, false, false, false, true, false, 72, 72, 72, 0, [{name = "hi", ordinal = 0 : i32, packed_offset = 2 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<69 : 0 x !logic>}, {name = "lo", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<1 : 0 x !bit>}]>
!ustruct = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 138, 138, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !b8}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !w130}]>

// NAMES: always_comb {history top.b, sample top.b}
// NAMES-NEXT: always_comb {history top.w130, sample top.w130}
// NAMES-NEXT: always_comb {history top.ps}
// NAMES-NEXT: always_comb {sample top.w72<71+1>}
// NAMES-NEXT: always_comb {sample top.us<8+130>}
// NAMES-NEXT: always_comb {trigger top.e}
// NAMES-NEXT: always_comb {history top.e, trigger top.e}
// NAMES-NEXT: always_comb {top.cb.b.$sampled}
// NAMES-NEXT: always_comb {history top.cb.b.$sampled, top.cb.b.$sampled}
// NAMES-NEXT: @* {top.t.local_v}

// Value-change reads subscribe to both the current sample and the prior history.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.suspend.any %arg2, %arg3 edges [0, 0] to

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.suspend.any %arg2, %arg3 edges [0, 0] to

// $past subscribes only to the prior clocked history.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.suspend.change %arg2 to

// $sampled through const ref subscribes to the 1-bit published sample.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: simulation.suspend.change %arg3 to

// $sampled on an unpacked struct member subscribes to its published sample.
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: simulation.suspend.change %arg2 to

// $sampled(e.triggered) waits on the live trigger observer without a history.
// CHECK-LABEL: simulation.func private @unit_6(
// CHECK-SAME: !simulation.event
// CHECK: simulation.suspend.observe

// $rose(e.triggered) waits on both the live trigger and the prior history.
// CHECK-LABEL: simulation.func private @unit_7(
// CHECK-SAME: !simulation.event
// CHECK-SAME: !simulation.ref<i1>
// CHECK: simulation.suspend.observe

// $sampled(cb.b) waits directly on the clocking input's published sample.
// CHECK-LABEL: simulation.func private @unit_8(
// CHECK: simulation.suspend.change %arg2 to

// $rose(cb.b) waits on the clocking input live and on its prior history.
// CHECK-LABEL: simulation.func private @unit_9(
// CHECK: simulation.suspend.any %arg2, %arg3 edges [0, 0] to

// $sampled(auto) inside a task waits on the local variable in its activation.
// CHECK-LABEL: simulation.func private @unit_10(
// CHECK: %[[LOC:.*]] = simulation.ref.alloc {{.*}} -> !simulation.ref<i32>
// CHECK: simulation.suspend.change %[[LOC]] to

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_default_clocking = @s1.$root::@s3.top::@s4.top::@dcb, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.unpacked_struct_type @t_us <{hierarchical_name = "top", node_id = 5 : i64, semantic_type = !ustruct}> {
          talos.sv.symbol.field @f_a <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.a", name = "a", node_id = 6 : i64, semantic_type = !b8}> {}
          talos.sv.symbol.field @f_b <{bit_offset = 8 : i64, field_index = 1 : i64, hierarchical_name = "top.b", name = "b", node_id = 7 : i64, semantic_type = !w130}> {}
        }
        talos.sv.symbol.variable @v_clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 8 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @v_b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 9 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @v_w72 <{hierarchical_name = "top.w72", lifetime = 1 : i32, name = "w72", node_id = 10 : i64, semantic_type = !w72}> {}
        talos.sv.symbol.variable @v_w130 <{hierarchical_name = "top.w130", lifetime = 1 : i32, name = "w130", node_id = 11 : i64, semantic_type = !w130}> {}
        talos.sv.symbol.variable @v_ps <{hierarchical_name = "top.ps", lifetime = 1 : i32, name = "ps", node_id = 12 : i64, semantic_type = !pstruct}> {}
        talos.sv.symbol.variable @v_us <{hierarchical_name = "top.us", lifetime = 1 : i32, name = "us", node_id = 13 : i64, semantic_type = !ustruct}> {}
        talos.sv.symbol.variable @v_e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 14 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.variable @v_o <{hierarchical_name = "top.o", lifetime = 1 : i32, name = "o", node_id = 15 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @v_ol <{hierarchical_name = "top.ol", lifetime = 1 : i32, name = "ol", node_id = 16 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @v_ow <{hierarchical_name = "top.ow", lifetime = 1 : i32, name = "ow", node_id = 17 : i64, semantic_type = !w130}> {}
        talos.sv.symbol.variable @v_ops <{hierarchical_name = "top.ops", lifetime = 1 : i32, name = "ops", node_id = 18 : i64, semantic_type = !pstruct}> {}
        talos.sv.symbol.variable @v_oi <{hierarchical_name = "top.oi", lifetime = 1 : i32, name = "oi", node_id = 19 : i64, semantic_type = !int}> {}

        talos.sv.symbol.clocking_block @cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 20 : i64}> attributes {clocking_default_delay_sides = 1 : i32} {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 21 : i64}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_clk, semantic_type = !bit}> {}
          }
          talos.sv.symbol.clock_var @cv_b <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.b", input_edge = 0 : i32, lifetime = 1 : i32, name = "b", node_id = 23 : i64, output_edge = 0 : i32, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_b, semantic_type = !bit}> {}
          }
          talos.sv.timing.one_step_delay <{node_id = 25 : i64}> {}
        }
        talos.sv.symbol.clocking_block @dcb <{hierarchical_name = "top.dcb", is_default = true, is_global = false, name = "dcb", node_id = 26 : i64}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 27 : i64}> {
            talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_clk, semantic_type = !bit}> {}
          }
        }

        // function automatic logic ref_fn(const ref logic [71:0] v); return v[71]; endfunction
        talos.sv.symbol.subroutine @fn_ref <{default_lifetime = 0 : i32, hierarchical_name = "top.ref_fn", name = "ref_fn", node_id = 30 : i64, return_variable_path = "top.ref_fn.ref_fn", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@fn_ref::@v_ret, semantic_type = !talos.subroutine<(!w72) -> !logic, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.formal_argument @arg_v <{direction = 3 : i32, hierarchical_name = "top.ref_fn.v", is_const, name = "v", node_id = 31 : i64, semantic_type = !w72}> {}
          talos.sv.symbol.variable @v_ret <{hierarchical_name = "top.ref_fn.ref_fn", is_compiler_generated, name = "ref_fn", node_id = 36 : i64, semantic_type = !logic}> {}
          talos.sv.statement.return <{node_id = 32 : i64}> {
            talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.ref_fn.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_ref::@arg_v, semantic_type = !w72}> {}
              talos.sv.expression.integer_literal <{constant_value = "71", is_declared_unsized = true, node_id = 35 : i64, semantic_type = !int}> {}
            }
          }
        }

        // unit_0: always_comb o = $rose(b);
        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "top", node_id = 40 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$rose", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 44 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_b, semantic_type = !bit}> {}
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 46 : i64}> {
                  talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_clk, semantic_type = !bit}> {}
                }
              }
            }
          }
        }

        // unit_1: always_comb o = $changed(w130);
        talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "top", node_id = 50 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 52 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$changed", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 54 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.w130", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_w130, semantic_type = !w130}> {}
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 56 : i64}> {
                  talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_clk, semantic_type = !bit}> {}
                }
              }
            }
          }
        }

        // unit_2: always_comb ops = $past(ps);
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 60 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 61 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 62 : i64, semantic_type = !pstruct}> {
              talos.sv.expression.named_value <{node_id = 63 : i64, referenced_path = "top.ops", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_ops, semantic_type = !pstruct}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 64 : i64, semantic_type = !pstruct, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.ps", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_ps, semantic_type = !pstruct}> {}
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 66 : i64}> {
                  talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_clk, semantic_type = !bit}> {}
                }
              }
            }
          }
        }

        // unit_3: always_comb ol = $sampled(ref_fn(w72));
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "top", node_id = 70 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 71 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 72 : i64, semantic_type = !logic}> {
              talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "top.ol", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_ol, semantic_type = !logic}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 74 : i64, semantic_type = !logic, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "ref_fn", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 75 : i64, referenced_path = "top.ref_fn", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_ref, semantic_type = !logic, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "top.w72", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_w72, semantic_type = !w72}> {}
                }
              }
            }
          }
        }

        // unit_4: always_comb ow = $sampled(us.b);
        talos.sv.symbol.procedural_block @p4 <{hierarchical_name = "top", node_id = 80 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 81 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 82 : i64, semantic_type = !w130}> {
              talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "top.ow", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_ow, semantic_type = !w130}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 84 : i64, semantic_type = !w130, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.member_access <{node_id = 85 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@t_us::@f_b, semantic_type = !w130}> attributes {field_ordinal = 1 : i64, member_name = "b"} {
                  talos.sv.expression.named_value <{node_id = 86 : i64, referenced_path = "top.us", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_us, semantic_type = !ustruct}> {}
                }
              }
            }
          }
        }

        // unit_5: always_comb o = $sampled(e.triggered);
        talos.sv.symbol.procedural_block @p5 <{hierarchical_name = "top", node_id = 90 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 91 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 92 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 93 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 94 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 95 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                  talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "top.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_e, semantic_type = !talos.event}> {}
                }
              }
            }
          }
        }

        // unit_6: always_comb o = $rose(e.triggered);
        talos.sv.symbol.procedural_block @p6 <{hierarchical_name = "top", node_id = 100 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 101 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 102 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$rose", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 104 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 105 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                  talos.sv.expression.named_value <{node_id = 106 : i64, referenced_path = "top.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_e, semantic_type = !talos.event}> {}
                }
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 107 : i64}> {
                  talos.sv.expression.named_value <{node_id = 108 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_clk, semantic_type = !bit}> {}
                }
              }
            }
          }
        }

        // unit_7: always_comb o = $sampled(cb.b);
        talos.sv.symbol.procedural_block @p7 <{hierarchical_name = "top", node_id = 110 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 111 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 112 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 114 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "top.cb.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@cb::@cv_b, semantic_type = !bit}> attributes {clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@v_clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.b", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@v_b, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable} {}
              }
            }
          }
        }

        // unit_8: always_comb o = $rose(cb.b);
        talos.sv.symbol.procedural_block @p8 <{hierarchical_name = "top", node_id = 120 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 121 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 122 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 123 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$rose", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 124 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                talos.sv.expression.named_value <{node_id = 125 : i64, referenced_path = "top.cb.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@cb::@cv_b, semantic_type = !bit}> attributes {clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@v_clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.b", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@v_b, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable} {}
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 126 : i64}> {
                  talos.sv.expression.named_value <{node_id = 127 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_clk, semantic_type = !bit}> {}
                }
              }
            }
          }
        }

        // task automatic t(); int local_v; @* oi = $sampled(local_v); endtask
        talos.sv.symbol.subroutine @task_t <{default_lifetime = 0 : i32, hierarchical_name = "top.t", name = "t", node_id = 130 : i64, semantic_type = !talos.subroutine<() -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.variable @v_local <{hierarchical_name = "top.t.local_v", lifetime = 0 : i32, name = "local_v", node_id = 131 : i64, semantic_type = !int}> {}
          talos.sv.statement.list <{node_id = 132 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 133 : i64, referenced_path = "top.t.local_v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@task_t::@v_local}> {}
            talos.sv.statement.timed <{node_id = 134 : i64}> {
              talos.sv.timing.implicit_event <{node_id = 135 : i64}> {}
              talos.sv.statement.expression_statement <{node_id = 136 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 137 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 138 : i64, referenced_path = "top.oi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_oi, semantic_type = !int}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 139 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_scope_path = "top.t", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@task_t}> {
                    talos.sv.expression.named_value <{node_id = 140 : i64, referenced_path = "top.t.local_v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@task_t::@v_local, semantic_type = !int}> {}
                  }
                }
              }
            }
          }
        }

        // initial t();
        talos.sv.symbol.procedural_block @p_init <{hierarchical_name = "top", node_id = 150 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 151 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "t", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 152 : i64, referenced_path = "top.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@task_t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
          }
        }
      }
    }
  }
}
