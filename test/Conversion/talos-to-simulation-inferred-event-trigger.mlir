// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A named event can trigger a procedural reader. A signal change wait cannot
// take an event handle as an operand (15.5.3, 9.4.2.2).
//   event e; bit y; always @* y = e.triggered;

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[E:arg[0-9]+]]: !simulation.event
// CHECK: simulation.managed.watch event %[[E]]
// CHECK: simulation.suspend.observe
// CHECK: simulation.event.triggered %[[E]]

!bit = !talos.integral<1, false, false, 0 : 0, bit>
module {
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 4 : i64, semantic_type = !talos.event}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.procedural_block @proc <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 7 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 8 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !bit}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "triggered", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !bit, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @root::@top::@body}> {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !talos.event}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
