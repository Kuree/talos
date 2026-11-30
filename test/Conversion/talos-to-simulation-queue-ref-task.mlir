// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.queue_ref_task <{
    definition_kind = 0 : i32,
    hierarchical_name = "queue_ref_task",
    name = "queue_ref_task",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ",
    name = "$root",
    node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit",
      node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.queue_ref_task <{
      hierarchical_name = "queue_ref_task",
      is_uninstantiated = false,
      name = "queue_ref_task",
      node_id = 3 : i64,
      referenced_path = "queue_ref_task",
      referenced_symbol = @s0.queue_ref_task
    }> {
      talos.sv.symbol.instance_body @s4.queue_ref_task <{
        hierarchical_name = "queue_ref_task",
        name = "queue_ref_task",
        node_id = 4 : i64
      }> {
        talos.sv.symbol.variable @s5.queue <{
          hierarchical_name = "queue_ref_task.queue",
          lifetime = 1 : i32,
          name = "queue",
          node_id = 5 : i64,
          semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
        }> {
        }
        talos.sv.symbol.subroutine @s6.update <{
          hierarchical_name = "queue_ref_task.update",
          name = "update",
          node_id = 6 : i64,
          semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> (), true>,
          subroutine_kind = 1 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 7 : i64
          }> {
            talos.sv.expression.assignment <{
              assignment_kind = 0 : i32,
              node_id = 8 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>
            }> {
              talos.sv.expression.named_value <{
                node_id = 9 : i64,
                referenced_path = "queue_ref_task.update.element",
                referenced_symbol = @s1.$root::@s3.queue_ref_task::@s4.queue_ref_task::@s6.update::@s7.element,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> {
              }
              talos.sv.expression.integer_literal <{
                constant_value = "10",
                node_id = 10 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> {
              }
            }
          }
          talos.sv.symbol.formal_argument @s7.element <{
            direction = 3 : i32,
            hierarchical_name = "queue_ref_task.update.element",
            name = "element",
            node_id = 11 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>
          }> {
          }
        }
        talos.sv.symbol.procedural_block @s8 <{
          hierarchical_name = "queue_ref_task",
          node_id = 12 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 13 : i64
          }> {
            talos.sv.expression.call <{
              argument_count = 1 : i64,
              callee_name = "update",
              constraint_restrictions = [],
              has_inline_constraints = false,
              has_iterator_expression = false,
              has_output_arguments = true,
              has_this_class = false,
              is_super_class = false,
              is_system_call = false,
              node_id = 14 : i64,
              referenced_path = "queue_ref_task.update",
              referenced_symbol = @s1.$root::@s3.queue_ref_task::@s4.queue_ref_task::@s6.update,
              semantic_type = !talos.void,
              subroutine_kind = 1 : i32
            }> {
              talos.sv.expression.element_select <{
                node_id = 15 : i64,
                semantic_type = !talos.integral<32, true, false, 31 : 0, int>
              }> {
                talos.sv.expression.named_value <{
                  node_id = 16 : i64,
                  referenced_path = "queue_ref_task.queue",
                  referenced_symbol = @s1.$root::@s3.queue_ref_task::@s4.queue_ref_task::@s5.queue,
                  semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>
                }> {
                }
                talos.sv.expression.integer_literal <{
                  constant_value = "1",
                  node_id = 17 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// The task ABI uses a uniform persistent argument reference for a ref formal.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: !simulation.argument_ref<i32>
// CHECK: simulation.argument_ref.store

// An indexed queue actual first materializes null-as-empty storage. Publishing
// the owned container before forming the path lets output/ref copyback append
// to an initially empty queue.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[LOADED:.*]] = simulation.ref.load
// CHECK: %[[NULL:.*]] = simulation.managed.is_null %[[LOADED]]
// CHECK: cf.cond_br %[[NULL]]
// CHECK: %[[EMPTY:.*]] = simulation.container.create
// CHECK: cf.br {{.*}}(%[[EMPTY]]
// CHECK: %[[MATERIALIZED:.*]]: !simulation.queue<i32, 0>
// CHECK: %[[OWNED:.*]] = simulation.container.clone %[[MATERIALIZED]]
// CHECK: simulation.ref.store %[[OWNED]]
// CHECK: simulation.ref.load
// CHECK: ^{{bb[0-9]+}}(%[[READY:.*]]: !simulation.queue<i32, 0>):
// CHECK: %[[OWNER_REF:.*]] = simulation.argument_ref.from_ref
// CHECK: %[[PATH:.*]] = simulation.reference_path.index {{.*}}, %[[READY]]{{.*}} watching %[[OWNER_REF]]
// CHECK: %[[REF:.*]] = simulation.argument_ref.from_path %[[PATH]]
// CHECK: simulation.task.call @unit_0({{.*}}, %[[REF]])
// CHECK-SAME: !simulation.argument_ref<i32>
