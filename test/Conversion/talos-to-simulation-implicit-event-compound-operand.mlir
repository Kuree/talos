// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.2.2, 11.4.1, 11.4.2: the target of a compound assignment
// (`a += y`) or increment (`c++`) is excluded from `@*` when it is its own
// statement, but included when used as an operand (`z = d++ + g`, `z = (b += y)`).

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[A:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 0 :
// CHECK-SAME: %[[Y:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 4 :
// CHECK: simulation.suspend.change %[[Y]] to
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[C:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 2 :
// CHECK-SAME: %[[G:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 5 :
// CHECK: simulation.suspend.change %[[G]] to
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[D:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 3 :
// CHECK-SAME: %[[G:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 5 :
// CHECK: simulation.suspend.any %[[D]], %[[G]] edges [0, 0]
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %[[B:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 1 :
// CHECK-SAME: %[[Y:[a-z0-9]+]]: !simulation.ref<i32>
// CHECK-SAME: descriptor_id = 4 :
// CHECK: simulation.suspend.any %[[B]], %[[Y]] edges [0, 0]

!int = !talos.integral<32, true, false, 31 : 0, int>
talos.sv.symbol.definition @dt <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {}
talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
  talos.sv.symbol.instance @t <{hierarchical_name = "t", name = "t", node_id = 2 : i64, referenced_path = "t", referenced_symbol = @dt}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 3 : i64}> {
      talos.sv.symbol.variable @a <{hierarchical_name = "t.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @vb <{hierarchical_name = "t.b", lifetime = 1 : i32, name = "b", node_id = 5 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @c <{hierarchical_name = "t.c", lifetime = 1 : i32, name = "c", node_id = 6 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @d <{hierarchical_name = "t.d", lifetime = 1 : i32, name = "d", node_id = 7 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @y <{hierarchical_name = "t.y", lifetime = 1 : i32, name = "y", node_id = 8 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @g <{hierarchical_name = "t.g", lifetime = 1 : i32, name = "g", node_id = 9 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @s <{hierarchical_name = "t.s", lifetime = 1 : i32, name = "s", node_id = 10 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @z <{hierarchical_name = "t.z", lifetime = 1 : i32, name = "z", node_id = 11 : i64, semantic_type = !int}> {}
      talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "t", node_id = 12 : i64, procedure_kind = 2 : i32}> {
        talos.sv.statement.timed <{node_id = 13 : i64}> {
          talos.sv.timing.implicit_event <{node_id = 14 : i64}> {}
          talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, operator_kind = 0 : i32, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !int}> {}
              talos.sv.expression.binary_op <{node_id = 18 : i64, operator_kind = 0 : i32, semantic_type = !int}> {
                talos.sv.expression.l_value_reference <{node_id = 19 : i64, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "t.y", referenced_symbol = @r::@t::@b::@y, semantic_type = !int}> {}
              }
            }
          }
        }
      }
      talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "t", node_id = 21 : i64, procedure_kind = 2 : i32}> {
        talos.sv.statement.timed <{node_id = 22 : i64}> {
          talos.sv.timing.implicit_event <{node_id = 23 : i64}> {}
          talos.sv.statement.list <{node_id = 24 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 25 : i64}> {
              talos.sv.expression.unary_op <{node_id = 26 : i64, operator_kind = 12 : i32, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@c, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 28 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "t.s", referenced_symbol = @r::@t::@b::@s, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "t.g", referenced_symbol = @r::@t::@b::@g, semantic_type = !int}> {}
              }
            }
          }
        }
      }
      talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "t", node_id = 32 : i64, procedure_kind = 2 : i32}> {
        talos.sv.statement.timed <{node_id = 33 : i64}> {
          talos.sv.timing.implicit_event <{node_id = 34 : i64}> {}
          talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "t.z", referenced_symbol = @r::@t::@b::@z, semantic_type = !int}> {}
              talos.sv.expression.binary_op <{node_id = 38 : i64, operator_kind = 0 : i32, semantic_type = !int}> {
                talos.sv.expression.unary_op <{node_id = 39 : i64, operator_kind = 12 : i32, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "t.d", referenced_symbol = @r::@t::@b::@d, semantic_type = !int}> {}
                }
                talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "t.g", referenced_symbol = @r::@t::@b::@g, semantic_type = !int}> {}
              }
            }
          }
        }
      }
      talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "t", node_id = 42 : i64, procedure_kind = 2 : i32}> {
        talos.sv.statement.timed <{node_id = 43 : i64}> {
          talos.sv.timing.implicit_event <{node_id = 44 : i64}> {}
          talos.sv.statement.expression_statement <{node_id = 45 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 46 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "t.z", referenced_symbol = @r::@t::@b::@z, semantic_type = !int}> {}
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 48 : i64, operator_kind = 0 : i32, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "t.b", referenced_symbol = @r::@t::@b::@vb, semantic_type = !int}> {}
                talos.sv.expression.binary_op <{node_id = 50 : i64, operator_kind = 0 : i32, semantic_type = !int}> {
                  talos.sv.expression.l_value_reference <{node_id = 51 : i64, semantic_type = !int}> {}
                  talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "t.y", referenced_symbol = @r::@t::@b::@y, semantic_type = !int}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
