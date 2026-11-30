// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.empty_container_concat <{
    definition_kind = 0 : i32,
    hierarchical_name = "empty_container_concat",
    name = "empty_container_concat",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ",
    name = "$root",
    node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit",
      node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.empty_container_concat <{
      hierarchical_name = "empty_container_concat",
      is_uninstantiated = false,
      name = "empty_container_concat",
      node_id = 3 : i64,
      referenced_path = "empty_container_concat",
      referenced_symbol = @s0.empty_container_concat
    }> {
      talos.sv.symbol.instance_body @s4.empty_container_concat <{
        hierarchical_name = "empty_container_concat",
        name = "empty_container_concat",
        node_id = 4 : i64
      }> {
        talos.sv.symbol.variable @s5.array <{
          hierarchical_name = "empty_container_concat.array",
          lifetime = 1 : i32,
          name = "array",
          node_id = 5 : i64,
          semantic_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>
        }> {
          talos.sv.expression.concatenation <{
            node_id = 6 : i64,
            semantic_type = !talos.dynarray<!talos.integral<32, true, false, 31 : 0, int>>
          }> {
          }
        }
        talos.sv.symbol.variable @s7.queue <{
          hierarchical_name = "empty_container_concat.queue",
          lifetime = 1 : i32,
          name = "queue",
          node_id = 7 : i64,
          semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
        }> {
          talos.sv.expression.concatenation <{
            node_id = 8 : i64,
            semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
          }> {
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[ZERO:.*]] = arith.constant 0 : i64
// CHECK: %[[ARRAY:.*]] = simulation.container.create %[[ZERO]]
// CHECK-SAME: container_kind = #simulation.container_kind<dynamic_array>
// CHECK: simulation.ref.store %[[ARRAY]]

// CHECK-LABEL: simulation.func private @unit_1
// CHECK: %[[QUEUE_ZERO:.*]] = arith.constant 0 : i64
// CHECK: %[[QUEUE:.*]] = simulation.container.create %[[QUEUE_ZERO]]
// CHECK-SAME: container_kind = #simulation.container_kind<queue>
// CHECK: simulation.ref.store %[[QUEUE]]
