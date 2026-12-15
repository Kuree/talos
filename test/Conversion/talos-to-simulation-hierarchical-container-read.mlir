// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 9.4.2 and 9.4.3: a whole read of a queue through
// a hierarchical name reads its elements, which change in place: the
// always_comb and the wait watch them, as they do for a name in the same
// module.
//
//   module sub; int hq[$]; endmodule
//   module top;
//     sub s(); int y, n;
//     always_comb y = s.hq.sum();
//     initial wait (s.hq.sum() == 20) n = 1;
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[Q0:arg[0-9]+]]: !simulation.ref<!simulation.queue<i32, 0>>
// CHECK: simulation.ref.store %{{.+}} {simulation.continuous_store}
// CHECK-NEXT: %[[LOAD0:[0-9]+]] = simulation.ref.load %[[Q0]]
// CHECK-NEXT: %[[WATCH0:[0-9]+]] = simulation.managed.watch container_size %[[LOAD0]]
// CHECK-NEXT: simulation.suspend.any %[[Q0]], %[[WATCH0]] edges [0, 0]

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[Q1:arg[0-9]+]]: !simulation.ref<!simulation.queue<i32, 0>>
// CHECK: simulation.observer.bind @{{.+}} values(%[[Q1]], %[[Q1]], %[[WATCH1:[0-9]+]] :
// CHECK: %[[LOAD1:[0-9]+]] = simulation.ref.load %[[Q1]]
// CHECK-NEXT: %[[WATCH1]] = simulation.managed.watch container_size %[[LOAD1]]

!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!queue = !talos.queue<!int, 0>

module {
  talos.sv.symbol.definition @s0.sub <{definition_kind = 0 : i32, hierarchical_name = "sub", name = "sub", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s6.s <{hierarchical_name = "top.s", is_uninstantiated = false, name = "s", node_id = 6 : i64, referenced_path = "sub", referenced_symbol = @s0.sub}> {
          talos.sv.symbol.instance_body @s7.sub <{hierarchical_name = "top.s", name = "sub", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.variable @s8.hq <{hierarchical_name = "top.s.hq", lifetime = 1 : i32, name = "hq", node_id = 8 : i64, semantic_type = !queue}> {
            }
          }
        }
        talos.sv.symbol.variable @s9.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 9 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.variable @s10.n <{hierarchical_name = "top.n", lifetime = 1 : i32, name = "n", node_id = 10 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 12 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 13 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.y", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.y, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 15 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.hierarchical_value <{node_id = 16 : i64, referenced_path = "top.s.hq", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.s::@s7.sub::@s8.hq, semantic_type = !queue}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 17 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 18 : i64}> {
            talos.sv.expression.binary_op <{node_id = 19 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sum", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 20 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.hierarchical_value <{node_id = 21 : i64, referenced_path = "top.s.hq", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.s::@s7.sub::@s8.hq, semantic_type = !queue}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "20", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.n", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s10.n, semantic_type = !int}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !int}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
      }
    }
  }
}

