// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 --split-input-file --verify-diagnostics

// wire #(d(a)) w; assign w = a[0]; initial y = d.b;
// A net delay is evaluated where nothing may be written. A static function
// whose argument other code reads would write it there, so the call is refused
// (IEEE 1800-2023 6.21, 13.4.2).

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.variable @s6.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.net @s7.w <{hierarchical_name = "top.w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !logic}> attributes {simulation.runtime_propagation_unit_delay = false} {
          // expected-error@+1 {{the static function 'top.d' can't be called in the delay of a net, which must not write a variable, because code outside of the function reads its argument 'b'}}
          talos.sv.timing.delay3 <{delay_count = 1 : i64, node_id = 8 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "d", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 9 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.subroutine @s8.d <{default_lifetime = 1 : i32, hierarchical_name = "top.d", name = "d", node_id = 11 : i64, return_variable_path = "top.d.d", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.d::@s10.d, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 12 : i64}> {
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.d.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.d::@s9.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s9.b <{direction = 0 : i32, hierarchical_name = "top.d.b", lifetime = 1 : i32, name = "b", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s10.d <{hierarchical_name = "top.d.d", is_compiler_generated, lifetime = 1 : i32, name = "d", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.continuous_assign @s11 <{hierarchical_name = "top", node_id = 16 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.w, semantic_type = !logic}> {}
            talos.sv.expression.conversion <{node_id = 19 : i64, semantic_type = !logic}> attributes {is_implicit = true} {
              talos.sv.expression.element_select <{node_id = 20 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 23 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              talos.sv.expression.hierarchical_value <{node_id = 27 : i64, referenced_path = "top.d.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.d::@s9.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
        }
      }
    }
  }
}


// -----

// covergroup cg @(posedge x iff f(a) != 0); coverpoint k(); endgroup
// function int k; return g.d; endfunction
// initial y = f.b;
// A covergroup can sample while other code runs, so its expressions neither
// call a static function whose argument other code names nor name one, here in
// a function that they call (IEEE 1800-2023 6.21, 13.4.2, 19.3).

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.variable @s6.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.variable @s7.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s8.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 8 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.f::@s10.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 9 : i64}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.f.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.f::@s9.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s9.b <{direction = 0 : i32, hierarchical_name = "top.f.b", lifetime = 1 : i32, name = "b", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s10.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s39.g <{default_lifetime = 1 : i32, hierarchical_name = "top.g", name = "g", node_id = 72 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s39.g::@s41.g, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 73 : i64}> {
            talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.g.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s39.g::@s40.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s40.d <{direction = 0 : i32, hierarchical_name = "top.g.d", lifetime = 1 : i32, name = "d", node_id = 75 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s41.g <{hierarchical_name = "top.g.g", is_compiler_generated, lifetime = 1 : i32, name = "g", node_id = 76 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s42.k <{default_lifetime = 1 : i32, hierarchical_name = "top.k", name = "k", node_id = 77 : i64, return_variable_path = "top.k.k", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s42.k::@s43.k, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 78 : i64}> {
            // expected-error@+1 {{a covergroup sample can't name the argument 'd' of the static subroutine 'top.g'}}
            talos.sv.expression.hierarchical_value <{node_id = 79 : i64, referenced_path = "top.g.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s39.g::@s40.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.variable @s43.k <{hierarchical_name = "top.k.k", is_compiler_generated, lifetime = 1 : i32, name = "k", node_id = 81 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.type.covergroup_type @s11.cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 1 : i32, has_coverage_event = true, hierarchical_name = "top.cg", name = "cg", node_id = 13 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s11.cg>}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 14 : i64}> {
            talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            talos.sv.expression.binary_op <{node_id = 16 : i64, operator_kind = 10 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
              // expected-error@+1 {{a covergroup sample can't call the static function 'top.f', because other code names its argument 'b'}}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 17 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.covergroup_body @s12 <{hierarchical_name = "top.cg", node_id = 20 : i64, option_count = 0 : i64}> {
            talos.sv.symbol.class_property @s13.option <{hierarchical_name = "top.cg.option", is_compiler_generated, name = "option", node_id = 21 : i64, semantic_type = !talos.source_aggregate<"top.cg", false, false, false, false, false, false, 0, 166, 0, 0, [{name = "name", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "weight", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "goal", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "comment", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "at_least", ordinal = 4 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "auto_bin_max", ordinal = 5 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "cross_num_print_missing", ordinal = 6 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "cross_retain_auto_bins", ordinal = 7 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "detect_overlap", ordinal = 8 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "per_instance", ordinal = 9 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "get_inst_coverage", ordinal = 10 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> {}
            talos.sv.symbol.class_property @s14.type_option <{hierarchical_name = "top.cg.type_option", is_compiler_generated, lifetime = 1 : i32, name = "type_option", node_id = 22 : i64, semantic_type = !talos.source_aggregate<"top.cg", false, false, false, false, false, false, 0, 132, 0, 0, [{name = "weight", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "goal", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "comment", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "strobe", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "merge_instances", ordinal = 4 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "distribute_first", ordinal = 5 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "real_interval", ordinal = 6 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> {}
            talos.sv.symbol.subroutine @s15.set_inst_name <{hierarchical_name = "top.cg.set_inst_name", is_builtin, name = "set_inst_name", node_id = 23 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 24 : i64}> {}
              talos.sv.symbol.formal_argument @s16.name <{direction = 0 : i32, hierarchical_name = "top.cg.set_inst_name.name", name = "name", node_id = 25 : i64, semantic_type = !talos.string}> {}
            }
            talos.sv.symbol.subroutine @s17.get_coverage <{hierarchical_name = "top.cg.get_coverage", is_builtin, is_static, name = "get_coverage", node_id = 26 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.real, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 27 : i64}> {}
              talos.sv.symbol.formal_argument @s18.covered_bins <{direction = 3 : i32, hierarchical_name = "top.cg.get_coverage.covered_bins", name = "covered_bins", node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
              talos.sv.symbol.formal_argument @s19.total_bins <{direction = 3 : i32, hierarchical_name = "top.cg.get_coverage.total_bins", name = "total_bins", node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.symbol.subroutine @s20.get_inst_coverage <{hierarchical_name = "top.cg.get_inst_coverage", is_builtin, name = "get_inst_coverage", node_id = 32 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.real, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 33 : i64}> {}
              talos.sv.symbol.formal_argument @s21.covered_bins <{direction = 3 : i32, hierarchical_name = "top.cg.get_inst_coverage.covered_bins", name = "covered_bins", node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 35 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
              talos.sv.symbol.formal_argument @s22.total_bins <{direction = 3 : i32, hierarchical_name = "top.cg.get_inst_coverage.total_bins", name = "total_bins", node_id = 36 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 37 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.symbol.subroutine @s23.start <{hierarchical_name = "top.cg.start", is_builtin, name = "start", node_id = 38 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 39 : i64}> {}
            }
            talos.sv.symbol.subroutine @s24.stop <{hierarchical_name = "top.cg.stop", is_builtin, name = "stop", node_id = 40 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 41 : i64}> {}
            }
            talos.sv.symbol.subroutine @s25.sample <{hierarchical_name = "top.cg.sample", is_builtin, name = "sample", node_id = 42 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 43 : i64}> {}
            }
            talos.sv.symbol.coverpoint @s26.a <{expression_roles = [0 : i32], has_iff = false, hierarchical_name = "top.cg.a", name = "a", node_id = 44 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
              talos.sv.expression.conversion <{node_id = 45 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_implicit = true, is_signed = true} {
                // expected-note@+1 {{the sample calls the function here}}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "k", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 46 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.k, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {}
              }
              talos.sv.symbol.class_property @s27.option <{hierarchical_name = "top.cg.a.option", is_compiler_generated, name = "option", node_id = 47 : i64, semantic_type = !talos.source_aggregate<"top.cg.a", false, false, false, false, false, false, 0, 130, 0, 0, [{name = "weight", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "goal", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "comment", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "at_least", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "auto_bin_max", ordinal = 4 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "detect_overlap", ordinal = 5 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> {}
              talos.sv.symbol.class_property @s28.type_option <{hierarchical_name = "top.cg.a.type_option", is_compiler_generated, lifetime = 1 : i32, name = "type_option", node_id = 48 : i64, semantic_type = !talos.source_aggregate<"top.cg.a", false, false, false, false, false, false, 0, 129, 0, 0, [{name = "weight", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "goal", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "comment", ordinal = 2 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}, {name = "real_interval", ordinal = 3 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.real}]>}> {}
              talos.sv.symbol.subroutine @s29.get_coverage <{hierarchical_name = "top.cg.a.get_coverage", is_builtin, is_static, name = "get_coverage", node_id = 49 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.real, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.statement.list <{node_id = 50 : i64}> {}
                talos.sv.symbol.formal_argument @s30.covered_bins <{direction = 3 : i32, hierarchical_name = "top.cg.a.get_coverage.covered_bins", name = "covered_bins", node_id = 51 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 52 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
                talos.sv.symbol.formal_argument @s31.total_bins <{direction = 3 : i32, hierarchical_name = "top.cg.a.get_coverage.total_bins", name = "total_bins", node_id = 53 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 54 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.symbol.subroutine @s32.get_inst_coverage <{hierarchical_name = "top.cg.a.get_inst_coverage", is_builtin, name = "get_inst_coverage", node_id = 55 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.real, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.statement.list <{node_id = 56 : i64}> {}
                talos.sv.symbol.formal_argument @s33.covered_bins <{direction = 3 : i32, hierarchical_name = "top.cg.a.get_inst_coverage.covered_bins", name = "covered_bins", node_id = 57 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 58 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
                talos.sv.symbol.formal_argument @s34.total_bins <{direction = 3 : i32, hierarchical_name = "top.cg.a.get_inst_coverage.total_bins", name = "total_bins", node_id = 59 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 60 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.symbol.subroutine @s35.start <{hierarchical_name = "top.cg.a.start", is_builtin, name = "start", node_id = 61 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.statement.list <{node_id = 62 : i64}> {}
              }
              talos.sv.symbol.subroutine @s36.stop <{hierarchical_name = "top.cg.a.stop", is_builtin, name = "stop", node_id = 63 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
                talos.sv.statement.list <{node_id = 64 : i64}> {}
              }
            }
          }
        }
        talos.sv.symbol.variable @s37.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 65 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s11.cg>}> {
          talos.sv.expression.new_covergroup <{argument_count = 0 : i64, defaulted_arguments = array<i64>, node_id = 66 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s11.cg>}> {}
        }
        talos.sv.symbol.procedural_block @s38 <{hierarchical_name = "top", node_id = 67 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 68 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 69 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              // expected-note@+1 {{the argument is named here}}
              talos.sv.expression.hierarchical_value <{node_id = 71 : i64, referenced_path = "top.f.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.f::@s9.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
        }
      }
    }
  }
}

// -----

// class C; int n = f(7); endclass
// covergroup cg; coverpoint g(C::new()); endgroup
// initial o = f.a;
// The implicit constructor runs the initializer of the property (IEEE 1800-2023
// 8.7), so a sample that constructs an object calls the function.

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.o <{hierarchical_name = "top.o", lifetime = 1 : i32, name = "o", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s6.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 6 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 7 : i64}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.f.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s7.a <{direction = 0 : i32, hierarchical_name = "top.f.a", lifetime = 1 : i32, name = "a", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s8.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.type.class_type @s9.C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 11 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s9.C>, this_variable_path = "top.C::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.C::@s54.this}> {
          talos.sv.symbol.class_property @s10.n <{hierarchical_name = "top.C::n", name = "n", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 13 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.variable @s54.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 94 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s9.C>}> {}
        }
        talos.sv.symbol.subroutine @s23.g <{default_lifetime = 1 : i32, hierarchical_name = "top.g", name = "g", node_id = 35 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s23.g::@s25.g, semantic_type = !talos.subroutine<(!talos.class_handle<@s1.$root::@s4.top::@s9.C>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 36 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 37 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s24.c <{direction = 0 : i32, hierarchical_name = "top.g.c", lifetime = 1 : i32, name = "c", node_id = 38 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s9.C>}> {}
          talos.sv.symbol.variable @s25.g <{hierarchical_name = "top.g.g", is_compiler_generated, lifetime = 1 : i32, name = "g", node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.type.covergroup_type @s26.cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "top.cg", name = "cg", node_id = 40 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s26.cg>}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.covergroup_body @s27 <{hierarchical_name = "top.cg", node_id = 41 : i64, option_count = 0 : i64}> {
            talos.sv.symbol.coverpoint @s41 <{expression_roles = [0 : i32], has_iff = false, hierarchical_name = "top.cg", node_id = 65 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
              talos.sv.expression.conversion <{node_id = 66 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_implicit = true, is_signed = true} {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 67 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23.g, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                  // expected-error@+1 {{a covergroup sample can't call the static function 'top.f', because other code names its argument 'a'}}
                  talos.sv.expression.new_class <{is_super_class = false, node_id = 68 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s9.C>}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s52.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 87 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s26.cg>}> {
          talos.sv.expression.new_covergroup <{argument_count = 0 : i64, defaulted_arguments = array<i64>, node_id = 88 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s26.cg>}> {}
        }
        talos.sv.symbol.procedural_block @s53 <{hierarchical_name = "top", node_id = 89 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 90 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 91 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.o, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              // expected-note@+1 {{the argument is named here}}
              talos.sv.expression.hierarchical_value <{node_id = 93 : i64, referenced_path = "top.f.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
        }
      }
    }
  }
}

// -----

// class D extends B; ... function int base(); return super.get(); endfunction
// covergroup cg; coverpoint d.base(); endgroup
// initial o = f.a;
// D::get calls f, but super.get() is always the method of B (IEEE 1800-2023
// 8.15), so no sample calls f.

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.o <{hierarchical_name = "top.o", lifetime = 1 : i32, name = "o", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s6.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 6 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 7 : i64}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.f.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s7.a <{direction = 0 : i32, hierarchical_name = "top.f.a", lifetime = 1 : i32, name = "a", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s8.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.type.class_type @s9.B <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 11 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s9.B>, this_variable_path = "top.B::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.B::@s73.this}> {
          talos.sv.symbol.subroutine @s10.get <{hierarchical_name = "top.B::get", is_declared_virtual, is_virtual, name = "get", node_id = 12 : i64, return_variable_path = "top.B::get.get", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.B::@s10.get::@s11.get, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32, this_variable_path = "top.B::get.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.B::@s10.get::@s12.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.return <{node_id = 13 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
            talos.sv.symbol.variable @s11.get <{hierarchical_name = "top.B::get.get", is_compiler_generated, name = "get", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            talos.sv.symbol.variable @s12.this <{hierarchical_name = "top.B::get.this", is_compiler_generated, is_const, name = "this", node_id = 16 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s9.B>}> {}
          }
          talos.sv.symbol.variable @s73.this <{hierarchical_name = "top.B::this", is_compiler_generated, is_const, name = "this", node_id = 126 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s9.B>}> {}
        }
        talos.sv.type.class_type @s25.D <{base_class = !talos.class_handle<@s1.$root::@s4.top::@s9.B>, bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.D", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D", node_id = 37 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.D>, this_variable_path = "top.D::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s25.D::@s74.this}> {
          talos.sv.source.class_extends <{base_definition = @s1.$root::@s3.top::@s4.top::@s9.B, node_id = 38 : i64}> {}
          talos.sv.symbol.subroutine @s26.get <{hierarchical_name = "top.D::get", is_declared_virtual, is_virtual, name = "get", node_id = 39 : i64, override_path = "top.B::get", override_symbol = @s1.$root::@s3.top::@s4.top::@s9.B::@s10.get, return_variable_path = "top.D::get.get", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s25.D::@s26.get::@s27.get, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32, this_variable_path = "top.D::get.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s25.D::@s26.get::@s28.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.return <{node_id = 40 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 41 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 42 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.symbol.variable @s27.get <{hierarchical_name = "top.D::get.get", is_compiler_generated, name = "get", node_id = 43 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            talos.sv.symbol.variable @s28.this <{hierarchical_name = "top.D::get.this", is_compiler_generated, is_const, name = "this", node_id = 44 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.D>}> {}
          }
          talos.sv.symbol.subroutine @s29.base <{hierarchical_name = "top.D::base", name = "base", node_id = 45 : i64, return_variable_path = "top.D::base.base", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s25.D::@s29.base::@s30.base, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32, this_variable_path = "top.D::base.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s25.D::@s29.base::@s31.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.return <{node_id = 46 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "get", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = true, is_system_call = false, node_id = 47 : i64, referenced_path = "top.B::get", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.B::@s10.get, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {}
            }
            talos.sv.symbol.variable @s30.base <{hierarchical_name = "top.D::base.base", is_compiler_generated, name = "base", node_id = 48 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            talos.sv.symbol.variable @s31.this <{hierarchical_name = "top.D::base.this", is_compiler_generated, is_const, name = "this", node_id = 49 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.D>}> {}
          }
          talos.sv.symbol.variable @s74.this <{hierarchical_name = "top.D::this", is_compiler_generated, is_const, name = "this", node_id = 127 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.D>}> {}
        }
        talos.sv.symbol.variable @s44.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 70 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.D>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 71 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.D>}> {}
        }
        talos.sv.type.covergroup_type @s45.cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "top.cg", name = "cg", node_id = 72 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s45.cg>}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.covergroup_body @s46 <{hierarchical_name = "top.cg", node_id = 73 : i64, option_count = 0 : i64}> {
            talos.sv.symbol.coverpoint @s60 <{expression_roles = [0 : i32], has_iff = false, hierarchical_name = "top.cg", node_id = 97 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
              talos.sv.expression.conversion <{node_id = 98 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_implicit = true, is_signed = true} {
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "base", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 99 : i64, referenced_path = "top.D::base", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s25.D::@s29.base, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 100 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s44.d, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.D>}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s71.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 119 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s45.cg>}> {
          talos.sv.expression.new_covergroup <{argument_count = 0 : i64, defaulted_arguments = array<i64>, node_id = 120 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s45.cg>}> {}
        }
        talos.sv.symbol.procedural_block @s72 <{hierarchical_name = "top", node_id = 121 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 122 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 123 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 124 : i64, referenced_path = "top.o", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.o, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              talos.sv.expression.hierarchical_value <{node_id = 125 : i64, referenced_path = "top.f.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
        }
      }
    }
  }
}
