// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.disable_task attributes {
    definition_kind = 0 : i32,
    hierarchical_name = "disable_task",
    name = "disable_task",
    node_id = 0 : i64
  } {
  }
  talos.sv.symbol.root @s1.$root attributes {
    hierarchical_name = "\\$root ",
    name = "$root",
    node_id = 1 : i64
  } {
    talos.sv.symbol.compilation_unit @s2 attributes {
      hierarchical_name = "$unit",
      node_id = 2 : i64
    } {
      talos.sv.symbol.subroutine @s3.worker attributes {
        hierarchical_name = "worker",
        name = "worker",
        node_id = 3 : i64,
        semantic_type = !talos.subroutine<() -> (), true>,
        subroutine_kind = 1 : i32,
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64
      } {
        talos.sv.statement.timed attributes {
          node_id = 4 : i64
        } {
          talos.sv.timing.delay attributes {
            node_id = 5 : i64
          } {
            talos.sv.expression.integer_literal attributes {
              constant_value = "1",
              node_id = 6 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>
            } {
            }
          }
          talos.sv.statement.empty attributes {
            node_id = 7 : i64
          } {
          }
        }
      }
    }
    talos.sv.symbol.instance @s4.disable_task attributes {
      hierarchical_name = "disable_task",
      is_uninstantiated = false,
      name = "disable_task",
      node_id = 8 : i64,
      referenced_path = "disable_task",
      referenced_symbol = @s0.disable_task
    } {
      talos.sv.symbol.instance_body @s5.disable_task attributes {
        hierarchical_name = "disable_task",
        name = "disable_task",
        node_id = 9 : i64
      } {
        talos.sv.symbol.procedural_block @s6 attributes {
          hierarchical_name = "disable_task",
          node_id = 10 : i64,
          procedure_kind = 0 : i32,
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.block attributes {
            node_id = 11 : i64
          } {
            talos.sv.statement.list attributes {
              node_id = 12 : i64
            } {
              talos.sv.statement.expression_statement attributes {
                node_id = 13 : i64
              } {
                talos.sv.expression.call attributes {
                  argument_count = 0 : i64,
                  callee_name = "worker",
                  constraint_restrictions = [],
                  has_inline_constraints = false,
                  has_iterator_expression = false,
                  has_output_arguments = false,
                  has_this_class = false,
                  is_super_class = false,
                  is_system_call = false,
                  node_id = 14 : i64,
                  referenced_path = "worker",
                  referenced_symbol = @s1.$root::@s2::@s3.worker,
                  semantic_type = !talos.void,
                  subroutine_kind = 1 : i32
                } {
                }
              }
              talos.sv.statement.disable attributes {
                node_id = 15 : i64,
                target_path = "worker",
                target_symbol = @s1.$root::@s2::@s3.worker
              } {
              }
            }
          }
        }
      }
    }
  }
}

// A task is itself a dynamically activated control target. Its target ID must
// match an independently lowered hierarchical disable, survive suspension,
// and be released on normal return.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.control_target_id = [[TASK_ID:[0-9]+]] : i64
// CHECK-SAME: simulation.hierarchical_name = "worker"
// CHECK: %[[ACTIVATION:.*]] = simulation.control.enter [[TASK_ID]]
// CHECK: simulation.suspend.delay {{.*}}(%[[ACTIVATION]] : !simulation.control)
// CHECK: ^{{.*}}(%[[RESUMED:.*]]: !simulation.control):
// CHECK: simulation.control.leave %[[RESUMED]]
// CHECK: simulation.return

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.control.disable [[TASK_ID]] {hierarchical = true}{{$}}
// CHECK: simulation.return
