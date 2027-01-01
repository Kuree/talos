// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 --split-input-file --verify-diagnostics

// virtual bus v = z;
// function automatic int k(); return v.h.n; endfunction
// covergroup cg; coverpoint v.f.f; coverpoint k(); endgroup
// A covergroup sample, which can run in the middle of a call of the subroutine,
// doesn't name a static variable of a subroutine of an interface through a
// virtual interface, here the return variable of f and, in a function that the
// sample calls, a variable of h (IEEE 1800-2023 19.3, 25.9).

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.bus <{definition_kind = 1 : i32, hierarchical_name = "bus", name = "bus", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        talos.sv.symbol.instance @s7.z <{hierarchical_name = "top.z", is_uninstantiated = false, name = "z", node_id = 7 : i64, referenced_path = "bus", referenced_symbol = @s0.bus}> {
          talos.sv.symbol.instance_body @s8.bus <{hierarchical_name = "top.z", name = "bus", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s7.z, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.subroutine @s9.f <{default_lifetime = 1 : i32, hierarchical_name = "top.z.f", name = "f", node_id = 9 : i64, return_variable_path = "top.z.f.f", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s7.z::@s8.bus::@s9.f::@s11.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.return <{node_id = 10 : i64}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.z.f.b", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.z::@s8.bus::@s9.f::@s10.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
              talos.sv.symbol.formal_argument @s10.b <{direction = 0 : i32, hierarchical_name = "top.z.f.b", lifetime = 1 : i32, name = "b", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
              talos.sv.symbol.variable @s11.f <{hierarchical_name = "top.z.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            }
            talos.sv.symbol.subroutine @s12.h <{default_lifetime = 1 : i32, hierarchical_name = "top.z.h", name = "h", node_id = 14 : i64, return_variable_path = "top.z.h.h", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s7.z::@s8.bus::@s12.h::@s13.h, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 15 : i64}> {
                talos.sv.statement.variable_declaration <{node_id = 16 : i64, referenced_path = "top.z.h.n", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.z::@s8.bus::@s12.h::@s14.n}> {}
                talos.sv.statement.return <{node_id = 17 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.symbol.variable @s13.h <{hierarchical_name = "top.z.h.h", is_compiler_generated, lifetime = 1 : i32, name = "h", node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
              talos.sv.symbol.variable @s14.n <{hierarchical_name = "top.z.h.n", lifetime = 1 : i32, name = "n", node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            }
          }
        }
        talos.sv.symbol.variable @s15.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 21 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s7.z, "">}> {
          talos.sv.expression.arbitrary_symbol <{node_id = 22 : i64, referenced_path = "top.z", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.z, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s7.z, "">}> {}
        }
        talos.sv.symbol.subroutine @s16.k <{hierarchical_name = "top.k", name = "k", node_id = 23 : i64, return_variable_path = "top.k.k", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s16.k::@s17.k, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 24 : i64}> {
            // expected-error@+1 {{a covergroup sample cannot name the variable 'h.n' of a static subroutine or a named block through a virtual interface}}
            talos.sv.expression.member_access <{node_id = 25 : i64, referenced_path = "top.bus.h.n", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s56.bus::@s60.h::@s62.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "h.n"} {
              talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s15.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s7.z, "">}> {}
            }
          }
          talos.sv.symbol.variable @s17.k <{hierarchical_name = "top.k.k", is_compiler_generated, name = "k", node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.type.covergroup_type @s18.cg <{constructor_argument_count = 0 : i64, constructor_formals = [], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "top.cg", name = "cg", node_id = 28 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@s2.$root::@s5.top::@s18.cg>}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.covergroup_body @s19 <{hierarchical_name = "top.cg", node_id = 29 : i64, option_count = 0 : i64}> {
            talos.sv.symbol.coverpoint @s33.p <{expression_roles = [0 : i32], has_iff = false, hierarchical_name = "top.cg.p", name = "p", node_id = 53 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
              talos.sv.expression.conversion <{node_id = 54 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_implicit = true, is_signed = true} {
                // expected-error@+1 {{a covergroup sample cannot name the variable 'f.f' of a static subroutine or a named block through a virtual interface}}
                talos.sv.expression.member_access <{node_id = 55 : i64, referenced_path = "top.bus.f.f", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s56.bus::@s57.f::@s59.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "f.f"} {
                  talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s15.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s7.z, "">}> {}
                }
              }
            }
            talos.sv.symbol.coverpoint @s44.q <{expression_roles = [0 : i32], has_iff = false, hierarchical_name = "top.cg.q", name = "q", node_id = 75 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
              talos.sv.expression.conversion <{node_id = 76 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_implicit = true, is_signed = true} {
                // expected-note@+1 {{the sample calls the function here}}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "k", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 77 : i64, referenced_path = "top.k", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s16.k, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {}
              }
            }
          }
        }
        talos.sv.symbol.variable @s55.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 96 : i64, semantic_type = !talos.covergroup_handle<@s2.$root::@s5.top::@s18.cg>}> {
          talos.sv.expression.new_covergroup <{argument_count = 0 : i64, defaulted_arguments = array<i64>, node_id = 97 : i64, semantic_type = !talos.covergroup_handle<@s2.$root::@s5.top::@s18.cg>}> {}
        }
        talos.sv.symbol.instance_body @s56.bus <{hierarchical_name = "top.bus", name = "bus", node_id = 98 : i64}> attributes {is_virtual_interface_type_instance = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s7.z, vpi_scope_kind = 601 : i32} {
          talos.sv.symbol.subroutine @s57.f <{default_lifetime = 1 : i32, hierarchical_name = "top.bus.f", name = "f", node_id = 99 : i64, return_variable_path = "top.bus.f.f", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s56.bus::@s57.f::@s59.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.return <{node_id = 100 : i64}> {
              talos.sv.expression.named_value <{node_id = 101 : i64, referenced_path = "top.bus.f.b", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s56.bus::@s57.f::@s58.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
            talos.sv.symbol.formal_argument @s58.b <{direction = 0 : i32, hierarchical_name = "top.bus.f.b", lifetime = 1 : i32, name = "b", node_id = 102 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            talos.sv.symbol.variable @s59.f <{hierarchical_name = "top.bus.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 103 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
          talos.sv.symbol.subroutine @s60.h <{default_lifetime = 1 : i32, hierarchical_name = "top.bus.h", name = "h", node_id = 104 : i64, return_variable_path = "top.bus.h.h", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s56.bus::@s60.h::@s61.h, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 105 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 106 : i64, referenced_path = "top.bus.h.n", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s56.bus::@s60.h::@s62.n}> {}
              talos.sv.statement.return <{node_id = 107 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 108 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.symbol.variable @s61.h <{hierarchical_name = "top.bus.h.h", is_compiler_generated, lifetime = 1 : i32, name = "h", node_id = 109 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            talos.sv.symbol.variable @s62.n <{hierarchical_name = "top.bus.h.n", lifetime = 1 : i32, name = "n", node_id = 110 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
        }
      }
    }
  }
}

// -----

// covergroup cg(int z = v.f.x); p: coverpoint z ...; endgroup
// cg g = new(1);
// The default is evaluated by a new that omits the argument, not by a sample
// (13.5.3).

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.I <{definition_kind = 1 : i32, hierarchical_name = "I", name = "I", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s6.i <{hierarchical_name = "top.i", is_uninstantiated = false, name = "i", node_id = 6 : i64, referenced_path = "I", referenced_symbol = @s0.I}> {
          talos.sv.symbol.instance_body @s7.I <{hierarchical_name = "top.i", name = "I", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.i, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.subroutine @s8.f <{default_lifetime = 1 : i32, hierarchical_name = "top.i.f", name = "f", node_id = 8 : i64, return_variable_path = "top.i.f.f", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s6.i::@s7.I::@s8.f::@s10.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.return <{node_id = 9 : i64}> {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.i.f.x", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.i::@s7.I::@s8.f::@s9.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
              talos.sv.symbol.formal_argument @s9.x <{direction = 0 : i32, hierarchical_name = "top.i.f.x", lifetime = 1 : i32, name = "x", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
              talos.sv.symbol.variable @s10.f <{hierarchical_name = "top.i.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            }
          }
        }
        talos.sv.symbol.variable @s11.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 13 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i, "">}> {
          talos.sv.expression.arbitrary_symbol <{node_id = 14 : i64, referenced_path = "top.i", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.i, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i, "">}> {}
        }
        talos.sv.type.covergroup_type @s12.cg <{constructor_argument_count = 1 : i64, constructor_formals = [@s2.$root::@s4.top::@s5.top::@s12.cg::@s13.z], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "top.cg", name = "cg", node_id = 15 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@s2.$root::@s5.top::@s12.cg>}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.formal_argument @s13.z <{direction = 0 : i32, hierarchical_name = "top.cg::z", is_const, name = "z", node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            talos.sv.expression.member_access <{node_id = 17 : i64, referenced_path = "top.I.f.x", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s42.I::@s43.f::@s44.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "f.x"} {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s11.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.i, "">}> {}
            }
          }
          talos.sv.symbol.covergroup_body @s14 <{hierarchical_name = "top.cg", node_id = 19 : i64, option_count = 0 : i64}> {
            talos.sv.symbol.subroutine @s27.sample <{hierarchical_name = "top.cg.sample", is_builtin, name = "sample", node_id = 41 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 42 : i64}> {}
            }
            talos.sv.symbol.coverpoint @s28.p <{expression_roles = [0 : i32], has_iff = false, hierarchical_name = "top.cg.p", name = "p", node_id = 43 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
              talos.sv.expression.conversion <{node_id = 44 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_implicit = true, is_signed = true} {
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.cg::z", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s12.cg::@s13.z, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
              talos.sv.symbol.coverage_bin @s39.three <{bins_kind = 0 : i32, child_roles = array<i64: 5>, has_iff = false, has_number_of_bins = false, has_set_coverage = false, has_with = false, hierarchical_name = "top.cg.p.three", is_array = false, is_default = false, is_default_sequence = false, is_wildcard = false, name = "three", node_id = 64 : i64, transition_range_has_repeat_from = array<i64>, transition_range_has_repeat_to = array<i64>, transition_range_item_counts = array<i64>, transition_range_repeat_kinds = array<i64>, transition_set_count = 0 : i64, transition_set_range_counts = array<i64>, value_count = 1 : i64}> {
                talos.sv.expression.conversion <{node_id = 65 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "3", is_implicit = true, is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 66 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s40.g <{hierarchical_name = "top.g", lifetime = 1 : i32, name = "g", node_id = 67 : i64, semantic_type = !talos.covergroup_handle<@s2.$root::@s5.top::@s12.cg>}> {
          talos.sv.expression.new_covergroup <{argument_count = 1 : i64, defaulted_arguments = array<i64: 0>, node_id = 68 : i64, semantic_type = !talos.covergroup_handle<@s2.$root::@s5.top::@s12.cg>}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 69 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
        }
        talos.sv.symbol.procedural_block @s41 <{hierarchical_name = "top", node_id = 70 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 71 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "sample", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 72 : i64, referenced_path = "top.cg.sample", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s12.cg::@s14::@s27.sample, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "top.g", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s40.g, semantic_type = !talos.covergroup_handle<@s2.$root::@s5.top::@s12.cg>}> {}
            }
          }
        }
        talos.sv.symbol.instance_body @s42.I <{hierarchical_name = "top.I", name = "I", node_id = 74 : i64}> attributes {is_virtual_interface_type_instance = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.i, vpi_scope_kind = 601 : i32} {
          talos.sv.symbol.subroutine @s43.f <{default_lifetime = 1 : i32, hierarchical_name = "top.I.f", name = "f", node_id = 75 : i64, return_variable_path = "top.I.f.f", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s42.I::@s43.f::@s45.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.return <{node_id = 76 : i64}> {
              talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "top.I.f.x", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s42.I::@s43.f::@s44.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
            talos.sv.symbol.formal_argument @s44.x <{direction = 0 : i32, hierarchical_name = "top.I.f.x", lifetime = 1 : i32, name = "x", node_id = 78 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
            talos.sv.symbol.variable @s45.f <{hierarchical_name = "top.I.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 79 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
        }
      }
    }
  }
}
