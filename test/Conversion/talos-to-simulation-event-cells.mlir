// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' '--encode-talos-sim-to-bytecode=vpi=off' | FileCheck %s --check-prefix=BYTECODE

// IEEE 1800-2017 6.17 and 15.5.5: named events are assignable handles.
// Explicit initialization aliases another synchronization object or stores
// null, while an uninitialized mutable event receives one fresh object.
// A wait captures the handle before suspension, so later cell assignment does
// not migrate that already-suspended wait to the replacement object.

// CHECK: simulation.storage.decl 0 in 1 : !simulation.event design hierarchy "event_cell.mutable"
// CHECK: simulation.storage.decl 1 in 1 : !simulation.event design hierarchy "event_cell.alias"
// CHECK-SAME: simulation.event_explicit_initializer
// CHECK: simulation.storage.decl 2 in 1 : !simulation.event design hierarchy "event_cell.empty"
// CHECK-SAME: simulation.event_explicit_initializer
// CHECK-LABEL: simulation.func @__talos_root
// CHECK: %[[MUTABLE:.*]] = simulation.context.storage %{{.*}}[0]
// CHECK: %[[FRESH:.*]] = simulation.event.create
// CHECK: simulation.ref.store %[[FRESH]] to %[[MUTABLE]]
// CHECK: %[[SOURCE:.*]] = simulation.context.event %{{.*}}[0]
// CHECK: simulation.call @unit_0(%{{.*}}, %[[SOURCE]])
// CHECK: simulation.call @unit_1

// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[ALIAS:.*]] = simulation.context.storage %{{.*}}[1]
// CHECK: simulation.ref.store %arg1 to %[[ALIAS]]

// CHECK-LABEL: simulation.func private @unit_1
// CHECK: %[[NULL:.*]] = simulation.event.null
// CHECK: %[[EMPTY:.*]] = simulation.context.storage %{{.*}}[2]
// CHECK: simulation.ref.store %[[NULL]] to %[[EMPTY]]

// CHECK-LABEL: simulation.func private @unit_2
// CHECK: %[[WAITED:.*]] = simulation.ref.load %arg1
// CHECK-NEXT: simulation.suspend.event %[[WAITED]]

// CHECK-LABEL: simulation.func private @unit_3
// CHECK: %[[ASSIGNNULL:.*]] = simulation.event.null
// CHECK: simulation.ref.store %arg3 to %arg1
// CHECK: simulation.ref.store %[[ASSIGNNULL]] to %arg2
// CHECK: simulation.ref.store %arg3 to %arg2
// CHECK: %[[TRIGGER:.*]] = simulation.ref.load %arg2
// CHECK-NEXT: simulation.event.trigger %[[TRIGGER]]
// CHECK-NOT: talos.sv.

// NATIVE: llvm.func @talos_rt_v1_scheduler_event_create
// NATIVE: llvm.func @talos_rt_v1_scheduler_event(
// BYTECODE: runtime.bytecode_image = array<i8: 79, 66, 66, 67, 68, 83, 49, 0

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.event_cell <{definition_kind = 0 : i32, hierarchical_name = "event_cell", name = "event_cell", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.event_cell <{hierarchical_name = "event_cell", is_uninstantiated = false, name = "event_cell", node_id = 3 : i64, referenced_path = "event_cell", referenced_symbol = @s0.event_cell}> {
      talos.sv.symbol.instance_body @s4.event_cell <{hierarchical_name = "event_cell", name = "event_cell", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.source <{hierarchical_name = "event_cell.source", lifetime = 1 : i32, name = "source", node_id = 5 : i64, semantic_type = !talos.event}> {
        }
        talos.sv.symbol.variable @s6.mutable <{hierarchical_name = "event_cell.mutable", lifetime = 1 : i32, name = "mutable", node_id = 6 : i64, semantic_type = !talos.event}> {
        }
        talos.sv.symbol.variable @s7.alias <{hierarchical_name = "event_cell.alias", lifetime = 1 : i32, name = "alias", node_id = 7 : i64, semantic_type = !talos.event}> {
          talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "event_cell.source", referenced_symbol = @s1.$root::@s3.event_cell::@s4.event_cell::@s5.source, semantic_type = !talos.event}> {
          }
        }
        talos.sv.symbol.variable @s8.empty <{hierarchical_name = "event_cell.empty", lifetime = 1 : i32, name = "empty", node_id = 9 : i64, semantic_type = !talos.event}> {
          talos.sv.expression.conversion <{node_id = 10 : i64, semantic_type = !talos.event}> {
            talos.sv.expression.null_literal <{node_id = 11 : i64, semantic_type = !talos.null}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "event_cell", node_id = 12 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 13 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 14 : i64}> {
              talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "event_cell.alias", referenced_symbol = @s1.$root::@s3.event_cell::@s4.event_cell::@s7.alias, semantic_type = !talos.event}> {
              }
            }
            talos.sv.statement.empty <{node_id = 16 : i64}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "event_cell", node_id = 17 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 18 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !talos.event}> {
                talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "event_cell.mutable", referenced_symbol = @s1.$root::@s3.event_cell::@s4.event_cell::@s6.mutable, semantic_type = !talos.event}> {
                }
                talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "event_cell.source", referenced_symbol = @s1.$root::@s3.event_cell::@s4.event_cell::@s5.source, semantic_type = !talos.event}> {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !talos.event}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "event_cell.alias", referenced_symbol = @s1.$root::@s3.event_cell::@s4.event_cell::@s7.alias, semantic_type = !talos.event}> {
                }
                talos.sv.expression.conversion <{node_id = 26 : i64, semantic_type = !talos.event}> {
                  talos.sv.expression.null_literal <{node_id = 27 : i64, semantic_type = !talos.null}> {
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 28 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !talos.event}> {
                talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "event_cell.alias", referenced_symbol = @s1.$root::@s3.event_cell::@s4.event_cell::@s7.alias, semantic_type = !talos.event}> {
                }
                talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "event_cell.source", referenced_symbol = @s1.$root::@s3.event_cell::@s4.event_cell::@s5.source, semantic_type = !talos.event}> {
                }
              }
            }
            talos.sv.statement.event_trigger <{node_id = 32 : i64}> {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "event_cell.alias", referenced_symbol = @s1.$root::@s3.event_cell::@s4.event_cell::@s7.alias, semantic_type = !talos.event}> {
              }
            }
          }
        }
      }
    }
  }
}
