// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// class B; bit q[$]; endclass
// module top; B p[2];
//   function automatic void clear(); p[0].q.delete(); endfunction
//   always_comb clear();
// endmodule
// IEEE 1800-2023 7.10.2.3, 9.2.2.2.1: the handle only selects the queue that
// delete() changes, so the block does not wait for it.

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.call @unit_0(
// CHECK-NOT: simulation.suspend
// CHECK: {{^    }$}}

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.class_type @s3.B <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "B", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.B>, this_variable_path = "B::this", this_variable_symbol = @s1.$root::@s2::@s3.B::@s22.this}> {
        talos.sv.symbol.class_property @s4.q <{hierarchical_name = "B::q", name = "q", node_id = 4 : i64, semantic_type = !talos.queue<!talos.integral<1, false, false, 0 : 0, bit>, 0>}> {}
        talos.sv.symbol.subroutine @s5.randomize <{hierarchical_name = "B::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 5 : i64, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {}
        }
        talos.sv.symbol.subroutine @s6.pre_randomize <{hierarchical_name = "B::pre_randomize", is_builtin, name = "pre_randomize", node_id = 7 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 8 : i64}> {}
        }
        talos.sv.symbol.subroutine @s7.post_randomize <{hierarchical_name = "B::post_randomize", is_builtin, name = "post_randomize", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 10 : i64}> {}
        }
        talos.sv.symbol.subroutine @s8.get_randstate <{hierarchical_name = "B::get_randstate", is_builtin, name = "get_randstate", node_id = 11 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 12 : i64}> {}
        }
        talos.sv.symbol.subroutine @s9.set_randstate <{hierarchical_name = "B::set_randstate", is_builtin, name = "set_randstate", node_id = 13 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 14 : i64}> {}
          talos.sv.symbol.formal_argument @s10.state <{direction = 0 : i32, hierarchical_name = "B::set_randstate.state", name = "state", node_id = 15 : i64, semantic_type = !talos.string}> {}
        }
        talos.sv.symbol.subroutine @s11.srandom <{hierarchical_name = "B::srandom", is_builtin, name = "srandom", node_id = 16 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 17 : i64}> {}
          talos.sv.symbol.formal_argument @s12.seed <{direction = 0 : i32, hierarchical_name = "B::srandom.seed", name = "seed", node_id = 18 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s13.rand_mode <{hierarchical_name = "B::rand_mode", is_builtin, name = "rand_mode", node_id = 19 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 20 : i64}> {}
          talos.sv.symbol.formal_argument @s14.on_ff <{direction = 0 : i32, hierarchical_name = "B::rand_mode.on_ff", name = "on_ff", node_id = 21 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        }
        talos.sv.symbol.subroutine @s15.constraint_mode <{hierarchical_name = "B::constraint_mode", is_builtin, name = "constraint_mode", node_id = 22 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 23 : i64}> {}
          talos.sv.symbol.formal_argument @s16.on_ff <{direction = 0 : i32, hierarchical_name = "B::constraint_mode.on_ff", name = "on_ff", node_id = 24 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        }
        talos.sv.symbol.variable @s22.this <{hierarchical_name = "B::this", is_compiler_generated, is_const, name = "this", node_id = 38 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.B>}> {}
      }
    }
    talos.sv.symbol.instance @s17.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 25 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s18.top <{hierarchical_name = "top", name = "top", node_id = 26 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s19.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 27 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.class_handle<@s1.$root::@s2::@s3.B>>}> {}
        talos.sv.symbol.subroutine @s20.clear <{hierarchical_name = "top.clear", name = "clear", node_id = 28 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "delete", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 30 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top.clear", system_scope_symbol = @s1.$root::@s17.top::@s18.top::@s20.clear}> attributes {is_signed = false} {
              talos.sv.expression.member_access <{node_id = 31 : i64, referenced_path = "B::q", referenced_symbol = @s1.$root::@s2::@s3.B::@s4.q, semantic_type = !talos.queue<!talos.integral<1, false, false, 0 : 0, bit>, 0>}> attributes {is_signed = false, member_name = "q"} {
                talos.sv.expression.element_select <{node_id = 32 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.B>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s19.p, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.class_handle<@s1.$root::@s2::@s3.B>>}> attributes {is_signed = false} {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 34 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s21 <{hierarchical_name = "top", node_id = 35 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 36 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "clear", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 37 : i64, referenced_path = "top.clear", referenced_symbol = @s1.$root::@s17.top::@s18.top::@s20.clear, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {}
          }
        }
      }
    }
  }
}
