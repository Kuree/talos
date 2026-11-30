// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.unsupported_sampled <{definition_kind = 0 : i32, hierarchical_name = "unsupported_sampled", name = "unsupported_sampled", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.unsupported_sampled <{hierarchical_name = "unsupported_sampled", is_uninstantiated = false, name = "unsupported_sampled", node_id = 3 : i64, referenced_path = "unsupported_sampled", referenced_symbol = @s0.unsupported_sampled}> {
      talos.sv.symbol.instance_body @s4.unsupported_sampled <{hierarchical_name = "unsupported_sampled", name = "unsupported_sampled", node_id = 4 : i64}> {
        talos.sv.symbol.port @s5.value <{direction = 0 : i32, hierarchical_name = "unsupported_sampled.value", name = "value", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.value <{hierarchical_name = "unsupported_sampled.value", lifetime = 1 : i32, name = "value", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "unsupported_sampled", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = false, is_final = false, node_id = 8 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, subroutine_kind = 0 : i32, system_library_cell = "work.unsupported_sampled", system_scope_path = "unsupported_sampled", system_scope_symbol = @s1.$root::@s3.unsupported_sampled::@s4.unsupported_sampled}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "unsupported_sampled.value", referenced_symbol = @s1.$root::@s3.unsupported_sampled::@s4.unsupported_sampled::@s6.value, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
            }
            talos.sv.statement.empty <{node_id = 11 : i64}> {
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[SAMPLED:.+]] = simulation.assert.sampled_read %arg0 from %arg1 : (!simulation.context, !simulation.ref<!simulation.logic<1>>) -> !simulation.logic<1>
// CHECK: simulation.logic.is_true %[[SAMPLED]]
