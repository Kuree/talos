// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The statement follows the path. The wait only names head (9.4.2.2).
//   always @* result = head.next.next.next.value;

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[HEAD:arg[0-9]+]]: !simulation.ref<!simulation.class_handle<
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.change %[[HEAD]] to
// CHECK-COUNT-4: simulation.managed.load
// CHECK-NOT: simulation.managed.load

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s5.node <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = true, hierarchical_name = "top.node", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "node", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.node>, this_variable_path = "top.node::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.node::@s23.this}> {
          talos.sv.symbol.class_property @s6.next <{hierarchical_name = "top.node::next", name = "next", node_id = 6 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.node>}> {}
          talos.sv.symbol.class_property @s7.value <{hierarchical_name = "top.node::value", name = "value", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.subroutine @s8.randomize <{hierarchical_name = "top.node::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 8 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 9 : i64}> {}
          }
          talos.sv.symbol.subroutine @s9.pre_randomize <{hierarchical_name = "top.node::pre_randomize", is_builtin, name = "pre_randomize", node_id = 10 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 11 : i64}> {}
          }
          talos.sv.symbol.subroutine @s10.post_randomize <{hierarchical_name = "top.node::post_randomize", is_builtin, name = "post_randomize", node_id = 12 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 13 : i64}> {}
          }
          talos.sv.symbol.subroutine @s11.get_randstate <{hierarchical_name = "top.node::get_randstate", is_builtin, name = "get_randstate", node_id = 14 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 15 : i64}> {}
          }
          talos.sv.symbol.subroutine @s12.set_randstate <{hierarchical_name = "top.node::set_randstate", is_builtin, name = "set_randstate", node_id = 16 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 17 : i64}> {}
            talos.sv.symbol.formal_argument @s13.state <{direction = 0 : i32, hierarchical_name = "top.node::set_randstate.state", name = "state", node_id = 18 : i64, semantic_type = !talos.string}> {}
          }
          talos.sv.symbol.subroutine @s14.srandom <{hierarchical_name = "top.node::srandom", is_builtin, name = "srandom", node_id = 19 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 20 : i64}> {}
            talos.sv.symbol.formal_argument @s15.seed <{direction = 0 : i32, hierarchical_name = "top.node::srandom.seed", name = "seed", node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
          talos.sv.symbol.subroutine @s16.rand_mode <{hierarchical_name = "top.node::rand_mode", is_builtin, name = "rand_mode", node_id = 22 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 23 : i64}> {}
            talos.sv.symbol.formal_argument @s17.on_ff <{direction = 0 : i32, hierarchical_name = "top.node::rand_mode.on_ff", name = "on_ff", node_id = 24 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          }
          talos.sv.symbol.subroutine @s18.constraint_mode <{hierarchical_name = "top.node::constraint_mode", is_builtin, name = "constraint_mode", node_id = 25 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 26 : i64}> {}
            talos.sv.symbol.formal_argument @s19.on_ff <{direction = 0 : i32, hierarchical_name = "top.node::constraint_mode.on_ff", name = "on_ff", node_id = 27 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          }
          talos.sv.symbol.variable @s23.this <{hierarchical_name = "top.node::this", is_compiler_generated, is_const, name = "this", node_id = 41 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.node>}> {}
        }
        talos.sv.symbol.variable @s20.head <{hierarchical_name = "top.head", lifetime = 1 : i32, name = "head", node_id = 28 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.node>}> {}
        talos.sv.symbol.variable @s21.result <{hierarchical_name = "top.result", lifetime = 1 : i32, name = "result", node_id = 29 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.procedural_block @s22 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 31 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 32 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 33 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.result", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s21.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.member_access <{node_id = 36 : i64, referenced_path = "top.node::value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.node::@s7.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "value"} {
                  talos.sv.expression.member_access <{node_id = 37 : i64, referenced_path = "top.node::next", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.node::@s6.next, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.node>}> attributes {member_name = "next"} {
                    talos.sv.expression.member_access <{node_id = 38 : i64, referenced_path = "top.node::next", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.node::@s6.next, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.node>}> attributes {member_name = "next"} {
                      talos.sv.expression.member_access <{node_id = 39 : i64, referenced_path = "top.node::next", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.node::@s6.next, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.node>}> attributes {member_name = "next"} {
                        talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.head", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.head, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.node>}> {}
                      }
                    }
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}

