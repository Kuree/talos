// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --implicit-check-not=simulation.observer.reads_begin --implicit-check-not=simulation.managed.watch

// An element of a fixed array of integers changes only through the array's
// storage (4.9.2). Arm the first wait before the assignment returns.
// CHECK-LABEL: simulation.func private @top.$override.
// CHECK-SAME: schedule.detached_controls
// CHECK-SAME: schedule.prime_on_spawn
// CHECK: simulation.ref.subelement %arg2{{\[\[}}1]]
// CHECK: simulation.suspend.change %{{[0-9]+}} to
// CHECK-SAME: !simulation.ref<i32>

!int = !talos.integral<32, true, false, 31 : 0, int>
!array = !talos.ranged_unpacked_array<0 : 1 x !int>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !array}> {
        }
        talos.sv.symbol.variable @d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 5 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @init <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.procedural_assign <{is_force = false, node_id = 7 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.d", referenced_symbol = @root::@top::@body::@d, semantic_type = !int}> {
              }
              talos.sv.expression.element_select <{node_id = 10 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !array}> {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !int}> {
                }
              }
            }
          }
        }
      }
    }
  }
}
