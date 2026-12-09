// RUN: talos-opt %s --split-input-file --talos-sim-prepare-design -verify-diagnostics | FileCheck %s

// talos-sim-prepare-design alone, on IR in the form talos-sim-prepare-inventory
// leaves. Between the two passes each primitive authored delay is back in its
// owner; the design pass takes it out again and reflects it. IEEE 1800-2023
// 37.3.4: vpiDelay (72) gives the delay written in the source, a constant when
// there is one.

// CHECK-NOT: talos.sv.timing.delay
// CHECK: simulation.vpi_object.anchor @[[GATE:[^ ]+]] {{.*}}hierarchy "top.g"
// CHECK: simulation.vpi_expression.decl {{.*}} owned_by <kind = symbol, symbol = @[[GATE]]> selector 72 {{.*}}immutable_value = #simulation.frozen_constant<value = [2 : i32, 0 : i32]
module {
  talos.sv.symbol.definition @definition <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.primitive_instance @g <{delay_fs = array<i64: 2000000>, hierarchical_name = "top.g", name = "g", node_id = 6 : i64}> attributes {primitive_name = "buf", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_primitive_delay_fs = array<i64: 2000000>} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.empty_argument <{node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
          talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.timing.delay <{node_id = 11 : i64}> attributes {vpi_primitive_authored_delay} {
            talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
        }
      }
    }
  }
}

// -----

// The design pass checks on its own that each primitive has one authored
// delay.
module {
  talos.sv.symbol.definition @definition <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.primitive_instance @g <{delay_fs = array<i64: 2000000>, hierarchical_name = "top.g", name = "g", node_id = 6 : i64}> attributes {primitive_name = "buf", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_primitive_delay_fs = array<i64: 2000000>} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
            talos.sv.expression.empty_argument <{node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
          talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
          }
          talos.sv.timing.delay <{node_id = 11 : i64}> attributes {vpi_primitive_authored_delay} {
            talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
          // expected-error @below {{requires one exact primitive delay owner}}
          talos.sv.timing.delay <{node_id = 13 : i64}> attributes {vpi_primitive_authored_delay} {
            talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
        }
      }
    }
  }
}

// -----

// IEEE 1800-2023 16.13.5: the inventory pass numbers each use of the sequence
// method matched and tags its processes and record calls with the number. The
// design pass counts the trackers from the tags, the highest number plus one,
// and keeps four record words for each.

// CHECK-LABEL: talos.sv.symbol.procedural_block @tick
// CHECK: talos.sv.expression.call {{.*}}callee_name = "$talos_matched_tick"
// CHECK-SAME: talos.matched_storage = [[#STORAGE:]]
// CHECK: simulation.storage.decl [[#STORAGE-4]] {{.*}}"sequence method matched record"
// CHECK-COUNT-7: simulation.storage.decl {{.*}}"sequence method matched record"
// CHECK-NOT: "sequence method matched record"
module {
  talos.sv.symbol.definition @definition <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 4 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @tick <{hierarchical_name = "top", node_id = 5 : i64, procedure_kind = 2 : i32}> attributes {simulation.matched_tracker = 1 : i64} {
          talos.sv.statement.timed <{node_id = 6 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 7 : i64}> {
              talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.clk", referenced_symbol = @root::@top::@body::@clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$talos_matched_tick", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, is_void_casted, node_id = 10 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @root::@top::@body}> attributes {simulation.matched_tracker = 1 : i64} {
              }
            }
          }
        }
      }
    }
  }
}
