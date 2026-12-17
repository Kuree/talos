// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.6.2: a hierarchical disable of a block ends every
// activation of it. A task that reaches itself again may hold an older one
// than the scope around the disable, which the exit to that scope's end must
// not stand for: the task goes on after the block only when the runtime
// selected this scope's own activation, and returns otherwise.
//
// module top;
//   task automatic T;
//     begin : B
//       disable top.T.B;
//     end
//   endtask
//   initial T();
// endmodule

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.subroutine @s5.T <{hierarchical_name = "top.T", name = "T", node_id = 5 : i64, semantic_type = !talos.subroutine<() -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.T.B", block_symbol = @s1.$root::@s3.top::@s4.top::@s5.T::@s6.B, node_id = 6 : i64}> {
            talos.sv.statement.disable <{is_hierarchical = true, node_id = 7 : i64, target_path = "top.T.B", target_symbol = @s1.$root::@s3.top::@s4.top::@s5.T::@s6.B}> {
            }
          }
          talos.sv.symbol.statement_block @s6.B <{block_kind = 0 : i32, hierarchical_name = "top.T.B", name = "B", node_id = 8 : i64}> {
          }
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "T", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 11 : i64, referenced_path = "top.T", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.T, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
            }
          }
        }
      }
    }
  }
}


// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[OWN:.*]] = simulation.control.enter 1
// CHECK: simulation.control.boundary %[[OWN]] resume ^[[AFTER:bb[0-9]+]]
// CHECK: %[[SELECTED:.*]] = simulation.control.disable_selected 1 <{hierarchical = true}>
// CHECK-NEXT: %[[MATCH:.*]] = simulation.control.match %[[SELECTED]], %[[OWN]]
// CHECK-NEXT: cf.cond_br %[[MATCH]], ^[[AFTER]], ^[[END:bb[0-9]+]]
// CHECK-NEXT: ^[[END]]:
// CHECK-NEXT: simulation.return
