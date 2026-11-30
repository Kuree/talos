// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.queue_assignment_pattern <{
    definition_kind = 0 : i32,
    hierarchical_name = "queue_assignment_pattern",
    name = "queue_assignment_pattern", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {}
    talos.sv.symbol.instance @s3.queue_assignment_pattern <{
      hierarchical_name = "queue_assignment_pattern",
      is_uninstantiated = false, name = "queue_assignment_pattern",
      node_id = 3 : i64, referenced_path = "queue_assignment_pattern",
      referenced_symbol = @s0.queue_assignment_pattern
    }> {
      talos.sv.symbol.instance_body @s4.queue_assignment_pattern <{
        hierarchical_name = "queue_assignment_pattern",
        name = "queue_assignment_pattern", node_id = 4 : i64
      }> {
        talos.sv.symbol.variable @s5.values <{
          hierarchical_name = "queue_assignment_pattern.values",
          lifetime = 1 : i32, name = "values", node_id = 5 : i64,
          semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
        }> {
          talos.sv.expression.simple_assignment_pattern <{
            node_id = 6 : i64,
            semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
          }> {
            talos.sv.expression.integer_literal <{
              constant_value = "11", node_id = 7 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>
            }> attributes {
              is_signed = true
            } {}
            talos.sv.expression.integer_literal <{
              constant_value = "22", node_id = 8 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>
            }> attributes {
              is_signed = true
            } {}
          }
        }
        talos.sv.symbol.variable @s9.empty <{
          hierarchical_name = "queue_assignment_pattern.empty",
          lifetime = 1 : i32, name = "empty", node_id = 9 : i64,
          semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
        }> {
          talos.sv.expression.simple_assignment_pattern <{
            node_id = 10 : i64,
            semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
          }> {}
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK-DAG: %[[INDEX_ONE:.*]] = arith.constant 1 : i64
// CHECK-DAG: %[[TWENTY_TWO:.*]] = arith.constant 22 : i32
// CHECK-DAG: %[[ELEVEN:.*]] = arith.constant 11 : i32
// CHECK-DAG: %[[ZERO:.*]] = arith.constant 0 : i64
// CHECK: %[[VALUES:.*]] = simulation.container.create %[[ZERO]]
// CHECK-SAME: bound = -1
// CHECK-SAME: container_kind = #simulation.container_kind<queue>
// CHECK: simulation.container.write %[[VALUES]], %[[ZERO]], %[[ELEVEN]]
// CHECK: simulation.container.write %[[VALUES]], %[[INDEX_ONE]], %[[TWENTY_TWO]]
// CHECK: simulation.ref.store %[[VALUES]]

// CHECK-LABEL: simulation.func private @unit_1
// CHECK: %[[EMPTY_ZERO:.*]] = arith.constant 0 : i64
// CHECK: %[[EMPTY:.*]] = simulation.container.create %[[EMPTY_ZERO]]
// CHECK-SAME: container_kind = #simulation.container_kind<queue>
// CHECK-NOT: simulation.container.write
// CHECK: simulation.ref.store %[[EMPTY]]
