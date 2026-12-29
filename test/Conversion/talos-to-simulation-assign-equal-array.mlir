// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// module top; int q[$], r[$]; int s;
//   always @* s = q[0];
//   initial q = r;
// endmodule
// IEEE 1800-2023 9.4.2: the copy that replaces the array of q names that array,
// since q does not change if it has the value already.

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[Q:arg[0-9]+]]: !simulation.ref<!simulation.queue<i32, 0>> {{{[^}]*}}simulation.descriptor_id = 0
// CHECK-SAME: %[[R:arg[0-9]+]]: !simulation.ref<!simulation.queue<i32, 0>> {{{[^}]*}}simulation.descriptor_id = 1
// CHECK-DAG: %[[NEW:.+]] = simulation.ref.load %[[R]]
// CHECK-DAG: %[[OLD:.+]] = simulation.ref.load %[[Q]]
// CHECK: %[[COPY:.+]] = simulation.container.clone %[[NEW]], %[[OLD]]
// CHECK: simulation.ref.store %[[COPY]] to %[[Q]]

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !talos.queue<!int, 0>}> {}
        talos.sv.symbol.variable @s6.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 6 : i64, semantic_type = !talos.queue<!int, 0>}> {}
        talos.sv.symbol.variable @s7.s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 7 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 9 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 10 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.s, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.element_select <{node_id = 14 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !talos.queue<!int, 0>}> attributes {is_signed = false} {}
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 17 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !talos.queue<!int, 0>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !talos.queue<!int, 0>}> attributes {is_signed = false} {}
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !talos.queue<!int, 0>}> attributes {is_signed = false} {}
            }
          }
        }
      }
    }
  }
}
