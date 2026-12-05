// RUN: timeout 60 talos-opt %s --talos-sim-prepare | FileCheck %s --implicit-check-not='simulation.vpi_object.anchor {{.*}} type 656'

// expect (@(posedge clk) disable iff (cancel) ready) begin end else ;
// LRM 37.73, lines 70554–70560, gives the spec and each action its own edge.
// LRM 37.52, lines 69682–69689, gives the spec its clock and property body.
!bit = !talos.integral<1, false, false, 0 : 0, bit>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !bit}> {
        }
        talos.sv.symbol.variable @ready <{hierarchical_name = "top.ready", lifetime = 1 : i32, name = "ready", node_id = 6 : i64, semantic_type = !bit}> {
        }
        talos.sv.symbol.variable @cancel <{hierarchical_name = "top.cancel", lifetime = 1 : i32, name = "cancel", node_id = 17 : i64, semantic_type = !bit}> {
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 5 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, is_procedural = true, node_id = 8 : i64}> {
            talos.sv.assertion.clocking <{node_id = 9 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.clk", referenced_symbol = @root::@top::@body::@clk, semantic_type = !bit}> {
                }
              }
              talos.sv.assertion.disable_iff <{node_id = 18 : i64}> {
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.cancel", referenced_symbol = @root::@top::@body::@cancel, semantic_type = !bit}> {
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 12 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.ready", referenced_symbol = @root::@top::@body::@ready, semantic_type = !bit}> {
                  }
                }
              }
            }
            talos.sv.statement.block <{node_id = 14 : i64}> {
              talos.sv.statement.list <{node_id = 15 : i64}> {
              }
            }
            talos.sv.statement.empty <{node_id = 16 : i64}> {
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.storage.decl [[CLK:[0-9]+]] in [[SCOPE:[0-9]+]] {{.*}} hierarchy "top.clk"
// CHECK: simulation.storage.decl [[READY:[0-9]+]] in [[SCOPE]] {{.*}} hierarchy "top.ready"
// CHECK: simulation.storage.decl [[CANCEL:[0-9]+]] in [[SCOPE]] {{.*}} hierarchy "top.cancel"
// CHECK: simulation.statement.decl [[EXPECT:[0-9]+]] in [[UNIT:[0-9]+]] scope [[SCOPE]] type 674
// CHECK: simulation.statement.decl [[PASS:[0-9]+]] in [[UNIT]] scope [[SCOPE]] type 4 parent [[EXPECT]]
// CHECK: simulation.vpi_statement_relation.decl statement [[EXPECT]] type 674 selector 104 ordinal 0 modes 1 to [[PASS]]
// CHECK: simulation.statement.decl [[FAIL:[0-9]+]] in [[UNIT]] scope [[SCOPE]] type 38 parent [[EXPECT]]
// CHECK: simulation.vpi_statement_relation.decl statement [[EXPECT]] type 674 selector 73 ordinal 0 modes 1 to [[FAIL]]
// CHECK: simulation.vpi_object.anchor [[SPEC:@[^ ]+]] id {{[0-9]+}} type 656 in [[SCOPE]]
// CHECK-SAME: simulation.vpi_statement_owner = [[EXPECT]] : i64
// CHECK: simulation.vpi_expression.decl [[CLOCK:@[^ ]+]] id {{[0-9]+}} type 39 in [[SCOPE]] owned_by <kind = symbol, symbol = [[SPEC]]> selector 690 handle ordinal 0
// CHECK-SAME: op_type = 39 : i32
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = [[CLOCK]]> selector 97 iterate ordinal 0 to <kind = storage, id = [[CLK]] : i64>
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = [[SPEC]]> selector 690 handle ordinal 0 to <kind = symbol, symbol = [[CLOCK]]>
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = [[SPEC]]> selector 689 handle ordinal 0 to <kind = storage, id = [[CANCEL]] : i64>
// CHECK: simulation.vpi_relation.decl <kind = symbol, symbol = [[SPEC]]> selector 657 handle ordinal 0 to <kind = storage, id = [[READY]] : i64>
