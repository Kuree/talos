// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=VPI
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.5: a repeat event control counts each OR'd event that
// occurs, including several at the same simulation time. The wait records
// every occurrence of each event, posedge on the least significant bit and a
// change on the whole value, and the resumption counts the events of each
// recorded cohort.
//
// module top;
//   bit a;
//   logic [1:0] b;
//   int r;
//   initial r = repeat (2) @(posedge a or b) 1;
// endmodule

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s7.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, has_timing_control = true, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.timing.repeated_event <{node_id = 11 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.timing.event_list <{event_count = 2 : i64, node_id = 13 : i64}> {
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 14 : i64}> {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 16 : i64}> {
                    talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.b, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}


// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[CTX:[a-z0-9]+]]: !simulation.context
// CHECK-SAME: %[[A:[a-z0-9]+]]: !simulation.ref<i1>
// CHECK-SAME: %[[B:[a-z0-9]+]]: !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>>
// CHECK: ^[[WAIT:bb[0-9]+]](%[[COUNT:.*]]: i64):
// CHECK-NEXT: simulation.suspend.clock_set %[[A]], %[[B]], %[[COUNT]] conditions 0 edges [1, 0] indices [-1, -1] site [[SITE:[0-9]+]] to ^[[DRAIN:bb[0-9]+]] <{repeat_event}>
// CHECK-NEXT: ^[[DRAIN]](%[[LEFT:.*]]: i64):
// CHECK-NEXT: %[[COHORT:.*]] = simulation.assert.clock_occurrence.consume %[[CTX]] site [[SITE]]
// CHECK: cf.cond_br %{{.+}}, ^[[TALLY:bb[0-9]+]](%[[LEFT]], %[[COHORT]] : i64, i64), ^[[WAIT]](%[[LEFT]] : i64)
// CHECK-NEXT: ^[[TALLY]](%[[HELD:.*]]: i64, %[[MASK:.*]]: i64):
// CHECK-NEXT: %[[OCCURRED:.*]] = math.ctpop %[[MASK]]
// CHECK-NEXT: %[[REMAINING:.*]] = arith.subi %[[HELD]], %[[OCCURRED]]
// CHECK: %[[MORE:.*]] = arith.cmpi sgt, %[[REMAINING]]
// CHECK: cf.cond_br %[[MORE]], ^[[DRAIN]](%[[REMAINING]] : i64)

// The assignment owns a repeat control, which owns its exact event control.
// No statement is invented for the repeat count or individual event operands.
// VPI: simulation.statement.decl [[ASSIGN:[0-9]+]] in [[UNIT:[0-9]+]] scope [[SCOPE:[0-9]+]] type 3
// VPI: simulation.vpi_thread_origin_binding [[UNIT]] origin [[ASSIGN]]
// VPI: simulation.statement.decl [[REPEAT:[0-9]+]] in [[UNIT]] scope [[SCOPE]] type 52 parent [[ASSIGN]]
// VPI: simulation.vpi_statement_relation.decl statement [[ASSIGN]] type 3 selector 52 ordinal 0 modes 1 to [[REPEAT]]
// VPI: simulation.statement.decl [[EVENT:[0-9]+]] in [[UNIT]] scope [[SCOPE]] type 13 parent [[REPEAT]]
// VPI: simulation.vpi_statement_relation.decl statement [[REPEAT]] type 52 selector 13 ordinal 0 modes 1 to [[EVENT]]
