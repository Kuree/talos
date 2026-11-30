// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' | FileCheck %s --check-prefix=O3

module {
  talos.sv.symbol.definition @s0.initializer_delay <{definition_kind = 0 : i32, hierarchical_name = "initializer_delay", name = "initializer_delay", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.initializer_delay <{hierarchical_name = "initializer_delay", is_uninstantiated = false, name = "initializer_delay", node_id = 3 : i64, referenced_path = "initializer_delay", referenced_symbol = @s0.initializer_delay}> {
      talos.sv.symbol.instance_body @s4.initializer_delay <{hierarchical_name = "initializer_delay", name = "initializer_delay", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s5.value <{delay_fs = array<i64: 2000000, 5000000>, hierarchical_name = "initializer_delay.value", is_implicit = false, name = "value", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          talos.sv.expression.conversion <{node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
            }
          }
          talos.sv.timing.delay3 <{delay_count = 2 : i64, node_id = 8 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "2", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
            talos.sv.expression.integer_literal <{constant_value = "5", node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
        }
        talos.sv.symbol.variable @s6.observed <{hierarchical_name = "initializer_delay.observed", lifetime = 1 : i32, name = "observed", node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "initializer_delay.value", referenced_symbol = @s1.$root::@s3.initializer_delay::@s4.initializer_delay::@s5.value, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
        }
      }
    }
  }
}

// A declaration with an initializer is a continuous assignment, so its delay
// belongs to that assignment rather than to the net (IEEE 1800-2017 10.3.3).
// CHECK: simulation.net.decl
// CHECK-NOT: propagation_delays
// CHECK: simulation.code_unit.decl {{[0-9]+}} in 1 continuous hierarchy "initializer_delay.value.$net_initializer"
// CHECK-LABEL: simulation.func private @unit_0
// CHECK-SAME: simulation.propagation_delays = array<i64: 2, 5>
// CHECK-DAG: %[[RISE:.*]] = simulation.time.constant 2
// CHECK-DAG: %[[FALL:.*]] = simulation.time.constant 5
// CHECK: simulation.driver.drive_inertial {{.*}} after[%[[RISE]], %[[FALL]], %[[RISE]]] site {{[0-9]+}} : 0 vector = false
// CHECK-NOT: talos.sv.timing
// The net is still Z while static initialization runs; the delayed literal
// driver must not participate in the time-zero constant-net fold.
// CHECK-LABEL: simulation.func private @unit_1
// CHECK: simulation.net.read

// O3-LABEL: simulation.func private @unit_0
// O3-COUNT-1: simulation.driver.drive_inertial
// O3-NOT: simulation.driver.drive %
