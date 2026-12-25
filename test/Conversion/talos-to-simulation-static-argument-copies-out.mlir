// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// task static t(inout int b); #4; endtask
// function static void f(input C h); endfunction
// initial t(x);
// initial begin automatic C c = new; f(c); f.h.p = 7; end
// No statement names b, but the end of a call copies the static variable out,
// which another call may have written since (IEEE 1800-2023 6.21, 13.3.1,
// 13.5.1). Writing f.h.p reads the handle f.h, so that a call of f stores its
// argument (8.4, 13.4.2).

// CHECK-DAG: simulation.storage.decl [[B:[0-9]+]] {{.*}} hierarchy "top.t.b"
// CHECK-DAG: simulation.storage.decl [[H:[0-9]+]] {{.*}} hierarchy "top.f.h"

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[IN:[^ :]+]]: i32
// CHECK-SAME: %[[OUT:[^ :]+]]: !simulation.ref<i32>
// CHECK: %[[VB:.+]] = simulation.context.storage %{{.+}}{{\[}}[[B]]]
// CHECK-NEXT: simulation.ref.store %[[IN]] to %[[VB]]
// CHECK-NEXT: simulation.suspend.delay %{{.+}} to ^{{.+}}(%[[VB]]
// CHECK: ^{{.+}}(%[[LATER:.+]]: !simulation.ref<i32>):
// CHECK: %[[LB:.+]] = simulation.ref.load %[[LATER]]
// CHECK-NEXT: simulation.ref.store %[[LB]] to %[[OUT]]

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[HANDLE:[^ :]+]]: !simulation.class_handle
// CHECK: %[[VH:.+]] = simulation.context.storage %{{.+}}{{\[}}[[H]]]
// CHECK-NEXT: simulation.ref.store %[[HANDLE]] to %[[VH]]

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s5.C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>, this_variable_path = "top.C::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s29.this}> {
          talos.sv.symbol.class_property @s6.p <{hierarchical_name = "top.C::p", name = "p", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.subroutine @s7.randomize <{hierarchical_name = "top.C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 7 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 8 : i64}> {}
          }
          talos.sv.symbol.subroutine @s8.pre_randomize <{hierarchical_name = "top.C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 10 : i64}> {}
          }
          talos.sv.symbol.subroutine @s9.post_randomize <{hierarchical_name = "top.C::post_randomize", is_builtin, name = "post_randomize", node_id = 11 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 12 : i64}> {}
          }
          talos.sv.symbol.subroutine @s10.get_randstate <{hierarchical_name = "top.C::get_randstate", is_builtin, name = "get_randstate", node_id = 13 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 14 : i64}> {}
          }
          talos.sv.symbol.subroutine @s11.set_randstate <{hierarchical_name = "top.C::set_randstate", is_builtin, name = "set_randstate", node_id = 15 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 16 : i64}> {}
            talos.sv.symbol.formal_argument @s12.state <{direction = 0 : i32, hierarchical_name = "top.C::set_randstate.state", name = "state", node_id = 17 : i64, semantic_type = !talos.string}> {}
          }
          talos.sv.symbol.subroutine @s13.srandom <{hierarchical_name = "top.C::srandom", is_builtin, name = "srandom", node_id = 18 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 19 : i64}> {}
            talos.sv.symbol.formal_argument @s14.seed <{direction = 0 : i32, hierarchical_name = "top.C::srandom.seed", name = "seed", node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
          talos.sv.symbol.subroutine @s15.rand_mode <{hierarchical_name = "top.C::rand_mode", is_builtin, name = "rand_mode", node_id = 21 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 22 : i64}> {}
            talos.sv.symbol.formal_argument @s16.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::rand_mode.on_ff", name = "on_ff", node_id = 23 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          }
          talos.sv.symbol.subroutine @s17.constraint_mode <{hierarchical_name = "top.C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 24 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 25 : i64}> {}
            talos.sv.symbol.formal_argument @s18.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::constraint_mode.on_ff", name = "on_ff", node_id = 26 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          }
          talos.sv.symbol.variable @s29.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 59 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
        }
        talos.sv.symbol.variable @s19.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.variable @s20.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s21.t <{default_lifetime = 1 : i32, hierarchical_name = "top.t", name = "t", node_id = 29 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 30 : i64}> {
            talos.sv.timing.delay <{node_id = 31 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
            talos.sv.statement.empty <{node_id = 33 : i64}> {}
          }
          talos.sv.symbol.formal_argument @s22.b <{direction = 2 : i32, hierarchical_name = "top.t.b", lifetime = 1 : i32, name = "b", node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s23.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 35 : i64, semantic_type = !talos.subroutine<(!talos.class_handle<@s1.$root::@s4.top::@s5.C>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 36 : i64}> {}
          talos.sv.symbol.formal_argument @s24.h <{direction = 0 : i32, hierarchical_name = "top.f.h", lifetime = 1 : i32, name = "h", node_id = 37 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
        }
        talos.sv.symbol.procedural_block @s25 <{hierarchical_name = "top", node_id = 38 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "t", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 40 : i64, referenced_path = "top.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s21.t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s19.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.empty_argument <{node_id = 43 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s26 <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 44 : i64}> {
          talos.sv.symbol.variable @s27.c <{hierarchical_name = "top.c", name = "c", node_id = 45 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
            talos.sv.expression.new_class <{is_super_class = false, node_id = 46 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
          }
        }
        talos.sv.symbol.procedural_block @s28 <{hierarchical_name = "top", node_id = 47 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s3.top::@s4.top::@s26, node_id = 48 : i64}> {
            talos.sv.statement.list <{node_id = 49 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 50 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s26::@s27.c}> {}
              talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 52 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23.f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s26::@s27.c, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 54 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 55 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.member_access <{node_id = 56 : i64, referenced_path = "top.C::p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s6.p, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "p"} {
                    talos.sv.expression.hierarchical_value <{node_id = 57 : i64, referenced_path = "top.f.h", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23.f::@s24.h, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 58 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
