// RUN: talos-opt %s '--talos-sim-prepare=prune-unused-coverage=false' \
// RUN:   | FileCheck %s

// IEEE 1800-2017 19.3 and IEEE 1800-2023 19.3 define one block-event
// identity for a target independently of whether a covergroup observes its
// begin, its end, or both.  Preparation freezes that identity onto the event
// expressions and target definitions before code units are lowered.

module attributes {coverage.metrics = ["functional"]} {
  talos.sv.symbol.definition @definition <{
      definition_kind = 0 : i32, hierarchical_name = "top", name = "top",
      node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{
      hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.instance @instance <{
        hierarchical_name = "top", is_uninstantiated = false, name = "top",
        node_id = 2 : i64, referenced_path = "top",
        referenced_symbol = @definition}> {
      talos.sv.symbol.instance_body @body <{
          hierarchical_name = "top", name = "top", node_id = 3 : i64
      }> {
        talos.sv.symbol.subroutine @work <{
            hierarchical_name = "top.work", name = "work", node_id = 4 : i64,
            semantic_type = !talos.subroutine<() -> (), true>,
            subroutine_kind = 1 : i32}> {
          talos.sv.statement.block <{
              block_path = "top.work.inner",
              block_symbol = @root::@instance::@body::@work::@inner_symbol,
              node_id = 5 : i64}> {
            talos.sv.statement.list <{node_id = 6 : i64}> {
            }
          }
          talos.sv.symbol.statement_block @inner_symbol <{
              block_kind = 0 : i32, hierarchical_name = "top.work.inner",
              name = "inner", node_id = 7 : i64
          }> {
          }
          talos.sv.statement.disable <{
              is_hierarchical = false, node_id = 16 : i64,
              target_path = "top.work",
              target_symbol = @root::@instance::@body::@work}> {
          }
        }
        talos.sv.symbol.subroutine @value <{
            hierarchical_name = "top.value", name = "value",
            node_id = 8 : i64,
            semantic_type = !talos.subroutine<() -> !talos.void, false>,
            subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 9 : i64}> {
          }
        }
        talos.sv.type.covergroup_type @cg <{
            constructor_argument_count = 0 : i64, constructor_formals = [],
            coverage_event_kind = 3 : i32, has_coverage_event = true,
            hierarchical_name = "top.cg", name = "cg", node_id = 10 : i64,
            sample_formal_count = 0 : i64, sample_formals = [],
            semantic_type = !talos.covergroup_handle<@root::@instance::@body::@cg>
        }> {
          talos.sv.timing.block_event_list <{
              event_kinds = [0 : i32, 1 : i32, 0 : i32, 1 : i32],
              node_id = 11 : i64}> {
            talos.sv.expression.arbitrary_symbol <{
              node_id = 12 : i64,
              referenced_path = "top.work",
              referenced_symbol = @root::@instance::@body::@work,
              semantic_type = !talos.void
            }> attributes {
              is_signed = false
            } {
            }
            talos.sv.expression.arbitrary_symbol <{
              node_id = 13 : i64,
              referenced_path = "top.work",
              referenced_symbol = @root::@instance::@body::@work,
              semantic_type = !talos.void
            }> attributes {
              is_signed = false
            } {
            }
            talos.sv.expression.arbitrary_symbol <{
              node_id = 14 : i64,
              referenced_path = "top.work.inner",
              referenced_symbol = @root::@instance::@body::@work::@inner_symbol,
              semantic_type = !talos.void
            }> attributes {
              is_signed = false
            } {
            }
            talos.sv.expression.arbitrary_symbol <{
              node_id = 15 : i64,
              referenced_path = "top.value",
              referenced_symbol = @root::@instance::@body::@value,
              semantic_type = !talos.void
            }> attributes {
              is_signed = false
            } {
            }
          }
        }
      }
    }
  }
}

// The task's begin and end clauses share one ID.
// CHECK-DAG: talos.sv.symbol.subroutine @{{[^ ]+}} <{{.*}}hierarchical_name = "top.work"{{.*}}coverage.block_event_target_id = [[WORK:[4-9][0-9]{18}]] : i64{{.*}}simulation.control_target_id = [[CONTROL:[1-9][0-9]*]] : i64
// CHECK-DAG: talos.sv.expression.arbitrary_symbol <{{.*}}node_id = 12{{.*}}coverage.block_event_target_id = [[WORK]] : i64
// CHECK-DAG: talos.sv.expression.arbitrary_symbol <{{.*}}node_id = 13{{.*}}coverage.block_event_target_id = [[WORK]] : i64

// A named block's semantic symbol and executable statement share one ID.
// CHECK-DAG: talos.sv.statement.block <{{.*}}coverage.block_event_target_id = [[BLOCK:[4-9][0-9]{18}]] : i64
// CHECK-DAG: talos.sv.symbol.statement_block @{{[^ ]+}} <{{.*}}coverage.block_event_target_id = [[BLOCK]] : i64
// CHECK-DAG: talos.sv.expression.arbitrary_symbol <{{.*}}node_id = 14{{.*}}coverage.block_event_target_id = [[BLOCK]] : i64

// Functions receive their own stable target identity.
// CHECK-DAG: talos.sv.symbol.subroutine @{{[^ ]+}} <{{.*}}hierarchical_name = "top.value"{{.*}}coverage.block_event_target_id = [[VALUE:[4-9][0-9]{18}]] : i64
// CHECK-DAG: talos.sv.expression.arbitrary_symbol <{{.*}}node_id = 15{{.*}}coverage.block_event_target_id = [[VALUE]] : i64

// Subroutine IDs cross the semantic/simulation boundary.  Named blocks remain
// within their owning function and are consumed while that body is lowered.
// CHECK-DAG: simulation.func private @{{[^ ]+}}{{.*}}coverage.block_event_target_id = [[WORK]] : i64{{.*}}simulation.control_target_id = [[CONTROL]] : i64{{.*}}simulation.hierarchical_name = "top.work"
// CHECK-DAG: simulation.func private @{{[^ ]+}}{{.*}}coverage.block_event_target_id = [[VALUE]] : i64{{.*}}simulation.hierarchical_name = "top.value"
