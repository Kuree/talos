// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// always_comb begin y = g; assert (x) else t(); b.f(); end   // C::f: g <= 1
//
// b.f() may write g, so the block waits for g and ignores its own updates. What
// the task t schedules is no update of the block, also when an assertion calls it
// (IEEE 1800-2023 9.2.2.2.1).

// CHECK: simulation.process.own_updates %false
// CHECK-NEXT: simulation.task.call {{.*}} to ^[[AFTER:bb[0-9]+]] <
// CHECK: ^[[AFTER]]:
// CHECK-NEXT: %[[BLOCK:.*]] = arith.constant {{.*}}true
// CHECK-NEXT: simulation.process.own_updates %[[BLOCK]]
// CHECK: simulation.suspend.any {{.*}} {schedule.own_updates_ignored_wait, schedule.procedural_event_wait} :

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{node_id = 3 : i64}> {
      talos.sv.symbol.instance_body @top2 <{name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @g <{hierarchical_name = "top.g", lifetime = 1 : i32, node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @x <{hierarchical_name = "top.x", lifetime = 1 : i32, node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, node_id = 7 : i64, semantic_type = !bit}> {}
        talos.sv.type.class_type @B <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "B", node_id = 8 : i64, semantic_type = !talos.class_handle<@r::@top2::@B>}> {
          talos.sv.symbol.subroutine @f <{is_virtual, name = "f", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "top.B::f.this"}> {
            talos.sv.symbol.variable @this <{node_id = 11 : i64}> {}
          }
          talos.sv.symbol.variable @this2 <{node_id = 78 : i64}> {}
        }
        talos.sv.type.class_type @C <{base_class = !talos.class_handle<@r::@top2::@B>, bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 32 : i64, semantic_type = !talos.class_handle<@r::@top2::@C>}> {
          talos.sv.symbol.subroutine @f2 <{hierarchical_name = "top.C::f", is_virtual, node_id = 34 : i64, override_symbol = @r::@top::@top2::@B::@f, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "top.C::f.this"}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 36 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.g", referenced_symbol = @r::@top::@top2::@g, semantic_type = !bit}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 39 : i64, semantic_type = !int}> {}
            }
            talos.sv.symbol.variable @this3 <{node_id = 40 : i64}> {}
          }
          talos.sv.symbol.variable @this4 <{node_id = 79 : i64}> {}
        }
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, node_id = 61 : i64, semantic_type = !talos.class_handle<@r::@top2::@B>}> {}
        talos.sv.symbol.subroutine @t <{name = "t", node_id = 62 : i64, subroutine_kind = 1 : i32}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 64 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 68 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 69 : i64, referenced_path = "top.y", referenced_symbol = @r::@top::@top2::@y, semantic_type = !bit}> {}
            talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "top.g", referenced_symbol = @r::@top::@top2::@g, semantic_type = !bit}> {}
          }
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = true, has_pass_action = false, is_deferred = false, is_final = false, node_id = 71 : i64}> {
            talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "top.x", referenced_symbol = @r::@top::@top2::@x, semantic_type = !bit}> {}
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "t", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 74 : i64, referenced_symbol = @r::@top::@top2::@t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
          }
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = false, node_id = 76 : i64, referenced_symbol = @r::@top::@top2::@B::@f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
            talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "top.b", referenced_symbol = @r::@top::@top2::@b, semantic_type = !talos.class_handle<@r::@top2::@B>}> {}
          }
        }
      }
    }
  }
}
