// RUN: talos-opt %s --lower-talos-to-sim='opt-level=0' --mlir-print-ir-after=talos-sim-merge-unit-outlines -o /dev/null 2> %t
// RUN: FileCheck %s < %t

// A module task issues x <= @(x) 1. The task's lexical home cannot
// determine which thread will arm the detached waiter.
!bit = !talos.integral<1, false, false, 0 : 0, bit>
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 4 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.subroutine @drive <{hierarchical_name = "top.drive", name = "drive", node_id = 5 : i64, semantic_type = !talos.subroutine<() -> (), true>, subroutine_kind = 1 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 6 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, has_timing_control = true, node_id = 7 : i64, semantic_type = !bit}> {
              talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 8 : i64}> {
                talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@x, semantic_type = !bit}> {}
              }
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.x", referenced_symbol = @root::@top::@body::@x, semantic_type = !bit}> {}
              talos.sv.expression.integer_literal <{constant_value = "1'b1", is_declared_unsized = false, node_id = 11 : i64, semantic_type = !bit}> {}
            }
          }
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "drive", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 14 : i64, referenced_path = "top.drive", referenced_symbol = @root::@top::@body::@drive, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
          }
        }
      }
    }
  }
}
// CHECK: simulation.func private @{{[^ (]+}}.$nba_event.
// CHECK-SAME: schedule.inherit_home
// CHECK: simulation.suspend.change
// CHECK: simulation.nba.enqueue
