// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--test-talos-edit-attributes=op=talos.sv.symbol.root remove=declared_time_precision_fs' \
// RUN:   '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=SCOPES

//   timeprecision 1ps;
//   module top;
//     timeunit 1ns/1ns;
//     initial #1step $display("%t", $realtime);
//   endmodule
//
// IEEE 1800-2023 3.14.3: the global time precision is the minimum of every
// timeprecision statement in the design, and one step is that precision. The
// compilation-unit declaration gives no elaborated scope its time scale, so
// it reaches lowering only as the precision the root declares. Without it the
// module's own 1ns precision is the finest.

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> attributes {declared_time_precision_fs = 1000 : i64} {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.procedural_block @s5 <{hierarchical_name = "top", node_id = 5 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 6 : i64}> {
            talos.sv.timing.one_step_delay <{node_id = 7 : i64}> {
            }
            talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 9 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "%t", node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$realtime", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 11 : i64, semantic_type = !talos.realtime, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}


// CHECK: simulation.design @design <{{.*}}time_precision_fs = 1000 : i64
// CHECK: %[[STEP:.*]] = simulation.time.constant 1
// CHECK: simulation.suspend.delay %[[STEP]]

// SCOPES: simulation.design @design <{{.*}}time_precision_fs = 1000000 : i64
