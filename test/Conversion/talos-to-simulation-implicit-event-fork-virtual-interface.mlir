// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The implicit event list of an always @* adds the variables its statement
// reads (IEEE 1800-2023 9.4.2.2), including those read in a fork branch. A
// member read through a virtual interface in the branch adds the selected
// variable while the handle is non-null:
//
//   interface I; logic [3:0] v; endinterface
//   module top;
//     I a(); virtual I w = a; logic [3:0] y;
//     always @* fork y = w.v; join
//   endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[W:arg1]]: !simulation.ref<!simulation.virtual_interface
// CHECK: simulation.context.storage %arg0[0] : !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>
// CHECK: ^bb1(%[[V:.+]]: !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>):
// CHECK: %[[SCOPE:.+]] = simulation.virtual_interface.scope
// CHECK: %[[CHOSEN:.+]] = arith.cmpi eq, %[[SCOPE]]
// CHECK: %[[NULL:.+]] = simulation.ref.null
// CHECK: %[[SELECTED:.+]] = arith.select %[[CHOSEN]], %[[V]], %[[NULL]]
// CHECK: simulation.suspend.any %[[W]], %[[SELECTED]], %[[V]] edges [0, 0]
// CHECK-SAME: schedule.top_level_wildcard_wait
// CHECK: simulation.spawn @unit_1.fork.

!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!queue = !talos.queue<!int, 0>

module {
  talos.sv.symbol.definition @s0.I <{definition_kind = 1 : i32, hierarchical_name = "I", name = "I", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s6.a <{hierarchical_name = "top.a", is_uninstantiated = false, name = "a", node_id = 6 : i64, referenced_path = "I", referenced_symbol = @s0.I}> {
          talos.sv.symbol.instance_body @s7.I <{hierarchical_name = "top.a", name = "I", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.a} {
            talos.sv.symbol.variable @s8.v <{hierarchical_name = "top.a.v", lifetime = 1 : i32, name = "v", node_id = 8 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
          }
        }
        talos.sv.symbol.variable @s9.w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 9 : i64, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.a, "">}> {
          talos.sv.expression.arbitrary_symbol <{node_id = 10 : i64, referenced_path = "top.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.a, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.a, "">}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.variable @s10.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 13 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 14 : i64}> {
            }
            talos.sv.statement.block <{block_kind = 1 : i32, node_id = 15 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.y", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s10.y, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.member_access <{node_id = 19 : i64, referenced_path = "top.I.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s12.I::@s13.v, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false, member_name = "v"} {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.w", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.w, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.a, "">}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance_body @s12.I <{hierarchical_name = "top.I", name = "I", node_id = 21 : i64}> attributes {is_virtual_interface_type_instance = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.a} {
          talos.sv.symbol.variable @s13.v <{hierarchical_name = "top.I.v", lifetime = 1 : i32, name = "v", node_id = 22 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
          }
        }
      }
    }
  }
}

