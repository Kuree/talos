// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// interface I;
//   wire [7:0] w;
//   modport rd(input .alias_w({w[6:5], w[3:2]}));
// endinterface
// module sub(I.rd x);
//   logic [1:0] lo, mid;
//   always_comb lo = x.alias_w[1:0];
//   always_comb mid = x.alias_w[2:1];
// endmodule
// module top; I i(); sub s(i); endmodule
//
// IEEE 1800-2023 9.2.2.2.1, 11.5.3, 25.5.4: a constant select of a modport
// concatenation waits only for the overlapping bits of its parts. The value
// and wait name the same pieces, in source order.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[LO:.+]] = simulation.net.extract %arg2 from 2 : !simulation.net<!simulation.packed_array<7 : 0 x !simulation.logic<1>>> -> !simulation.net<!simulation.logic<2>>
// CHECK: simulation.logic.extract %{{.+}} from 2 : !simulation.logic<8> -> !simulation.logic<2>
// CHECK: simulation.suspend.change %[[LO]] to

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[HI_BIT:.+]] = simulation.net.extract %arg2 from 5 : !simulation.net<!simulation.packed_array<7 : 0 x !simulation.logic<1>>> -> !simulation.net<!simulation.logic<1>>
// CHECK: %[[HI:.+]] = simulation.logic.extract %{{.+}} from 5 : !simulation.logic<8> -> !simulation.logic<1>
// CHECK: %[[LO_BIT:.+]] = simulation.net.extract %arg2 from 3 : !simulation.net<!simulation.packed_array<7 : 0 x !simulation.logic<1>>> -> !simulation.net<!simulation.logic<1>>
// CHECK: %[[LO:.+]] = simulation.logic.extract %{{.+}} from 3 : !simulation.logic<8> -> !simulation.logic<1>
// CHECK: simulation.logic.concat %[[HI]], %[[LO]]
// CHECK: simulation.suspend.any %[[HI_BIT]], %[[LO_BIT]] edges [0, 0] to

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit1 = !talos.integral<1, false, true, 0 : 0, logic>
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
            talos.sv.symbol.net @s9.w <{hierarchical_name = "top.i.w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit1>}> {}
            talos.sv.symbol.modport @s10.rd <{hierarchical_name = "top.i.rd", name = "rd", node_id = 10 : i64}> {
              talos.sv.symbol.modport_port @s11.alias_w <{hierarchical_name = "top.i.rd.alias_w", name = "alias_w", node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit1>}> attributes {direction = 0 : i32, modport_explicit_connection} {
                talos.sv.expression.concatenation <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit1>}> attributes {is_signed = false} {
                  talos.sv.expression.range_select <{node_id = 13 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<6 : 5 x !bit1>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.i.w", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.I::@s9.w, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit1>}> attributes {is_signed = false} {}
                    talos.sv.expression.integer_literal <{constant_value = "6", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.range_select <{node_id = 17 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<3 : 2 x !bit1>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.i.w", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.I::@s9.w, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit1>}> attributes {is_signed = false} {}
                    talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 20 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s12.s <{hierarchical_name = "top.s", is_uninstantiated = false, name = "s", node_id = 21 : i64, referenced_path = "sub", referenced_symbol = @s1.sub}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "x", formal_ordinal = 0 : i64, formal_path = "top.s.x", formal_symbol = @s3.$root::@s5.top::@s6.top::@s12.s::@s13.sub::@s14.x, formal_type = !talos.untyped, interface_instance_path = "top.i", interface_instance_symbol = @s3.$root::@s5.top::@s6.top::@s7.i, interface_shape = array<i64>, is_ansi = false, is_net = false, node_id = 22 : i64, provenance = 0 : i32, selected_modport = "rd"}> {} {
            talos.sv.expression.arbitrary_symbol <{node_id = 23 : i64, referenced_path = "top.i", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i, semantic_type = !talos.virtual_interface<@s3.$root::@s6.top::@s7.i, "">}> attributes {is_signed = false} {}
          }
          talos.sv.symbol.instance_body @s13.sub <{hierarchical_name = "top.s", name = "sub", node_id = 24 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.interface_port @s14.x <{hierarchical_name = "top.s.x", name = "x", node_id = 25 : i64}> {}
            talos.sv.symbol.variable @s15.lo <{hierarchical_name = "top.s.lo", lifetime = 1 : i32, name = "lo", node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit1>}> {}
            talos.sv.symbol.variable @s16.mid <{hierarchical_name = "top.s.mid", lifetime = 1 : i32, name = "mid", node_id = 27 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit1>}> {}
            talos.sv.symbol.procedural_block @s17 <{hierarchical_name = "top.s", node_id = 28 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 30 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit1>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.s.lo", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s12.s::@s13.sub::@s15.lo, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit1>}> attributes {is_signed = false} {}
                  talos.sv.expression.range_select <{node_id = 32 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit1>}> attributes {is_signed = false} {
                    talos.sv.expression.hierarchical_value <{node_id = 33 : i64, referenced_path = "top.i.rd.alias_w", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.I::@s10.rd::@s11.alias_w, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit1>}> attributes {is_signed = false} {}
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 34 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 35 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "top.s", node_id = 36 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.expression_statement <{node_id = 37 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 38 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit1>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.s.mid", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s12.s::@s13.sub::@s16.mid, semantic_type = !talos.ranged_packed_array<1 : 0 x !bit1>}> attributes {is_signed = false} {}
                  talos.sv.expression.range_select <{node_id = 40 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<2 : 1 x !bit1>}> attributes {is_signed = false} {
                    talos.sv.expression.hierarchical_value <{node_id = 41 : i64, referenced_path = "top.i.rd.alias_w", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.i::@s8.I::@s10.rd::@s11.alias_w, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit1>}> attributes {is_signed = false} {}
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 42 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 43 : i64, semantic_type = !int}> attributes {is_signed = true} {}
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
