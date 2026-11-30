// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s \
// RUN:   --implicit-check-not=talos.sv.statement.wait_order

module {
  talos.sv.symbol.definition @s0.wait_order_default_failure <{definition_kind = 0 : i32, hierarchical_name = "wait_order_default_failure", name = "wait_order_default_failure", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.wait_order_default_failure <{hierarchical_name = "wait_order_default_failure", is_uninstantiated = false, name = "wait_order_default_failure", node_id = 3 : i64, referenced_path = "wait_order_default_failure", referenced_symbol = @s0.wait_order_default_failure}> {
      talos.sv.symbol.instance_body @s4.wait_order_default_failure <{hierarchical_name = "wait_order_default_failure", name = "wait_order_default_failure", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.first <{hierarchical_name = "wait_order_default_failure.first", lifetime = 1 : i32, name = "first", node_id = 5 : i64, semantic_type = !talos.event}> {
        }
        talos.sv.symbol.variable @s6.second <{hierarchical_name = "wait_order_default_failure.second", lifetime = 1 : i32, name = "second", node_id = 6 : i64, semantic_type = !talos.event}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "wait_order_default_failure", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait_order <{event_count = 2 : i64, has_success_action = true, node_id = 8 : i64}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "wait_order_default_failure.first", referenced_symbol = @s1.$root::@s3.wait_order_default_failure::@s4.wait_order_default_failure::@s5.first, semantic_type = !talos.event}> {
            }
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "wait_order_default_failure.second", referenced_symbol = @s1.$root::@s3.wait_order_default_failure::@s4.wait_order_default_failure::@s6.second, semantic_type = !talos.event}> {
            }
            talos.sv.statement.empty <{node_id = 11 : i64}> {
            }
          }
        }
      }
    }
  }
}

// IEEE 1800-2017 15.5.4: the event inventory is one scheduler wait. The
// resumed result selects the action block, and omission of an else statement
// makes only the failure edge record a run-time error.
// CHECK: simulation.suspend.event_order %{{.*}}, %{{.*}} events 2 to
// CHECK: %[[FAILED:.*]] = simulation.wait_order.failed
// CHECK: cf.cond_br %[[FAILED]], ^[[FAIL:bb[0-9]+]], ^[[DONE:bb[0-9]+]]
// CHECK: ^[[FAIL]]:
// CHECK: simulation.error
// CHECK: cf.br ^[[DONE]]
