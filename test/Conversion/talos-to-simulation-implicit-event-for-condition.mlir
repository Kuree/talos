// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// module top; int x, y, d, z;
//   always @* for (; x--; y++) z = d;
// endmodule
// IEEE 1800-2023 9.4.2.2, 12.7.1: the condition of a for loop reads x. y only
// appears as the target of the step.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.ref<i32> {{{[^}]*}}descriptor_id = 0 : i64}
// CHECK-SAME: %[[D:[a-z0-9]+]]: !simulation.ref<i32> {{{[^}]*}}descriptor_id = 2 : i64}
// CHECK: simulation.suspend.any %[[X]], %[[D]] edges

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 5 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s6.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 6 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s7.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 7 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s8.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 8 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 10 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 11 : i64}> {}
            talos.sv.statement.for_loop <{has_condition = true, initializer_count = 0 : i64, node_id = 12 : i64, step_count = 1 : i64}> {
              talos.sv.expression.unary_op <{node_id = 13 : i64, operator_kind = 13 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.x, semantic_type = !int}> attributes {is_signed = true} {}
              }
              talos.sv.expression.unary_op <{node_id = 15 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.y, semantic_type = !int}> attributes {is_signed = true} {}
              }
              talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.z, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.d, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
