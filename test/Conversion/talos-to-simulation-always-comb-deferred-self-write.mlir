// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1: a block does not wait for what it writes. For a
// blocking assignment nothing is needed, as the block writes before it waits.
// A <= takes effect later: b, which only this block writes, is not part of the
// wait, at each optimization level and also if an application may write it.

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!vec2 = !talos.ranged_packed_array<1 : 0 x !bit>
!int = !talos.integral<32, true, false, 31 : 0, int>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !vec2}> {}
        talos.sv.symbol.variable @s6.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 6 : i64, semantic_type = !vec2}> {}
        talos.sv.symbol.variable @s7.sel <{hierarchical_name = "top.sel", lifetime = 1 : i32, name = "sel", node_id = 7 : i64, semantic_type = !int}> {}
        // Blocking dynamic write: a[sel] = a[0]
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !bit}> {
              talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !vec2}> {}
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.sel", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.sel, semantic_type = !int}> {}
              }
              talos.sv.expression.element_select <{node_id = 14 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !vec2}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 16 : i64, semantic_type = !int}> {}
              }
            }
          }
        }
        // Deferred (NBA) dynamic write: b[sel] <= b[0]
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 22 : i64, semantic_type = !bit}> {
              talos.sv.expression.element_select <{node_id = 23 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.b, semantic_type = !vec2}> {}
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.sel", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.sel, semantic_type = !int}> {}
              }
              talos.sv.expression.element_select <{node_id = 26 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.b, semantic_type = !vec2}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 28 : i64, semantic_type = !int}> {}
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NOT: schedule.own_updates_ignored_wait
// CHECK: simulation.ref.store
// CHECK: simulation.suspend.any
// CHECK-NOT: schedule.own_updates_ignored_wait
// CHECK-SAME: schedule.procedural_event_wait

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.nba.enqueue
// CHECK: simulation.suspend.change %{{.*}} {schedule.procedural_event_wait{{.*}}} : !simulation.ref<i32>
