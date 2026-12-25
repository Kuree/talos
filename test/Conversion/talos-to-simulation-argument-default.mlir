// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 --split-input-file | FileCheck %s

// The default of an argument is evaluated by the call that omits it, and not by
// the subroutine that declares it (IEEE 1800-2023 13.5.3).

//   function static int f(input int a); return a; endfunction
//   function automatic int g(input int x = f(1)); return x; endfunction
//   always_comb y = f.a + g(4);
// No code calls f, so that the process waits for f.a, which it doesn't write
// (9.2.2.2.1).

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[A:[^ :]+]]: !simulation.ref<i32> {{{[^}]*}}simulation.descriptor_id = 0 : i64}
// CHECK: simulation.ref.load %[[A]]
// CHECK: simulation.suspend.change %[[A]]

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.subroutine @s5.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 5 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.f::@s7.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 6 : i64}> {
            talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "top.f.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.f::@s6.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s6.a <{direction = 0 : i32, hierarchical_name = "top.f.a", lifetime = 1 : i32, name = "a", node_id = 8 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s7.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s8.g <{hierarchical_name = "top.g", name = "g", node_id = 10 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.g::@s10.g, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 11 : i64}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.g.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.g::@s9.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s9.x <{direction = 0 : i32, hierarchical_name = "top.g.x", name = "x", node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 14 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.variable @s10.g <{hierarchical_name = "top.g.g", is_compiler_generated, name = "g", node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.variable @s11.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 18 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              talos.sv.expression.binary_op <{node_id = 22 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.hierarchical_value <{node_id = 23 : i64, referenced_path = "top.f.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.f::@s6.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 24 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.g, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// -----

//   class B; int n; function new(int a = v); n = a; endfunction endclass
//   class D extends B; endclass
// The implicit constructor of D omits the argument of the one of B (8.7).

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NOT: simulation.context.storage
// CHECK: simulation.return
// CHECK-LABEL: simulation.func private @{{.*}}_D_implicit_new(
// CHECK: %[[V:.+]] = simulation.context.storage %arg0[0]
// CHECK: %[[DEFAULT:.+]] = simulation.ref.load %[[V]]
// CHECK: simulation.class.direct_call @unit_0 %{{.+}}(%[[DEFAULT]])

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.type.class_type @s6.B <{bitstream_width = 32 : i64, constructor_path = "top.B::new", constructor_symbol = @s1.$root::@s3.top::@s4.top::@s6.B::@s8.new, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 6 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s6.B>, this_variable_path = "top.B::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.B::@s38.this}> {
          talos.sv.symbol.class_property @s7.n <{hierarchical_name = "top.B::n", name = "n", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.subroutine @s8.new <{hierarchical_name = "top.B::new", is_constructor, name = "new", node_id = 8 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "top.B::new.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.B::@s8.new::@s10.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.B::n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.B::@s7.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.B::new.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.B::@s8.new::@s9.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.symbol.formal_argument @s9.a <{direction = 0 : i32, hierarchical_name = "top.B::new.a", name = "a", node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
            talos.sv.symbol.variable @s10.this <{hierarchical_name = "top.B::new.this", is_compiler_generated, is_const, name = "this", node_id = 15 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s6.B>}> {}
          }
          talos.sv.symbol.variable @s38.this <{hierarchical_name = "top.B::this", is_compiler_generated, is_const, name = "this", node_id = 61 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s6.B>}> {}
        }
        talos.sv.type.class_type @s23.D <{base_class = !talos.class_handle<@s1.$root::@s4.top::@s6.B>, bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.D", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D", node_id = 36 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s23.D>, this_variable_path = "top.D::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s23.D::@s39.this}> {
          talos.sv.source.class_extends <{base_definition = @s1.$root::@s3.top::@s4.top::@s6.B, node_id = 37 : i64}> {}
          talos.sv.symbol.transparent_member @s24.n <{hierarchical_name = "top.D::n", name = "n", node_id = 38 : i64}> {}
          talos.sv.symbol.variable @s39.this <{hierarchical_name = "top.D::this", is_compiler_generated, is_const, name = "this", node_id = 62 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s23.D>}> {}
        }
        talos.sv.symbol.variable @s37.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 59 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s23.D>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 60 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s23.D>}> {}
        }
      }
    }
  }
}

// -----

//   function automatic int give(int k = f(7)); return k; endfunction
//   covergroup cg(int z = f.x); p: coverpoint give(3) ...; endgroup
//   cg g = new(1);
// The sample neither calls f nor reads f.x.

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.call @unit_1(

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s6.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 6 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 7 : i64}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.f.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s7.x <{direction = 0 : i32, hierarchical_name = "top.f.x", lifetime = 1 : i32, name = "x", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s8.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s9.give <{hierarchical_name = "top.give", name = "give", node_id = 11 : i64, return_variable_path = "top.give.give", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s9.give::@s11.give, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 12 : i64}> {
            talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.give.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.give::@s10.k, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s10.k <{direction = 0 : i32, hierarchical_name = "top.give.k", name = "k", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 15 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.variable @s11.give <{hierarchical_name = "top.give.give", is_compiler_generated, name = "give", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.type.covergroup_type @s12.cg <{constructor_argument_count = 1 : i64, constructor_formals = [@s1.$root::@s3.top::@s4.top::@s12.cg::@s13.z], coverage_event_kind = 0 : i32, has_coverage_event = false, hierarchical_name = "top.cg", name = "cg", node_id = 18 : i64, sample_formal_count = 0 : i64, sample_formals = [], semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s12.cg>}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.symbol.formal_argument @s13.z <{direction = 0 : i32, hierarchical_name = "top.cg::z", is_const, name = "z", node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            talos.sv.expression.hierarchical_value <{node_id = 20 : i64, referenced_path = "top.f.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.covergroup_body @s14 <{hierarchical_name = "top.cg", node_id = 21 : i64, option_count = 0 : i64}> {
            talos.sv.symbol.subroutine @s27.sample <{hierarchical_name = "top.cg.sample", is_builtin, name = "sample", node_id = 43 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.list <{node_id = 44 : i64}> {}
            }
            talos.sv.symbol.coverpoint @s28.p <{expression_roles = [0 : i32], has_iff = false, hierarchical_name = "top.cg.p", name = "p", node_id = 45 : i64, option_count = 0 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
              talos.sv.expression.conversion <{node_id = 46 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "3", is_implicit = true, is_signed = true} {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "give", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 47 : i64, referenced_path = "top.give", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.give, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {folded_constant = "3", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 48 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.symbol.coverage_bin @s39.three <{bins_kind = 0 : i32, child_roles = array<i64: 5>, has_iff = false, has_number_of_bins = false, has_set_coverage = false, has_with = false, hierarchical_name = "top.cg.p.three", is_array = false, is_default = false, is_default_sequence = false, is_wildcard = false, name = "three", node_id = 67 : i64, transition_range_has_repeat_from = array<i64>, transition_range_has_repeat_to = array<i64>, transition_range_item_counts = array<i64>, transition_range_repeat_kinds = array<i64>, transition_set_count = 0 : i64, transition_set_range_counts = array<i64>, value_count = 1 : i64}> {
                talos.sv.expression.conversion <{node_id = 68 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {folded_constant = "3", is_implicit = true, is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 69 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s40.g <{hierarchical_name = "top.g", lifetime = 1 : i32, name = "g", node_id = 70 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s12.cg>}> {
          talos.sv.expression.new_covergroup <{argument_count = 1 : i64, defaulted_arguments = array<i64: 0>, node_id = 71 : i64, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s12.cg>}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 72 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
        }
        talos.sv.symbol.procedural_block @s41 <{hierarchical_name = "top", node_id = 73 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 74 : i64}> {
            talos.sv.statement.list <{node_id = 75 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 76 : i64}> {
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "sample", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 77 : i64, referenced_path = "top.cg.sample", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.cg::@s14::@s27.sample, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 78 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s40.g, semantic_type = !talos.covergroup_handle<@s1.$root::@s4.top::@s12.cg>}> {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 79 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 80 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.hierarchical_value <{node_id = 82 : i64, referenced_path = "top.f.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
