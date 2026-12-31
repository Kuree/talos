// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.2: an event expression calling a method reevaluates when
// an element or the size of an array the method reads changes. The elements
// of a queue change in place, without a change of the handle the variable
// holds: the process watches the queue's elements as well as the variable.
// The process and the observer call a copy of the method that reports the
// queue it reads.
//
//   module top;
//     int q[$];
//     class C;
//       function int rl(); return q.sum(); endfunction
//     endclass
//     C c = new;
//     int n;
//     always @(c.rl()) n++;
//   endmodule

// CHECK: simulation.func private @[[COPY:unit_0\.__talos_reports_reads_[0-9]+]](%arg0
// CHECK: %[[READ:[0-9]+]] = simulation.managed.watch container_size
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[READ]]

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.observer.reads_begin %arg0
// CHECK: simulation.call @[[COPY]](%arg0,
// CHECK: %[[Q:[0-9]+]] = simulation.ref.load %arg1 : !simulation.ref<!simulation.queue<i32, 0>>
// CHECK-NEXT: %[[W:[0-9]+]] = simulation.managed.watch container_size %[[Q]]
// CHECK-NEXT: simulation.observer.bind @observer_{{[0-9_]+}} values(%arg1, %arg2, %arg1, %arg2, %[[W]] :
// CHECK: simulation.suspend.observe
// CHECK-SAME: simulation.reports_managed_reads

!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!queue = !talos.queue<!int, 0>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !queue}> {
        }
        talos.sv.type.class_type @s6.C <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 6 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s6.C>, this_variable_path = "top.C::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.C::@s25.this}> {
          talos.sv.symbol.subroutine @s7.rl <{hierarchical_name = "top.C::rl", name = "rl", node_id = 7 : i64, return_variable_path = "top.C::rl.rl", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.C::@s7.rl::@s8.rl, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32, this_variable_path = "top.C::rl.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.C::@s7.rl::@s9.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.return <{node_id = 8 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 9 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top.C::rl", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s6.C::@s7.rl}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.symbol.variable @s8.rl <{hierarchical_name = "top.C::rl.rl", is_compiler_generated, name = "rl", node_id = 11 : i64, semantic_type = !int}> {
            }
            talos.sv.symbol.variable @s9.this <{hierarchical_name = "top.C::rl.this", is_compiler_generated, is_const, name = "this", node_id = 12 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s6.C>}> {
            }
          }
          talos.sv.symbol.subroutine @s10.randomize <{hierarchical_name = "top.C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 13 : i64, semantic_type = !talos.subroutine<() -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 14 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s11.pre_randomize <{hierarchical_name = "top.C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 15 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 16 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s12.post_randomize <{hierarchical_name = "top.C::post_randomize", is_builtin, name = "post_randomize", node_id = 17 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 18 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s13.get_randstate <{hierarchical_name = "top.C::get_randstate", is_builtin, name = "get_randstate", node_id = 19 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 20 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s14.set_randstate <{hierarchical_name = "top.C::set_randstate", is_builtin, name = "set_randstate", node_id = 21 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 22 : i64}> {
            }
            talos.sv.symbol.formal_argument @s15.state <{direction = 0 : i32, hierarchical_name = "top.C::set_randstate.state", name = "state", node_id = 23 : i64, semantic_type = !talos.string}> {
            }
          }
          talos.sv.symbol.subroutine @s16.srandom <{hierarchical_name = "top.C::srandom", is_builtin, name = "srandom", node_id = 24 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 25 : i64}> {
            }
            talos.sv.symbol.formal_argument @s17.seed <{direction = 0 : i32, hierarchical_name = "top.C::srandom.seed", name = "seed", node_id = 26 : i64, semantic_type = !int}> {
            }
          }
          talos.sv.symbol.subroutine @s18.rand_mode <{hierarchical_name = "top.C::rand_mode", is_builtin, name = "rand_mode", node_id = 27 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 28 : i64}> {
            }
            talos.sv.symbol.formal_argument @s19.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::rand_mode.on_ff", name = "on_ff", node_id = 29 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.subroutine @s20.constraint_mode <{hierarchical_name = "top.C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 30 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 31 : i64}> {
            }
            talos.sv.symbol.formal_argument @s21.on_ff <{direction = 0 : i32, hierarchical_name = "top.C::constraint_mode.on_ff", name = "on_ff", node_id = 32 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.variable @s25.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 44 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s6.C>}> {
          }
        }
        talos.sv.symbol.variable @s22.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 33 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s6.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 34 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s6.C>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.variable @s23.n <{hierarchical_name = "top.n", lifetime = 1 : i32, name = "n", node_id = 35 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s24 <{hierarchical_name = "top", node_id = 36 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 37 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 38 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "rl", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 39 : i64, referenced_path = "top.C::rl", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.C::@s7.rl, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.c, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s6.C>}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
              talos.sv.expression.unary_op <{node_id = 42 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23.n, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
      }
    }
  }
}

