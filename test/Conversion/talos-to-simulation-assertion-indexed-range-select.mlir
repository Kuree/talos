// RUN: %split-file %s %t
// RUN: talos-opt %t/up.mlir --talos-sim-prepare -o %t.up.prepared
// RUN: talos-opt %t.up.prepared --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit),talos-sim-merge-unit-outlines))' | FileCheck %s
// RUN: talos-opt %t/down.mlir --talos-sim-prepare -o %t.down.prepared
// RUN: talos-opt %t.down.prepared --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit),talos-sim-merge-unit-outlines))' | FileCheck %s
// Both indexed-up and indexed-down assertion slices sample the whole base
// and index before extracting a value, never a dynamically addressed reference.

// CHECK: simulation.assert.sampled_read
// CHECK: %[[DATA:.*]] = simulation.assert.sampled_read {{.*}} : {{.*}} -> !simulation.packed_array<7 : 0 x !simulation.logic<1>>
// CHECK-NOT: simulation.ref.dyn_extract
// CHECK: simulation.packed.flatten %[[DATA]]
// CHECK: simulation.logic.dyn_extract

//--- up.mlir
!logic1 = !talos.integral<1, false, true, 0 : 0, logic>
!data = !talos.ranged_packed_array<7 : 0 x !logic1>
!index = !talos.ranged_packed_array<2 : 0 x !logic1>

module {
  talos.sv.symbol.definition @top_def <{definition_kind = 0 : i32,
      hierarchical_name = "top", name = "top", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top",
        is_uninstantiated = false, name = "top", node_id = 2 : i64,
        referenced_path = "top", referenced_symbol = @top_def
    }> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @clk <{hierarchical_name = "top.clk",
            lifetime = 1 : i32, name = "clk", node_id = 4 : i64,
            semantic_type = !logic1}> {}
        talos.sv.symbol.variable @data <{hierarchical_name = "top.data",
            lifetime = 1 : i32, name = "data", node_id = 5 : i64,
            semantic_type = !data}> {}
        talos.sv.symbol.variable @index <{hierarchical_name = "top.index",
            lifetime = 1 : i32, name = "index", node_id = 6 : i64,
            semantic_type = !index}> {}
        talos.sv.symbol.procedural_block @assertion <{
          hierarchical_name = "top", node_id = 7 : i64,
          procedure_kind = 2 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.concurrent_assertion <{
              assertion_kind = 0 : i32, has_default_disable = false,
              has_fail_action = false, has_pass_action = true,
              node_id = 8 : i64}> {
            talos.sv.assertion.clocking <{node_id = 9 : i64}> {
              talos.sv.timing.signal_event <{
                  edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{
                  node_id = 11 : i64,
                  referenced_path = "top.clk",
                  referenced_symbol = @root::@top::@body::@clk,
                  semantic_type = !logic1
                }> attributes {
                  is_signed = false
                } {}
              }
              talos.sv.assertion.simple <{has_repetition = false,
                  is_null = false, node_id = 12 : i64,
                  repetition_is_unbounded = false}> {
                talos.sv.expression.range_select <{
                  node_id = 13 : i64,
                  selection_kind = 1 : i32,
                  semantic_type = !talos.ranged_packed_array<3 : 0 x !logic1>
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 14 : i64,
                    referenced_path = "top.data",
                    referenced_symbol = @root::@top::@body::@data,
                    semantic_type = !data
                  }> attributes {
                    is_signed = false
                  } {}
                  talos.sv.expression.named_value <{
                    node_id = 15 : i64,
                    referenced_path = "top.index",
                    referenced_symbol = @root::@top::@body::@index,
                    semantic_type = !index
                  }> attributes {
                    is_signed = false
                  } {}
                  talos.sv.expression.integer_literal <{
                    constant_value = "4", node_id = 17 : i64,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {}
                }
              }
            }
            talos.sv.statement.empty <{node_id = 16 : i64}> {}
          }
        }
      }
    }
  }
}

//--- down.mlir
!logic1 = !talos.integral<1, false, true, 0 : 0, logic>
!data = !talos.ranged_packed_array<7 : 0 x !logic1>
!index = !talos.ranged_packed_array<2 : 0 x !logic1>

module {
  talos.sv.symbol.definition @top_def <{definition_kind = 0 : i32,
      hierarchical_name = "top", name = "top", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top",
        is_uninstantiated = false, name = "top", node_id = 2 : i64,
        referenced_path = "top", referenced_symbol = @top_def
    }> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @clk <{hierarchical_name = "top.clk",
            lifetime = 1 : i32, name = "clk", node_id = 4 : i64,
            semantic_type = !logic1}> {}
        talos.sv.symbol.variable @data <{hierarchical_name = "top.data",
            lifetime = 1 : i32, name = "data", node_id = 5 : i64,
            semantic_type = !data}> {}
        talos.sv.symbol.variable @index <{hierarchical_name = "top.index",
            lifetime = 1 : i32, name = "index", node_id = 6 : i64,
            semantic_type = !index}> {}
        talos.sv.symbol.procedural_block @assertion <{
          hierarchical_name = "top", node_id = 7 : i64,
          procedure_kind = 2 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.concurrent_assertion <{
              assertion_kind = 0 : i32, has_default_disable = false,
              has_fail_action = false, has_pass_action = true,
              node_id = 8 : i64}> {
            talos.sv.assertion.clocking <{node_id = 9 : i64}> {
              talos.sv.timing.signal_event <{
                  edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{
                  node_id = 11 : i64,
                  referenced_path = "top.clk",
                  referenced_symbol = @root::@top::@body::@clk,
                  semantic_type = !logic1
                }> attributes {
                  is_signed = false
                } {}
              }
              talos.sv.assertion.simple <{has_repetition = false,
                  is_null = false, node_id = 12 : i64,
                  repetition_is_unbounded = false}> {
                talos.sv.expression.range_select <{
                  node_id = 13 : i64,
                  selection_kind = 2 : i32,
                  semantic_type = !talos.ranged_packed_array<3 : 0 x !logic1>
                }> attributes {
                  is_signed = false
                } {
                  talos.sv.expression.named_value <{
                    node_id = 14 : i64,
                    referenced_path = "top.data",
                    referenced_symbol = @root::@top::@body::@data,
                    semantic_type = !data
                  }> attributes {
                    is_signed = false
                  } {}
                  talos.sv.expression.named_value <{
                    node_id = 15 : i64,
                    referenced_path = "top.index",
                    referenced_symbol = @root::@top::@body::@index,
                    semantic_type = !index
                  }> attributes {
                    is_signed = false
                  } {}
                  talos.sv.expression.integer_literal <{
                    constant_value = "4", node_id = 17 : i64,
                    semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                  }> attributes {
                    is_signed = true
                  } {}
                }
              }
            }
            talos.sv.statement.empty <{node_id = 16 : i64}> {}
          }
        }
      }
    }
  }
}
