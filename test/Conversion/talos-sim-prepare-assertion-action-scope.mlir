// RUN: talos-opt %s --split-input-file --talos-sim-prepare | FileCheck %s

// The unnamed action's block symbol has the same display path as its parent.
// Only the symbol referenced by the labelled statement denotes the assertion.
module {
  talos.sv.symbol.definition @mod <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @inst <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @mod}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.statement_block @label <{block_kind = 0 : i32, hierarchical_name = "top.ap", name = "ap", node_id = 4 : i64}> {
          talos.sv.symbol.statement_block @action <{block_kind = 0 : i32, hierarchical_name = "top.ap", node_id = 5 : i64}> {
            talos.sv.symbol.variable @local <{hierarchical_name = "top.ap.k", lifetime = 1 : i32, name = "k", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          }
        }
        talos.sv.symbol.procedural_block @proc <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 2 : i32}> {
          talos.sv.statement.block <{block_path = "top.ap", block_symbol = @root::@inst::@body::@label, node_id = 8 : i64}> attributes {simulation.vpi_assertion_label = true} {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 9 : i64}> {
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 10 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 11 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
              }
              talos.sv.statement.block <{block_symbol = @root::@inst::@body::@label::@action, node_id = 12 : i64}> {
                talos.sv.statement.empty <{node_id = 13 : i64}> {}
              }
            }
          }
        }
      }
    }
  }
}
// CHECK: simulation.vpi_object.anchor @[[MODULE:[^ ]+]] {{.*}}type 32
// CHECK: simulation.vpi_object.anchor @[[ASSERT:[^ ]+]] {{.*}}type 686 {{.*}} parent @[[MODULE]] {{.*}}hierarchy "top.ap"
// CHECK-NOT: simulation.vpi_object.anchor {{.*}}type 686
// CHECK: simulation.statement.decl [[LABEL:[0-9]+]] {{.*}}type 33 name "ap" <{is_scope}>
// CHECK: simulation.statement.decl [[ACTION:[0-9]+]] {{.*}}scope 1 type 4 parent [[LABEL]] <{is_scope}>
// CHECK: simulation.vpi_statement_relation.decl anchor {{[0-9]+}} type 686 selector 104 ordinal 0 modes 1 to [[ACTION]]

// -----

// An anonymous wrapper does not name the assertion in it.
module {
  talos.sv.symbol.definition @mod <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @inst <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @mod}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.statement_block @anon <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 4 : i64}> {}
        talos.sv.symbol.procedural_block @proc <{hierarchical_name = "top", node_id = 5 : i64, procedure_kind = 2 : i32}> {
          talos.sv.statement.block <{block_symbol = @root::@inst::@body::@anon, node_id = 6 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 7 : i64}> {
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 8 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 9 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
              }
            }
          }
        }
      }
    }
  }
}
// CHECK: simulation.vpi_object.anchor {{.*}}type 686 {{.*}}hierarchy "" debug ""
