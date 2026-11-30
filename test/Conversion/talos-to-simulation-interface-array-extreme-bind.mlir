// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Singleton fixed ranges at either signed endpoint are legal. Lowering must
// bind the exact indexed scope without incrementing beyond the final element.

!vif = !talos.virtual_interface<@s2.$root::@s5.top::@s6.maximum::@s7, "">
!maximum = !talos.ranged_unpacked_array<9223372036854775807 : 9223372036854775807 x !vif>
!minimum = !talos.ranged_unpacked_array<-9223372036854775808 : -9223372036854775808 x !vif>

module {
  talos.sv.symbol.definition @s0.bind_if <{definition_kind = 1 : i32, hierarchical_name = "bind_if", name = "bind_if", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> {}
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance_array @s6.maximum <{hierarchical_name = "top.maximum", name = "maximum", node_id = 6 : i64}> {
          talos.sv.symbol.instance @s7 <{hierarchical_name = "top.maximum[9223372036854775807]", is_uninstantiated = false, node_id = 7 : i64, referenced_path = "bind_if", referenced_symbol = @s0.bind_if}> {
            talos.sv.symbol.instance_body @s8.bind_if <{hierarchical_name = "top.maximum[9223372036854775807]", name = "bind_if", node_id = 8 : i64}> attributes {virtual_interface_identity = @s2.$root::@s5.top::@s6.maximum::@s7} {}
          }
        }
        talos.sv.symbol.instance_array @s9.minimum <{hierarchical_name = "top.minimum", name = "minimum", node_id = 9 : i64}> {
          talos.sv.symbol.instance @s10 <{hierarchical_name = "top.minimum[-9223372036854775808]", is_uninstantiated = false, node_id = 10 : i64, referenced_path = "bind_if", referenced_symbol = @s0.bind_if}> {
            talos.sv.symbol.instance_body @s11.bind_if <{hierarchical_name = "top.minimum[-9223372036854775808]", name = "bind_if", node_id = 11 : i64}> attributes {virtual_interface_identity = @s2.$root::@s5.top::@s6.maximum::@s7} {}
          }
        }
        talos.sv.symbol.variable @s12.maximum_handle <{hierarchical_name = "top.maximum_handle", lifetime = 1 : i32, name = "maximum_handle", node_id = 12 : i64, semantic_type = !maximum}> {}
        talos.sv.symbol.variable @s13.minimum_handle <{hierarchical_name = "top.minimum_handle", lifetime = 1 : i32, name = "minimum_handle", node_id = 13 : i64, semantic_type = !minimum}> {}
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 14 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 15 : i64}> {
            talos.sv.statement.list <{node_id = 16 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !maximum}> {
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.maximum_handle", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s12.maximum_handle, semantic_type = !maximum}> {}
                  talos.sv.expression.arbitrary_symbol <{node_id = 20 : i64, referenced_path = "top.maximum", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.maximum, semantic_type = !maximum}> {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !minimum}> {
                  talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.minimum_handle", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.minimum_handle, semantic_type = !minimum}> {}
                  talos.sv.expression.arbitrary_symbol <{node_id = 24 : i64, referenced_path = "top.minimum", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.minimum, semantic_type = !minimum}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.virtual_interface.bind 2
// CHECK: simulation.aggregate.construct
// CHECK: simulation.virtual_interface.bind 3
// CHECK: simulation.aggregate.construct
// CHECK-NOT: simulation.container
// CHECK-NOT: talos.sv.
