// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' | FileCheck %s --check-prefix=O3

module {
  talos.sv.symbol.definition @s0.unsupported_delay <{definition_kind = 0 : i32, hierarchical_name = "unsupported_delay", name = "unsupported_delay", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.unsupported_delay <{hierarchical_name = "unsupported_delay", is_uninstantiated = false, name = "unsupported_delay", node_id = 3 : i64, referenced_path = "unsupported_delay", referenced_symbol = @s0.unsupported_delay}> {
      talos.sv.symbol.instance_body @s4.unsupported_delay <{hierarchical_name = "unsupported_delay", name = "unsupported_delay", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s5.value <{delay_fs = array<i64: 1000000>, hierarchical_name = "unsupported_delay.value", is_implicit = false, name = "value", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          talos.sv.timing.delay <{node_id = 8 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
        }
        talos.sv.symbol.continuous_assign @s6 <{hierarchical_name = "unsupported_delay", node_id = 10 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "unsupported_delay.value", referenced_symbol = @s1.$root::@s3.unsupported_delay::@s4.unsupported_delay::@s5.value, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.conversion <{node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
              }
            }
          }
        }
      }
    }
  }
}

// IEEE 1800-2017 10.3.3: a delay on an uninitialized net declaration delays
// the resolved net update, rather than the individual continuous driver.
// CHECK: simulation.net.decl [[NET:[0-9]+]] in {{[0-9]+}} : !simulation.logic<1> design
// CHECK-SAME: propagation_delays = array<i64: 1, 1, 1>
// CHECK: simulation.driver.decl [[DRIVER:[0-9]+]] in {{[0-9]+}} drives [[NET]]
// CHECK-LABEL: simulation.func private @unit_0
// CHECK-SAME: simulation.delayed_net
// CHECK: simulation.driver.drive_delayed_net
// CHECK-NOT: simulation.driver.drive %

// The scheduler side effect prevents compute fusion from replacing the
// delayed publication with an immediate drive at optimization level 3.
// O3: simulation.net.decl
// O3-SAME: propagation_delays = array<i64: 1, 1, 1>
// O3-LABEL: simulation.func private @unit_0
// O3: simulation.driver.drive_delayed_net
// O3-NOT: simulation.driver.drive %
