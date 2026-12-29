// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// assert property (@(posedge clk) check({P, "a"}, $past(v))); where P is a
// string parameter. Constant strings are no contents of a dynamic container that
// an observer has to sample (IEEE 1800-2023 16.5.1), so the monitor evaluates
// the call itself, once at each tick, on the history of those ticks.

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-NOT: simulation.observer.reads_begin
// CHECK: %[[PAST:.*]] = simulation.assert.sampled_history %arg0 from %{{.*}} gate %{{.*}} id {{[0-9]+}} depth 1
// CHECK: simulation.call @unit_0(%arg0, {{.*}}%[[PAST]])

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.parameter @s5.P <{constant_value = "p", hierarchical_name = "top.P", name = "P", node_id = 5 : i64, semantic_type = !talos.string}> {
          talos.sv.expression.conversion <{node_id = 6 : i64, semantic_type = !talos.string}> attributes {is_implicit = true} {
            talos.sv.expression.string_literal <{constant_value = "p", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "8'd112"} {}
          }
          talos.sv.source.unsupported_default <{node_id = 8 : i64, reason = "original parameter default requires an unimplemented source form", syntax = " \22p\22"}> {}
        }
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 9 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        talos.sv.symbol.variable @s7.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 10 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.subroutine @s8.check <{hierarchical_name = "top.check", name = "check", node_id = 11 : i64, return_variable_path = "top.check.check", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.check::@s11.check, semantic_type = !talos.subroutine<(!talos.string, !logic) -> !talos.integral<1, false, false, 0 : 0, bit>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 12 : i64}> {
            talos.sv.expression.conversion <{node_id = 13 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_implicit = true} {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.check.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.check::@s10.p, semantic_type = !logic}> {}
            }
          }
          talos.sv.symbol.formal_argument @s9.t <{direction = 0 : i32, hierarchical_name = "top.check.t", name = "t", node_id = 15 : i64, semantic_type = !talos.string}> {}
          talos.sv.symbol.formal_argument @s10.p <{direction = 0 : i32, hierarchical_name = "top.check.p", name = "p", node_id = 16 : i64, semantic_type = !logic}> {}
          talos.sv.symbol.variable @s11.check <{hierarchical_name = "top.check.check", is_compiler_generated, name = "check", node_id = 17 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 18 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 19 : i64}> {
            talos.sv.assertion.clocking <{node_id = 20 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 21 : i64}> {
                talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 23 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "check", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 24 : i64, referenced_path = "top.check", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.check, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.concatenation <{node_id = 25 : i64, semantic_type = !talos.string}> {
                    talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.P", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.P, semantic_type = !talos.string}> {}
                    talos.sv.expression.conversion <{node_id = 27 : i64, semantic_type = !talos.string}> attributes {is_implicit = false} {
                      talos.sv.expression.string_literal <{constant_value = "a", node_id = 28 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "8'd97"} {}
                    }
                  }
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 29 : i64, semantic_type = !logic, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                    talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.v, semantic_type = !logic}> {}
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 31 : i64}> {}
          }
        }
      }
    }
  }
}
