// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 --split-input-file --verify-diagnostics | FileCheck %s

// A static function whose return variable only the function itself reads does
// not publish state that other processes observe, so a net delay can call it
// (IEEE 1800-2023 13.4.1, 13.4.2, 28.16).

// CHECK: simulation.net.attach_delay_evaluator

!word = !talos.integral<32, true, false, 31 : 0, int>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!zero = !talos.integral<1, false, false, 0 : 0, bit>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.n <{hierarchical_name = "top.n", lifetime = 1 : i32, name = "n", node_id = 5 : i64, semantic_type = !word}> {}
        talos.sv.symbol.variable @s6.src <{hierarchical_name = "top.src", lifetime = 1 : i32, name = "src", node_id = 6 : i64, semantic_type = !zero}> {}
        talos.sv.symbol.net @s7.y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !logic}> attributes {simulation.runtime_propagation_unit_delay = false} {
          talos.sv.timing.delay3 <{delay_count = 1 : i64, node_id = 8 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "latency", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 9 : i64, referenced_path = "top.latency", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.latency, semantic_type = !word, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.n, semantic_type = !word}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.subroutine @s8.latency <{default_lifetime = 1 : i32, hierarchical_name = "top.latency", name = "latency", node_id = 11 : i64, return_variable_path = "top.latency.latency", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.latency::@s10.latency, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 12 : i64}> {
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 13 : i64}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.latency.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.latency::@s9.x, semantic_type = !word}> attributes {is_signed = true} {}
              talos.sv.statement.return <{node_id = 15 : i64}> {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.latency.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.latency::@s9.x, semantic_type = !word}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.return <{node_id = 17 : i64}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.latency.latency", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.latency::@s10.latency, semantic_type = !word}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s9.x <{direction = 0 : i32, hierarchical_name = "top.latency.x", lifetime = 1 : i32, name = "x", node_id = 19 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @s10.latency <{hierarchical_name = "top.latency.latency", is_compiler_generated, lifetime = 1 : i32, name = "latency", node_id = 20 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.continuous_assign @s11 <{hierarchical_name = "top", node_id = 21 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !logic}> {}
            talos.sv.expression.conversion <{node_id = 24 : i64, semantic_type = !logic}> attributes {is_implicit = true} {
              talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.src", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.src, semantic_type = !zero}> {}
            }
          }
        }
      }
    }
  }
}

// -----

// A function that changes another variable is still refused in a net delay,
// naming the function.

!word = !talos.integral<32, true, false, 31 : 0, int>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!zero = !talos.integral<1, false, false, 0 : 0, bit>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !word}> {}
        talos.sv.symbol.variable @s6.src <{hierarchical_name = "top.src", lifetime = 1 : i32, name = "src", node_id = 6 : i64, semantic_type = !zero}> {}
        talos.sv.symbol.net @s7.y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !logic}> attributes {simulation.runtime_propagation_unit_delay = false} {
          // expected-error@+1 {{function 'f' can't be called in the delay of a net because it changes a variable}}
          talos.sv.timing.delay3 <{delay_count = 1 : i64, node_id = 8 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 9 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.f, semantic_type = !word, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !word}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.subroutine @s8.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 11 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.f::@s10.f, semantic_type = !talos.subroutine<(!word) -> !word, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 12 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !word}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !word}> attributes {is_signed = true} {}
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.f.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.f::@s9.x, semantic_type = !word}> attributes {is_signed = true} {}
              }
            }
            talos.sv.statement.return <{node_id = 17 : i64}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.f.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.f::@s9.x, semantic_type = !word}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s9.x <{direction = 0 : i32, hierarchical_name = "top.f.x", lifetime = 1 : i32, name = "x", node_id = 19 : i64, semantic_type = !word}> {}
          talos.sv.symbol.variable @s10.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 20 : i64, semantic_type = !word}> {}
        }
        talos.sv.symbol.continuous_assign @s11 <{hierarchical_name = "top", node_id = 21 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !logic}> {}
            talos.sv.expression.conversion <{node_id = 24 : i64, semantic_type = !logic}> attributes {is_implicit = true} {
              talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.src", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.src, semantic_type = !zero}> {}
            }
          }
        }
      }
    }
  }
}
