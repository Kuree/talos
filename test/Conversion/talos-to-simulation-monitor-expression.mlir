// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 21.2.3: a $monitor waits for a change of the variable that an
// argument reads. It displays only when the value of the argument differs.
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.value <{hierarchical_name = "top.value", lifetime = 1 : i32, name = "value", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$monitor", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 8 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
              talos.sv.expression.element_select <{node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, reg>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.value, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, reg>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.func private @[[CALLBACK:unit_0[.]fork[.0-9]+]]({{.*}}, %[[VARIABLE:[a-z0-9]+]]: !simulation.ref
// CHECK: %[[VALUE:.*]] = simulation.ref.load
// CHECK: %[[CHANGED:.*]] = simulation.monitor.changed
// CHECK: %[[SAME:.*]] = simulation.logic.compare case_eq %[[VALUE]], %[[LAST:[a-z0-9]+]]
// CHECK: %[[QUIET:.*]] = arith.andi %[[CHANGED]], %[[SAME]]
// CHECK: cf.cond_br %[[QUIET]]
// CHECK: simulation.display
// CHECK: %[[OBSERVER:.*]] = simulation.observer.bind @{{.*}} values(%[[VARIABLE]] :
// CHECK: simulation.suspend.observe %[[OBSERVER]],
// CHECK-NOT: simulation.suspend.any
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[PROCESS:.*]] = simulation.spawn @[[CALLBACK]]
// CHECK: simulation.monitor.register %[[PROCESS]]
