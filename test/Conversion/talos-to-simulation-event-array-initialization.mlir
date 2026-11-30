// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 6.17: an event variable declared without an initial value is
// initialized to a new synchronization object. A scalar event owns an event
// descriptor, but the elements of an event array live in ordinary storage,
// whose slots would otherwise all start as the same null handle. The root
// initializer gives each element its own object before any process starts.

// CHECK-LABEL: simulation.func @__talos_root
// CHECK: %[[STORAGE:.*]] = simulation.context.storage %{{.*}}[0]
// CHECK: %[[FIRST:.*]] = simulation.ref.subelement %[[STORAGE]]{{\[\[0\]\]}}
// CHECK: %[[FIRSTEVENT:.*]] = simulation.event.create
// CHECK: simulation.ref.store %[[FIRSTEVENT]] to %[[FIRST]]
// CHECK: %[[SECOND:.*]] = simulation.ref.subelement %[[STORAGE]]{{\[\[1\]\]}}
// CHECK: %[[SECONDEVENT:.*]] = simulation.event.create
// CHECK: simulation.ref.store %[[SECONDEVENT]] to %[[SECOND]]
// CHECK: simulation.spawn

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @s0.t <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.t <{hierarchical_name = "t", is_uninstantiated = false, name = "t", node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t}> {
      talos.sv.symbol.instance_body @s4.t <{hierarchical_name = "t", name = "t", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.e <{hierarchical_name = "t.e", lifetime = 1 : i32, name = "e", node_id = 5 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "t", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.event_trigger <{node_id = 7 : i64}> {
            talos.sv.expression.element_select <{node_id = 8 : i64, semantic_type = !talos.event}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "t.e", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.e, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}
