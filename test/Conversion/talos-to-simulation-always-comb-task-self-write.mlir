// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// always_comb begin c[sel] <= c[0]; put(); end
// always_comb begin d[sel] <= q[0]; put(); end
// task put; sel <= 1; endtask
//
// What the task writes is not a write of the block (IEEE 1800-2023 9.2.2.2.1):
// the block waits for sel, and the updates of the task are not its own. It
// ignores its own update of an element of c or d.

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!vec2 = !talos.ranged_packed_array<1 : 0 x !bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
!queue = !talos.queue<!bit, 0>

talos.sv.symbol.root @r <{node_id = 1 : i64}> {
  talos.sv.symbol.instance @t <{name = "t", node_id = 2 : i64}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 3 : i64}> {
      talos.sv.symbol.variable @c <{hierarchical_name = "t.c", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !vec2}> {}
      talos.sv.symbol.variable @sel <{hierarchical_name = "t.sel", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @d <{hierarchical_name = "t.d", lifetime = 1 : i32, node_id = 40 : i64, semantic_type = !vec2}> {}
      talos.sv.symbol.variable @q <{hierarchical_name = "t.q", lifetime = 1 : i32, node_id = 41 : i64, semantic_type = !queue}> {}
      talos.sv.symbol.subroutine @put <{node_id = 6 : i64, hierarchical_name = "t.put", name = "put", semantic_type = !talos.subroutine<() -> (), true>, subroutine_kind = 1 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 8 : i64, semantic_type = !int}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "t.sel", referenced_symbol = @r::@t::@b::@sel, semantic_type = !int}> {}
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 12 : i64, semantic_type = !int}> {}
          }
        }
      }
      talos.sv.symbol.procedural_block @p <{hierarchical_name = "t", node_id = 20 : i64, procedure_kind = 3 : i32}> {
        talos.sv.statement.list <{node_id = 21 : i64}> {
          talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 23 : i64, semantic_type = !bit}> {
              talos.sv.expression.element_select <{node_id = 24 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@c, semantic_type = !vec2}> {}
                talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "t.sel", referenced_symbol = @r::@t::@b::@sel, semantic_type = !int}> {}
              }
              talos.sv.expression.element_select <{node_id = 27 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@c, semantic_type = !vec2}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 29 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "put", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 31 : i64, referenced_path = "t.put", referenced_symbol = @r::@t::@b::@put, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
          }
        }
      }
      talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "t", node_id = 50 : i64, procedure_kind = 3 : i32}> {
        talos.sv.statement.list <{node_id = 51 : i64}> {
          talos.sv.statement.expression_statement <{node_id = 52 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 53 : i64, semantic_type = !bit}> {
              talos.sv.expression.element_select <{node_id = 54 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "t.d", referenced_symbol = @r::@t::@b::@d, semantic_type = !vec2}> {}
                talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "t.sel", referenced_symbol = @r::@t::@b::@sel, semantic_type = !int}> {}
              }
              talos.sv.expression.element_select <{node_id = 57 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "t.q", referenced_symbol = @r::@t::@b::@q, semantic_type = !queue}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 59 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 60 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "put", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 61 : i64, referenced_path = "t.put", referenced_symbol = @r::@t::@b::@put, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[C:.*]]: !simulation.ref<!simulation.packed_array{{.*}}, %[[SEL:.*]]: !simulation.ref<i32>
// CHECK: simulation.process.own_updates %false
// CHECK-NEXT: simulation.task.call @unit_0
// CHECK: simulation.suspend.any %[[SEL]], {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait} :
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[SEL2:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: %[[Q:[a-z0-9]+]]: !simulation.ref<!simulation.queue
// CHECK: simulation.process.own_updates %false
// CHECK-NEXT: simulation.task.call @unit_0
// CHECK: %[[WATCH:.*]] = simulation.managed.watch element %[[Q]]
// CHECK: simulation.suspend.any %[[SEL2]], %[[WATCH]], %[[Q]] {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait} :
