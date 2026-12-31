// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// .triggered of an event chosen by ?:, copied into a local variable, or passed
// in an array/struct by value propagates to the underlying event sources
// (IEEE 1800-2023 15.5.3).

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!qev = !talos.queue<!talos.event, 0>
!dev = !talos.dynarray<!talos.event>
!mev = !talos.assoc<!talos.string, !talos.event, false>
!aev = !talos.ranged_unpacked_array<0 : 1 x !talos.event>
!swrap = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 96, 96, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "e", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.event}]>

// NAMES: always_comb {top.sel, trigger top.a, trigger top.b}
// NAMES-NEXT: always_comb {top.sel, trigger top.a, trigger top.b}
// NAMES-NEXT: @* {top.sel, trigger top.a, trigger top.b}
// NAMES-NEXT: always_comb {top.q, trigger top.q[0]}
// NAMES-NEXT: always_comb {top.da, trigger top.da[0]}
// NAMES-NEXT: always_comb {top.m, trigger top.m["k"]}
// NAMES-NEXT: always_comb {top.arr<0+64>, trigger top.arr<64+64>}
// NAMES-NEXT: always_comb {top.s<0+32>, trigger top.s<32+64>}
// NAMES-NEXT: always_comb {trigger top.a, trigger top.b}

// Each block watches the underlying events' triggers via computed event watches.
// CHECK-LABEL: simulation.func private @unit_6(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_7(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_8(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_9(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_10(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_11(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_12(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_13(
// CHECK: simulation.suspend.observe
// CHECK-LABEL: simulation.func private @unit_14(
// CHECK: simulation.suspend.observe

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.unpacked_struct_type @t_swrap <{hierarchical_name = "top", node_id = 5 : i64, semantic_type = !swrap}> {
          talos.sv.symbol.field @f_k <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.k", name = "k", node_id = 6 : i64, semantic_type = !int}> {}
          talos.sv.symbol.field @f_e <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.e", name = "e", node_id = 7 : i64, semantic_type = !talos.event}> {}
        }
        talos.sv.symbol.variable @v_a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 10 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.variable @v_b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 11 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.variable @v_sel <{hierarchical_name = "top.sel", lifetime = 1 : i32, name = "sel", node_id = 12 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @v_q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 13 : i64, semantic_type = !qev}> {}
        talos.sv.symbol.variable @v_da <{hierarchical_name = "top.da", lifetime = 1 : i32, name = "da", node_id = 14 : i64, semantic_type = !dev}> {}
        talos.sv.symbol.variable @v_m <{hierarchical_name = "top.m", lifetime = 1 : i32, name = "m", node_id = 15 : i64, semantic_type = !mev}> {}
        talos.sv.symbol.variable @v_arr <{hierarchical_name = "top.arr", lifetime = 1 : i32, name = "arr", node_id = 16 : i64, semantic_type = !aev}> {}
        talos.sv.symbol.variable @v_s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 17 : i64, semantic_type = !swrap}> {}
        talos.sv.symbol.variable @v_o <{hierarchical_name = "top.o", lifetime = 1 : i32, name = "o", node_id = 18 : i64, semantic_type = !bit}> {}

        // function automatic bit fired(input event e); return e.triggered; endfunction
        talos.sv.symbol.subroutine @fn_fired <{default_lifetime = 0 : i32, hierarchical_name = "top.fired", name = "fired", node_id = 20 : i64, return_variable_path = "top.fired.fired", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@fn_fired::@r0, semantic_type = !talos.subroutine<(!talos.event) -> !bit, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.formal_argument @arg_e <{direction = 0 : i32, hierarchical_name = "top.fired.e", name = "e", node_id = 21 : i64, semantic_type = !talos.event}> {}
          talos.sv.symbol.variable @r0 <{hierarchical_name = "top.fired.fired", is_compiler_generated, name = "fired", node_id = 22 : i64, semantic_type = !bit}> {}
          talos.sv.statement.return <{node_id = 23 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 24 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top.fired", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@fn_fired}> {
              talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.fired.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_fired::@arg_e, semantic_type = !talos.event}> {}
            }
          }
        }

        // function automatic bit take_q(input event es[$]); return es[0].triggered; endfunction
        talos.sv.symbol.subroutine @fn_q <{default_lifetime = 0 : i32, hierarchical_name = "top.take_q", name = "take_q", node_id = 30 : i64, return_variable_path = "top.take_q.take_q", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@fn_q::@r1, semantic_type = !talos.subroutine<(!qev) -> !bit, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.formal_argument @arg_q <{direction = 0 : i32, hierarchical_name = "top.take_q.es", name = "es", node_id = 31 : i64, semantic_type = !qev}> {}
          talos.sv.symbol.variable @r1 <{hierarchical_name = "top.take_q.take_q", is_compiler_generated, name = "take_q", node_id = 32 : i64, semantic_type = !bit}> {}
          talos.sv.statement.return <{node_id = 33 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 34 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top.take_q", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@fn_q}> {
              talos.sv.expression.element_select <{node_id = 35 : i64, semantic_type = !talos.event}> {
                talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.take_q.es", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_q::@arg_q, semantic_type = !qev}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 37 : i64, semantic_type = !int}> {}
              }
            }
          }
        }

        // function automatic bit take_d(input event es[]); return es[0].triggered; endfunction
        talos.sv.symbol.subroutine @fn_d <{default_lifetime = 0 : i32, hierarchical_name = "top.take_d", name = "take_d", node_id = 40 : i64, return_variable_path = "top.take_d.take_d", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@fn_d::@r2, semantic_type = !talos.subroutine<(!dev) -> !bit, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.formal_argument @arg_d <{direction = 0 : i32, hierarchical_name = "top.take_d.es", name = "es", node_id = 41 : i64, semantic_type = !dev}> {}
          talos.sv.symbol.variable @r2 <{hierarchical_name = "top.take_d.take_d", is_compiler_generated, name = "take_d", node_id = 42 : i64, semantic_type = !bit}> {}
          talos.sv.statement.return <{node_id = 43 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 44 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top.take_d", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@fn_d}> {
              talos.sv.expression.element_select <{node_id = 45 : i64, semantic_type = !talos.event}> {
                talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.take_d.es", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_d::@arg_d, semantic_type = !dev}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 47 : i64, semantic_type = !int}> {}
              }
            }
          }
        }

        // function automatic bit take_m(input event es[string]); return es["k"].triggered; endfunction
        talos.sv.symbol.subroutine @fn_m <{default_lifetime = 0 : i32, hierarchical_name = "top.take_m", name = "take_m", node_id = 50 : i64, return_variable_path = "top.take_m.take_m", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@fn_m::@r3, semantic_type = !talos.subroutine<(!mev) -> !bit, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.formal_argument @arg_m <{direction = 0 : i32, hierarchical_name = "top.take_m.es", name = "es", node_id = 51 : i64, semantic_type = !mev}> {}
          talos.sv.symbol.variable @r3 <{hierarchical_name = "top.take_m.take_m", is_compiler_generated, name = "take_m", node_id = 52 : i64, semantic_type = !bit}> {}
          talos.sv.statement.return <{node_id = 53 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 54 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top.take_m", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@fn_m}> {
              talos.sv.expression.element_select <{node_id = 55 : i64, semantic_type = !talos.event}> {
                talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.take_m.es", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_m::@arg_m, semantic_type = !mev}> {}
                talos.sv.expression.string_literal <{constant_value = "k", node_id = 57 : i64, semantic_type = !talos.string}> {}
              }
            }
          }
        }

        // function automatic bit take_a(input event es[2]); return es[1].triggered; endfunction
        talos.sv.symbol.subroutine @fn_a <{default_lifetime = 0 : i32, hierarchical_name = "top.take_a", name = "take_a", node_id = 60 : i64, return_variable_path = "top.take_a.take_a", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@fn_a::@r4, semantic_type = !talos.subroutine<(!aev) -> !bit, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.formal_argument @arg_a <{direction = 0 : i32, hierarchical_name = "top.take_a.es", name = "es", node_id = 61 : i64, semantic_type = !aev}> {}
          talos.sv.symbol.variable @r4 <{hierarchical_name = "top.take_a.take_a", is_compiler_generated, name = "take_a", node_id = 62 : i64, semantic_type = !bit}> {}
          talos.sv.statement.return <{node_id = 63 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 64 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top.take_a", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@fn_a}> {
              talos.sv.expression.element_select <{node_id = 65 : i64, semantic_type = !talos.event}> {
                talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.take_a.es", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_a::@arg_a, semantic_type = !aev}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 67 : i64, semantic_type = !int}> {}
              }
            }
          }
        }

        // function automatic bit take_s(input wrap_t w); return w.e.triggered; endfunction
        talos.sv.symbol.subroutine @fn_s <{default_lifetime = 0 : i32, hierarchical_name = "top.take_s", name = "take_s", node_id = 70 : i64, return_variable_path = "top.take_s.take_s", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@fn_s::@r5, semantic_type = !talos.subroutine<(!swrap) -> !bit, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.formal_argument @arg_w <{direction = 0 : i32, hierarchical_name = "top.take_s.w", name = "w", node_id = 71 : i64, semantic_type = !swrap}> {}
          talos.sv.symbol.variable @r5 <{hierarchical_name = "top.take_s.take_s", is_compiler_generated, name = "take_s", node_id = 72 : i64, semantic_type = !bit}> {}
          talos.sv.statement.return <{node_id = 73 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 74 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top.take_s", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@fn_s}> {
              talos.sv.expression.member_access <{node_id = 75 : i64, referenced_path = "top.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@t_swrap::@f_e, semantic_type = !talos.event}> attributes {field_ordinal = 1 : i64, member_name = "e"} {
                talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "top.take_s.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_s::@arg_w, semantic_type = !swrap}> {}
              }
            }
          }
        }

        // always_comb o = fired(sel ? b : a);
        talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "top", node_id = 100 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 101 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 102 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "fired", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 104 : i64, referenced_path = "top.fired", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_fired, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 105 : i64, semantic_type = !talos.event}> {
                  talos.sv.expression.named_value <{node_id = 106 : i64, referenced_path = "top.sel", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_sel, semantic_type = !bit}> {}
                  talos.sv.expression.named_value <{node_id = 107 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_b, semantic_type = !talos.event}> {}
                  talos.sv.expression.named_value <{node_id = 108 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_a, semantic_type = !talos.event}> {}
                }
              }
            }
          }
        }

        // always_comb begin automatic event tmp = sel ? b : a; o = tmp.triggered; end
        talos.sv.symbol.statement_block @sb1 <{block_kind = 0 : i32, hierarchical_name = "top.sb1", name = "sb1", node_id = 112 : i64}> {
          talos.sv.symbol.variable @v_tmp1 <{hierarchical_name = "top.sb1.tmp", lifetime = 0 : i32, name = "tmp", node_id = 113 : i64, semantic_type = !talos.event}> {
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 114 : i64, semantic_type = !talos.event}> {
              talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "top.sel", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_sel, semantic_type = !bit}> {}
              talos.sv.expression.named_value <{node_id = 116 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_b, semantic_type = !talos.event}> {}
              talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_a, semantic_type = !talos.event}> {}
            }
          }
        }
        talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "top", node_id = 110 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@sb1, node_id = 111 : i64}> {
            talos.sv.statement.list <{node_id = 118 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 119 : i64, referenced_path = "top.sb1.tmp", referenced_symbol = @s1.$root::@s3.top::@s4.top::@sb1::@v_tmp1}> {}
              talos.sv.statement.expression_statement <{node_id = 120 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 121 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 122 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 123 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                    talos.sv.expression.named_value <{node_id = 124 : i64, referenced_path = "top.sb1.tmp", referenced_symbol = @s1.$root::@s3.top::@s4.top::@sb1::@v_tmp1, semantic_type = !talos.event}> {}
                  }
                }
              }
            }
          }
        }

        // always @* begin automatic event tmp = sel ? b : a; o = tmp.triggered; end
        talos.sv.symbol.statement_block @sb2 <{block_kind = 0 : i32, hierarchical_name = "top.sb2", name = "sb2", node_id = 134 : i64}> {
          talos.sv.symbol.variable @v_tmp2 <{hierarchical_name = "top.sb2.tmp", lifetime = 0 : i32, name = "tmp", node_id = 135 : i64, semantic_type = !talos.event}> {
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 136 : i64, semantic_type = !talos.event}> {
              talos.sv.expression.named_value <{node_id = 137 : i64, referenced_path = "top.sel", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_sel, semantic_type = !bit}> {}
              talos.sv.expression.named_value <{node_id = 138 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_b, semantic_type = !talos.event}> {}
              talos.sv.expression.named_value <{node_id = 139 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_a, semantic_type = !talos.event}> {}
            }
          }
        }
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "top", node_id = 130 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 131 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 132 : i64}> {}
            talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@sb2, node_id = 133 : i64}> {
              talos.sv.statement.list <{node_id = 140 : i64}> {
                talos.sv.statement.variable_declaration <{node_id = 141 : i64, referenced_path = "top.sb2.tmp", referenced_symbol = @s1.$root::@s3.top::@s4.top::@sb2::@v_tmp2}> {}
                talos.sv.statement.expression_statement <{node_id = 142 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 143 : i64, semantic_type = !bit}> {
                    talos.sv.expression.named_value <{node_id = 144 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 145 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                      talos.sv.expression.named_value <{node_id = 146 : i64, referenced_path = "top.sb2.tmp", referenced_symbol = @s1.$root::@s3.top::@s4.top::@sb2::@v_tmp2, semantic_type = !talos.event}> {}
                    }
                  }
                }
              }
            }
          }
        }

        // always_comb o = take_q(q);
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "top", node_id = 150 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 151 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 152 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 153 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "take_q", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 154 : i64, referenced_path = "top.take_q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_q, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 155 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_q, semantic_type = !qev}> {}
              }
            }
          }
        }

        // always_comb o = take_d(da);
        talos.sv.symbol.procedural_block @p4 <{hierarchical_name = "top", node_id = 160 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 161 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 162 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 163 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "take_d", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 164 : i64, referenced_path = "top.take_d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_d, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 165 : i64, referenced_path = "top.da", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_da, semantic_type = !dev}> {}
              }
            }
          }
        }

        // always_comb o = take_m(m);
        talos.sv.symbol.procedural_block @p5 <{hierarchical_name = "top", node_id = 170 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 171 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 172 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 173 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "take_m", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 174 : i64, referenced_path = "top.take_m", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_m, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 175 : i64, referenced_path = "top.m", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_m, semantic_type = !mev}> {}
              }
            }
          }
        }

        // always_comb o = take_a(arr);
        talos.sv.symbol.procedural_block @p6 <{hierarchical_name = "top", node_id = 180 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 181 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 182 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 183 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "take_a", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 184 : i64, referenced_path = "top.take_a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_a, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 185 : i64, referenced_path = "top.arr", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_arr, semantic_type = !aev}> {}
              }
            }
          }
        }

        // always_comb o = take_s(s);
        talos.sv.symbol.procedural_block @p7 <{hierarchical_name = "top", node_id = 190 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 191 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 192 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 193 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "take_s", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 194 : i64, referenced_path = "top.take_s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_s, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 195 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_s, semantic_type = !swrap}> {}
              }
            }
          }
        }

        // always_comb o = take_q('{a, b});
        talos.sv.symbol.procedural_block @p8 <{hierarchical_name = "top", node_id = 200 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 201 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 202 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 203 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_o, semantic_type = !bit}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "take_q", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 204 : i64, referenced_path = "top.take_q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@fn_q, semantic_type = !bit, subroutine_kind = 0 : i32}> {
                talos.sv.expression.simple_assignment_pattern <{node_id = 205 : i64, semantic_type = !qev}> {
                  talos.sv.expression.named_value <{node_id = 206 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_a, semantic_type = !talos.event}> {}
                  talos.sv.expression.named_value <{node_id = 207 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@v_b, semantic_type = !talos.event}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
