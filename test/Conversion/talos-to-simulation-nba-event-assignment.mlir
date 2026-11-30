// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.nba_event_assignment <{definition_kind = 2 : i32, hierarchical_name = "nba_event_assignment", name = "nba_event_assignment", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.nba_event_assignment <{hierarchical_name = "nba_event_assignment", is_uninstantiated = false, name = "nba_event_assignment", node_id = 3 : i64, referenced_path = "nba_event_assignment", referenced_symbol = @s0.nba_event_assignment}> {
      talos.sv.symbol.instance_body @s4.nba_event_assignment <{hierarchical_name = "nba_event_assignment", name = "nba_event_assignment", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "nba_event_assignment.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.lhs <{hierarchical_name = "nba_event_assignment.lhs", lifetime = 1 : i32, name = "lhs", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s7.rhs <{hierarchical_name = "nba_event_assignment.rhs", lifetime = 1 : i32, name = "rhs", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s9.gate <{hierarchical_name = "nba_event_assignment.gate", lifetime = 1 : i32, name = "gate", node_id = 17 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s18.index <{hierarchical_name = "nba_event_assignment.index", lifetime = 1 : i32, name = "index", node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "nba_event_assignment", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, has_timing_control = true, node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 11 : i64}> {
                talos.sv.expression.binary_op <{node_id = 12 : i64, operator_kind = 5 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "nba_event_assignment.clk", referenced_symbol = @s1.$root::@s3.nba_event_assignment::@s4.nba_event_assignment::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "nba_event_assignment.gate", referenced_symbol = @s1.$root::@s3.nba_event_assignment::@s4.nba_event_assignment::@s9.gate, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
              }
              talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "nba_event_assignment.lhs", referenced_symbol = @s1.$root::@s3.nba_event_assignment::@s4.nba_event_assignment::@s6.lhs, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                }
                talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "nba_event_assignment.index", referenced_symbol = @s1.$root::@s3.nba_event_assignment::@s4.nba_event_assignment::@s18.index, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                }
              }
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "nba_event_assignment.rhs", referenced_symbol = @s1.$root::@s3.nba_event_assignment::@s4.nba_event_assignment::@s7.rhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
            }
          }
        }
      }
    }
  }
}

// The parent evaluates and captures both operands, launches a detached waiter,
// and returns without suspending. The child waits and only then stages the NBA.
// CHECK: simulation.code_unit.decl {{[0-9]+}} in 1 fork hierarchy "nba_event_assignment.$code_unit_8.$nba_event.10" debug "deferred NBA event" <{internal}>
// CHECK-LABEL: simulation.func private @{{.*nba_event.*}}(
// CHECK-SAME: domain = 1 : i32
// CHECK-SAME: home_region = 10 : i32
// CHECK-SAME: schedule.detached_controls
// CHECK-SAME: schedule.prime_on_spawn
// CHECK: %[[PRIMARY:.*]] = simulation.observer.bind
// CHECK-SAME: captures 2
// CHECK: simulation.suspend.observe %[[PRIMARY]]
// CHECK-SAME: edges [1]
// CHECK-SAME: ^[[COMMIT:[a-zA-Z0-9_]+]]
// CHECK: ^[[COMMIT]](
// CHECK: cf.br ^[[FINAL:[a-zA-Z0-9_]+]]
// CHECK: ^[[FINAL]]:
// CHECK: simulation.nba.enqueue %{{.*}} to %{{.*}}
// CHECK: simulation.return
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[RHS:.*]] = simulation.ref.load
// CHECK: %[[INDEX:.*]] = simulation.ref.load
// CHECK: %[[WIDE_INDEX:.*]] = arith.extsi %[[INDEX]]
// CHECK: %[[DESTINATION:.*]] = simulation.ref.array_element %{{.*}}[%[[WIDE_INDEX]]]
// CHECK-NEXT: %{{.*}} = simulation.spawn @{{.*nba_event.*}}(%{{.*}}, %[[DESTINATION]], %[[RHS]], %{{.*}})
// CHECK-NEXT: simulation.return
// CHECK-NOT: talos.sv.
