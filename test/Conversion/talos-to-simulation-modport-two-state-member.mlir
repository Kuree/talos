// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A 2-state member of a packed structure that has a 4-state member lives in
// the structure's 4-state bits, and a read of it converts them (IEEE 1800-2023
// 7.2.1). A modport expression naming that member is therefore read from the
// structure and converted, not through a 2-state view of the member that would
// read a Z bit as 1:
//
//   interface If;
//     typedef struct packed {bit [1:0] a; logic d;} t;
//     t v;
//     modport mp(input .a(v.a));
//   endinterface
//   module sub(If.mp bus, output bit [1:0] read); assign read = bus.a; endmodule
//   module top; If b(); bit [1:0] r; sub u(b, r); endmodule

// CHECK-LABEL: simulation.func @__talos_root(
// CHECK-NOT: simulation.ref.subelement
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[V:arg1]]: !simulation.ref<!simulation.packed_struct<
// CHECK: %[[A:.+]] = simulation.ref.extract %[[V]] from 1 : {{.*}} -> !simulation.ref<!simulation.packed_array<1 : 0 x !simulation.logic<1>>>
// CHECK: %[[LOADED:.+]] = simulation.ref.load %[[A]]
// CHECK: %[[FLAT:.+]] = simulation.packed.flatten %[[LOADED]]
// CHECK: simulation.logic.to_bits %[[FLAT]] : !simulation.logic<2> -> i2

!int = !talos.integral<32, true, false, 31 : 0, int>
!long = !talos.integral<64, true, false, 63 : 0, longint>
!queue = !talos.queue<!int, 0>

module {
  talos.sv.symbol.definition @s0.If <{definition_kind = 1 : i32, hierarchical_name = "If", name = "If", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.sub <{definition_kind = 0 : i32, hierarchical_name = "sub", name = "sub", node_id = 1 : i64}> {
  }
  talos.sv.symbol.definition @s2.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 2 : i64}> {
  }
  talos.sv.symbol.root @s3.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 3 : i64}> {
    talos.sv.symbol.compilation_unit @s4 <{hierarchical_name = "$unit", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s2.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.instance @s7.b <{hierarchical_name = "top.b", is_uninstantiated = false, name = "b", node_id = 7 : i64, referenced_path = "If", referenced_symbol = @s0.If}> {
          talos.sv.symbol.instance_body @s8.If <{hierarchical_name = "top.b", name = "If", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s3.$root::@s6.top::@s7.b} {
            talos.sv.symbol.variable @s10.v <{hierarchical_name = "top.b.v", lifetime = 1 : i32, name = "v", node_id = 10 : i64, semantic_type = !talos.source_aggregate<"top.b", true, false, false, false, true, false, 3, 3, 3, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "d", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}]>}> {
            }
            talos.sv.symbol.modport @s11.mp <{hierarchical_name = "top.b.mp", name = "mp", node_id = 11 : i64}> {
              talos.sv.symbol.modport_port @s12.a <{hierarchical_name = "top.b.mp.a", name = "a", node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {direction = 0 : i32, modport_explicit_connection} {
                talos.sv.expression.member_access <{node_id = 13 : i64, referenced_path = "top.b.a", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.b::@s8.If::@s20::@s21.a, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 1 : i64} {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.b.v", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.b::@s8.If::@s10.v, semantic_type = !talos.source_aggregate<"top.b", true, false, false, false, true, false, 3, 3, 3, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "d", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}]>}> attributes {is_signed = false} {
                  }
                }
              }
            }
            talos.sv.type.packed_struct_type @s20 <{hierarchical_name = "top.b", node_id = 31 : i64, semantic_type = !talos.source_aggregate<"top.b", true, false, false, false, true, false, 3, 3, 3, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "d", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}]>}> {
              talos.sv.symbol.field @s21.a <{bit_offset = 1 : i64, field_index = 0 : i64, hierarchical_name = "top.b.a", name = "a", node_id = 32 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
              }
              talos.sv.symbol.field @s22.d <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.b.d", name = "d", node_id = 33 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
            }
          }
        }
        talos.sv.symbol.variable @s13.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
        }
        talos.sv.symbol.instance @s14.u <{hierarchical_name = "top.u", is_uninstantiated = false, name = "u", node_id = 16 : i64, referenced_path = "sub", referenced_symbol = @s1.sub}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "bus", formal_ordinal = 0 : i64, formal_path = "top.u.bus", formal_symbol = @s3.$root::@s5.top::@s6.top::@s14.u::@s15.sub::@s16.bus, formal_type = !talos.untyped, interface_instance_path = "top.b", interface_instance_symbol = @s3.$root::@s5.top::@s6.top::@s7.b, interface_shape = array<i64>, is_ansi = false, is_net = false, node_id = 17 : i64, provenance = 0 : i32, selected_modport = "mp"}> {
          } {
            talos.sv.expression.arbitrary_symbol <{node_id = 18 : i64, referenced_path = "top.b", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.b, semantic_type = !talos.virtual_interface<@s3.$root::@s6.top::@s7.b, "">}> attributes {is_signed = false} {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "read", formal_ordinal = 1 : i64, formal_path = "top.u.read", formal_symbol = @s3.$root::@s5.top::@s6.top::@s14.u::@s15.sub::@s17.read, formal_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, internal_path = "top.u.read", internal_symbol = @s3.$root::@s5.top::@s6.top::@s14.u::@s15.sub::@s18.read, is_ansi = true, is_net = false, node_id = 19 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.r", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s13.r, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.empty_argument <{node_id = 22 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s15.sub <{hierarchical_name = "top.u", name = "sub", node_id = 23 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.interface_port @s16.bus <{hierarchical_name = "top.u.bus", name = "bus", node_id = 24 : i64}> {
            }
            talos.sv.symbol.port @s17.read <{direction = 1 : i32, hierarchical_name = "top.u.read", name = "read", node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
            }
            talos.sv.symbol.variable @s18.read <{hierarchical_name = "top.u.read", lifetime = 1 : i32, name = "read", node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
            }
            talos.sv.symbol.continuous_assign @s19 <{hierarchical_name = "top.u", node_id = 27 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.u.read", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s14.u::@s15.sub::@s18.read, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.hierarchical_value <{node_id = 30 : i64, referenced_path = "top.b.mp.a", referenced_symbol = @s3.$root::@s5.top::@s6.top::@s7.b::@s8.If::@s11.mp::@s12.a, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

