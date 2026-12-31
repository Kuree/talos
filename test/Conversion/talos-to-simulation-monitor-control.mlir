// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A monitor control cannot run a callback or change later output without
// a context monitor registration (IEEE 1800-2023 21.2.3).
// CHECK: simulation.design
// CHECK-NOT: simulation.monitor.control
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @s3.top <{node_id = 3 : i64}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.procedural_block @s5 <{hierarchical_name = "top", node_id = 5 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 6 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$monitoron", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 7 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$monitoroff", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 10 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
            }
          }
        }
      }
    }
  }
}
