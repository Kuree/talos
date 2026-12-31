// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// import "DPI-C" context task c_t();
// always_comb begin y = g; c_t(); end
//
// c_t can call the exported function e_f, which writes g. What a task writes is
// no update of the block, also when the task is an import (IEEE 1800-2023
// 9.2.2.2.1, 35.5).

// CHECK: simulation.process.own_updates %false
// CHECK-NEXT: simulation.dpi.call "c_t"
// CHECK-NEXT: %[[BLOCK:.*]] = arith.constant {{.*}}true
// CHECK-NEXT: simulation.process.own_updates %[[BLOCK]]
// CHECK: simulation.suspend.change {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait} :

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{node_id = 3 : i64}> {
      talos.sv.symbol.instance_body @top2 <{name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.subroutine @c_t <{dpi_c_identifier = "c_t", is_dpi_context, is_dpi_import, name = "c_t", node_id = 5 : i64, subroutine_kind = 1 : i32}> {}
        talos.sv.symbol.variable @g <{hierarchical_name = "top.g", lifetime = 1 : i32, node_id = 7 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, node_id = 8 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.subroutine @e_f <{dpi_export_c_identifier = "e_f", name = "e_f", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 11 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.g", referenced_symbol = @r::@top::@top2::@g, semantic_type = !bit}> {}
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 14 : i64, semantic_type = !int}> {}
          }
        }
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.y", referenced_symbol = @r::@top::@top2::@y, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.g", referenced_symbol = @r::@top::@top2::@g, semantic_type = !bit}> {}
          }
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "c_t", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 23 : i64, referenced_symbol = @r::@top::@top2::@c_t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
        }
      }
    }
  }
}
