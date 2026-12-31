// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// interface B; int q[$][$]; endinterface
// module top; B a(); virtual B v; int z;
//   always @* if (v != null) z = v.q[1][0];
// endmodule
// IEEE 1800-2023 9.4.2.2, 25.9: a null handle selects no instance, so the wait
// watches no queue through it.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[V:[a-z0-9]+]]: !simulation.ref<!simulation.virtual_interface<
// CHECK-NOT: simulation.managed.watch container_size
// CHECK: %[[HANDLE:.+]] = simulation.ref.load %[[V]]
// CHECK: %[[SCOPE:.+]] = simulation.virtual_interface.scope %[[HANDLE]]
// CHECK: %[[CHOSEN:.+]] = arith.cmpi eq, %[[SCOPE]]
// CHECK: %[[NULL:.+]] = simulation.ref.null
// CHECK: %[[SELECTED:.+]] = arith.select %[[CHOSEN]], %{{.+}}, %[[NULL]]
// CHECK: simulation.suspend.any %[[V]], %[[SELECTED]], {{.*}} edges [0, 0]

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @s0.B <{definition_kind = 1 : i32, hierarchical_name = "B", name = "B", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s6.a <{hierarchical_name = "top.a", is_uninstantiated = false, name = "a", node_id = 6 : i64, referenced_path = "B", referenced_symbol = @s0.B}> {
          talos.sv.symbol.instance_body @s7.B <{hierarchical_name = "top.a", name = "B", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.a} {
            talos.sv.symbol.variable @s8.q <{hierarchical_name = "top.a.q", lifetime = 1 : i32, name = "q", node_id = 8 : i64, semantic_type = !talos.queue<!talos.queue<!int, 0>, 0>}> {}
          }
        }
        talos.sv.symbol.variable @s9.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 9 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.a, "">}> {}
        talos.sv.symbol.variable @s10.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 10 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 12 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 13 : i64}> {}
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 14 : i64}> {
              talos.sv.expression.binary_op <{node_id = 15 : i64, operator_kind = 10 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.a, "">}> attributes {is_signed = false} {}
                talos.sv.expression.null_literal <{node_id = 17 : i64, semantic_type = !talos.null}> attributes {is_signed = false} {}
              }
              talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.z", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s10.z, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.element_select <{node_id = 21 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.element_select <{node_id = 22 : i64, semantic_type = !talos.queue<!int, 0>}> attributes {is_signed = false} {
                      talos.sv.expression.member_access <{node_id = 23 : i64, referenced_path = "top.B.q", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s12.B::@s13.q, semantic_type = !talos.queue<!talos.queue<!int, 0>, 0>}> attributes {is_signed = false, member_name = "q"} {
                        talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.a, "">}> attributes {is_signed = false} {}
                      }
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance_body @s12.B <{hierarchical_name = "top.B", name = "B", node_id = 27 : i64}> attributes {is_virtual_interface_type_instance = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.a} {
          talos.sv.symbol.variable @s13.q <{hierarchical_name = "top.B.q", lifetime = 1 : i32, name = "q", node_id = 28 : i64, semantic_type = !talos.queue<!talos.queue<!int, 0>, 0>}> {}
        }
      }
    }
  }
}
