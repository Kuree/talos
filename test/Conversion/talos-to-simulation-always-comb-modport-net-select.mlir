// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// interface I; wire [7:0] w; modport p(input w); endinterface
// module sub(I.p x); logic [3:0] y; always_comb y = x.w[3:0]; endmodule
// module top; I i(); sub s(i); endmodule
// IEEE 1800-2023 9.2.2.2.1, 11.5.3, 25.5: a select of a net through a modport is
// a longest static prefix, so the block waits for the four bits only.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %arg2: !simulation.net<{{[^}]*}}simulation.descriptor_id = [[ID:[0-9]+]] : i64}
// CHECK-SAME: %arg3: !simulation.net<{{[^}]*}}simulation.descriptor_id = [[ID]] : i64}
// CHECK: simulation.net.read %arg2
// CHECK: %[[BITS:.+]] = simulation.net.extract %arg3 from 0
// CHECK-SAME: -> !simulation.net<!simulation.logic<4>>
// CHECK: simulation.suspend.change %[[BITS]] to

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @s0.I <{definition_kind = 1 : i32, hierarchical_name = "I", name = "I", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @s1.sub <{definition_kind = 0 : i32, hierarchical_name = "sub", name = "sub", node_id = 1 : i64}> {}
  talos.sv.symbol.definition @s2.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 2 : i64}> {}
  talos.sv.symbol.root @s3.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> {
    talos.sv.symbol.compilation_unit @s4 <{hierarchical_name = "$unit", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s2.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s7.i <{hierarchical_name = "top.i", is_uninstantiated = false, name = "i", node_id = 7 : i64, referenced_path = "I", referenced_symbol = @s0.I}> {
          talos.sv.symbol.instance_body @s8.I <{hierarchical_name = "top.i", name = "I", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s3.$root::@s6.top::@s7.i} {
            talos.sv.symbol.net @s9.w <{hierarchical_name = "top.i.w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
            talos.sv.symbol.modport @s10.p <{hierarchical_name = "top.i.p", name = "p", node_id = 10 : i64}> {
              talos.sv.symbol.modport_port @s11.w <{hierarchical_name = "top.i.p.w", name = "w", node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {direction = 0 : i32} {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.i.w", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.I::@s9.w, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {}
              }
            }
          }
        }
        talos.sv.symbol.instance @s12.s <{hierarchical_name = "top.s", is_uninstantiated = false, name = "s", node_id = 13 : i64, referenced_path = "sub", referenced_symbol = @s1.sub}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "x", formal_ordinal = 0 : i64, formal_path = "top.s.x", formal_symbol = @s3.$root::@s5.top::@s6.top::@s12.s::@s13.sub::@s14.x, formal_type = !talos.untyped, interface_instance_path = "top.i", interface_instance_symbol = @s3.$root::@s5.top::@s6.top::@s7.i, interface_shape = array<i64>, is_ansi = false, is_net = false, node_id = 14 : i64, provenance = 0 : i32, selected_modport = "p"}> {} {
            talos.sv.expression.arbitrary_symbol <{node_id = 15 : i64, referenced_path = "top.i", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i, semantic_type = !talos.virtual_interface<@s3.$root::@s6.top::@s7.i, "">}> attributes {is_signed = false} {}
          }
          talos.sv.symbol.instance_body @s13.sub <{hierarchical_name = "top.s", name = "sub", node_id = 16 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.interface_port @s14.x <{hierarchical_name = "top.s.x", name = "x", node_id = 17 : i64}> {}
            talos.sv.symbol.variable @s15.y <{hierarchical_name = "top.s.y", lifetime = 1 : i32, name = "y", node_id = 18 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
            talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top.s", node_id = 19 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.s.y", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s12.s::@s13.sub::@s15.y, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {}
                  talos.sv.expression.range_select <{node_id = 23 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                    talos.sv.expression.hierarchical_value <{node_id = 24 : i64, referenced_path = "top.i.p.w", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.I::@s10.p::@s11.w, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {}
                    talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !int}> attributes {is_signed = true} {}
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
