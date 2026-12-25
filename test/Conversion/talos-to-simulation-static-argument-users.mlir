// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// function int unread(input int b); return b; endfunction
// function void shows(input int c); $strobe(c); endfunction
// function void sampled(input int d); endfunction
// task empty(input int e); endtask
// clocking cb @(posedge x); input s = sampled.d; endclocking
// initial begin
//   x = unread(1); unread.b = 2; shows(3); sampled(4); empty(5);
//   x = empty.e; x = cb.s;
// end
// The arguments are static variables. A call writes the one that other code
// writes, and the function reads it back; the one that the $strobe reads at the
// end of the time slot; the one that the clocking block samples; and that of a
// task whose body does not name it (IEEE 1800-2023 6.21, 13.3.1, 13.4.2, 14.3,
// 21.2.2).

// CHECK-DAG: simulation.storage.decl [[B:[0-9]+]] {{.*}} hierarchy "top.unread.b"
// CHECK-DAG: simulation.storage.decl [[C:[0-9]+]] {{.*}} hierarchy "top.shows.c"
// CHECK-DAG: simulation.storage.decl [[D:[0-9]+]] {{.*}} hierarchy "top.sampled.d"
// CHECK-DAG: simulation.storage.decl [[E:[0-9]+]] {{.*}} hierarchy "top.empty.e"

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[VB:.+]] = simulation.context.storage %{{.+}}{{\[}}[[B]]]
// CHECK-NEXT: simulation.ref.store %c1_i32 to %[[VB]]
// CHECK-NEXT: %[[LB:.+]] = simulation.ref.load %[[VB]]
// CHECK-NEXT: simulation.return %[[LB]]

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[VC:.+]] = simulation.context.storage %{{.+}}{{\[}}[[C]]]
// CHECK-NEXT: simulation.ref.store %c3_i32 to %[[VC]]
// CHECK-NEXT: simulation.spawn @unit_1.fork{{[^(]*}}(%{{.+}}, %[[VC]]) {{.*}}simulation.postponed_display

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[VD:.+]] = simulation.context.storage %{{.+}}{{\[}}[[D]]]
// CHECK-NEXT: simulation.ref.store %c4_i32 to %[[VD]]

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[VE:.+]] = simulation.context.storage %{{.+}}{{\[}}[[E]]]
// CHECK-NEXT: simulation.ref.store %c5_i32 to %[[VE]]

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s6.unread <{default_lifetime = 1 : i32, hierarchical_name = "top.unread", name = "unread", node_id = 6 : i64, return_variable_path = "top.unread.unread", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.unread::@s8.unread, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 7 : i64}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.unread.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.unread::@s7.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.formal_argument @s7.b <{direction = 0 : i32, hierarchical_name = "top.unread.b", lifetime = 1 : i32, name = "b", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s8.unread <{hierarchical_name = "top.unread.unread", is_compiler_generated, lifetime = 1 : i32, name = "unread", node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s9.shows <{default_lifetime = 1 : i32, hierarchical_name = "top.shows", name = "shows", node_id = 11 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 12 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$strobe", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 13 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top.shows", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s9.shows}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.shows.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.shows::@s10.c, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s10.c <{direction = 0 : i32, hierarchical_name = "top.shows.c", lifetime = 1 : i32, name = "c", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s11.sampled <{default_lifetime = 1 : i32, hierarchical_name = "top.sampled", name = "sampled", node_id = 16 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 17 : i64}> {}
          talos.sv.symbol.formal_argument @s12.d <{direction = 0 : i32, hierarchical_name = "top.sampled.d", lifetime = 1 : i32, name = "d", node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s13.empty <{default_lifetime = 1 : i32, hierarchical_name = "top.empty", name = "empty", node_id = 19 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 20 : i64}> {}
          talos.sv.symbol.formal_argument @s14.e <{direction = 0 : i32, hierarchical_name = "top.empty.e", lifetime = 1 : i32, name = "e", node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.clocking_block @s15.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 22 : i64}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 23 : i64}> {
            talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
          talos.sv.symbol.clock_var @s16.s <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.s", input_edge = 0 : i32, lifetime = 1 : i32, name = "s", node_id = 25 : i64, output_edge = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            talos.sv.expression.hierarchical_value <{node_id = 26 : i64, referenced_path = "top.sampled.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.sampled::@s12.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
          }
        }
        talos.sv.symbol.procedural_block @s17 <{hierarchical_name = "top", node_id = 27 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 28 : i64}> {
            talos.sv.statement.list <{node_id = 29 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "unread", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 33 : i64, referenced_path = "top.unread", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.unread, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.hierarchical_value <{node_id = 37 : i64, referenced_path = "top.unread.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.unread::@s7.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 38 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 39 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "shows", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 40 : i64, referenced_path = "top.shows", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.shows, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 43 : i64, referenced_path = "top.sampled", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.sampled, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.integer_literal <{constant_value = "4", is_declared_unsized = true, node_id = 44 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 45 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "empty", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 46 : i64, referenced_path = "top.empty", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.empty, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
                  talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 47 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 48 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 49 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.hierarchical_value <{node_id = 51 : i64, referenced_path = "top.empty.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.empty::@s14.e, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 52 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 53 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.cb.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.cb::@s16.s, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.x", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.x, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.sampled.d", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s11.sampled::@s12.d, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
