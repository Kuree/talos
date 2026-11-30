// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' \
// RUN:   | FileCheck %s

module {
  talos.sv.symbol.definition @task_def <{definition_kind = 0 : i32,
      hierarchical_name = "task_export", name = "task_export",
      node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @task <{hierarchical_name = "task_export",
        is_uninstantiated = false, name = "task_export", node_id = 2 : i64,
        referenced_path = "task_export", referenced_symbol = @task_def
    }> {
      talos.sv.symbol.instance_body @task_body <{
          hierarchical_name = "task_export", name = "task_export",
          node_id = 3 : i64}> {
        talos.sv.symbol.subroutine @unsupported_task <{default_lifetime = 1 : i32,
            dpi_export_c_identifier = "unsupported_task",
            hierarchical_name = "task_export.unsupported_task",
            name = "unsupported_task", node_id = 4 : i64,
            semantic_type = !talos.subroutine<() -> (), true>,
            subroutine_kind = 1 : i32}> {
          talos.sv.statement.list <{node_id = 5 : i64}> {
          }
        }
      }
    }
  }
}

// CHECK: entry_kind = 12

// -----

module {
  talos.sv.symbol.definition @aggregate_def <{definition_kind = 0 : i32,
      hierarchical_name = "aggregate_export", name = "aggregate_export",
      node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @aggregate <{
        hierarchical_name = "aggregate_export", is_uninstantiated = false,
        name = "aggregate_export", node_id = 2 : i64,
        referenced_path = "aggregate_export",
        referenced_symbol = @aggregate_def}> {
      talos.sv.symbol.instance_body @aggregate_body <{
          hierarchical_name = "aggregate_export", name = "aggregate_export",
          node_id = 3 : i64}> {
        talos.sv.symbol.subroutine @unsupported_aggregate <{default_lifetime = 1 : i32,
            dpi_export_c_identifier = "unsupported_aggregate",
            hierarchical_name = "aggregate_export.unsupported_aggregate",
            name = "unsupported_aggregate", node_id = 4 : i64,
            semantic_type = !talos.subroutine<(!talos.unpacked_array<2 x !talos.integral<32, true, false, 31 : 0, int>>) -> !talos.integral<32, true, false, 31 : 0, int>, false>,
            subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 5 : i64}> {
            talos.sv.expression.integer_literal <{
                constant_value = "0", node_id = 6 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
          talos.sv.symbol.formal_argument @value <{direction = 0 : i32,
              hierarchical_name = "aggregate_export.unsupported_aggregate.value",
              name = "value", node_id = 7 : i64,
              semantic_type = !talos.unpacked_array<2 x !talos.integral<32, true, false, 31 : 0, int>>
          }> {
          }
        }
      }
    }
  }
}

// CHECK: #dpi.abi<kind = unpacked_aggregate
// CHECK: #dpi.aggregate_abi
