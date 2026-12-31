// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// module top; int a, b, c, d, y, go, seen, z;
//   always @* a += y;
//   always @* begin c++; seen = go; end
//   always @* z = d++ + go;
//   always @* z = (b += y);
// endmodule
// IEEE 1800-2023 9.4.2.2, 11.4.1, 11.4.2: the target of a compound assignment
// or of an increment is only a target where that is a statement of its own. As
// an operand it is read, and @* waits for it.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[A:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 0 :
// CHECK-SAME: %[[Y:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 4 :
// CHECK: simulation.suspend.change %[[Y]] to
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[C:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 2 :
// CHECK-SAME: %[[GO:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 5 :
// CHECK: simulation.suspend.change %[[GO]] to
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[D:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 3 :
// CHECK-SAME: %[[GO:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 5 :
// CHECK: simulation.suspend.any %[[D]], %[[GO]] edges [0, 0]
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %[[B:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 1 :
// CHECK-SAME: %[[Y:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 4 :
// CHECK: simulation.suspend.any %[[B]], %[[Y]] edges [0, 0]

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s6.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 6 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s7.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 7 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s8.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 8 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s9.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 9 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s10.go <{hierarchical_name = "top.go", lifetime = 1 : i32, name = "go", node_id = 10 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s11.seen <{hierarchical_name = "top.seen", lifetime = 1 : i32, name = "seen", node_id = 11 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s12.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 12 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 14 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 15 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.binary_op <{node_id = 19 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.l_value_reference <{node_id = 20 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.y, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 22 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 23 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 24 : i64}> {}
            talos.sv.statement.block <{node_id = 25 : i64}> {
              talos.sv.statement.list <{node_id = 26 : i64}> {
                talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
                  talos.sv.expression.unary_op <{node_id = 28 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.c, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.seen", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.seen, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.go", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.go, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 34 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 35 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 36 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 37 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 38 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.z, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.binary_op <{node_id = 40 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.unary_op <{node_id = 41 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.d, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.go", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.go, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 44 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 45 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 46 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 47 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 48 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.z, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 50 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.b, semantic_type = !int}> attributes {is_signed = true} {}
                  talos.sv.expression.binary_op <{node_id = 52 : i64, operator_kind = 0 : i32, semantic_type = !int}> attributes {is_signed = true} {
                    talos.sv.expression.l_value_reference <{node_id = 53 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.y, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
