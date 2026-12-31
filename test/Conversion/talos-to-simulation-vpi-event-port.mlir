// RUN: talos-opt %s '--lower-talos-to-sim=vpi=full opt-level=0' | FileCheck %s

// The design database has no port object for a port that is an event or an array
// of events, however it is connected. VPI lists the event itself among the named
// events of the instance (IEEE 1800-2023 37.27).
//
//   module sub(ref event a[2], input event b, input int i);
//   endmodule
//   module m;
//     event e[2];
//     int n;
//     sub s(e, e[1], n);
//   endmodule

// CHECK-DAG: simulation.vpi_object.anchor {{.*}} type 129 {{.*}} hierarchy "m.s.a"
// CHECK-DAG: simulation.vpi_object.anchor {{.*}} type 34 {{.*}} hierarchy "m.s.a[1]"
// CHECK-NOT: simulation.port.decl {{.*}} hierarchy "m.s.a"
// CHECK-NOT: simulation.port.decl {{.*}} hierarchy "m.s.b"
// CHECK: simulation.port.decl {{.*}} hierarchy "m.s.i"
// CHECK-NOT: simulation.port.decl

module {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.sub <{definition_kind = 0 : i32, hierarchical_name = "sub", name = "sub", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 4 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s5.m <{hierarchical_name = "m", name = "m", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s6.e <{hierarchical_name = "m.e", lifetime = 1 : i32, name = "e", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> {
        }
        talos.sv.symbol.variable @s7.n <{hierarchical_name = "m.n", lifetime = 1 : i32, name = "n", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.instance @s8.s <{hierarchical_name = "m.s", is_uninstantiated = false, name = "s", node_id = 8 : i64, referenced_path = "sub", referenced_symbol = @s1.sub}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 3 : i32, formal_name = "a", formal_ordinal = 0 : i64, formal_path = "m.s.a", formal_symbol = @s2.$root::@s4.m::@s5.m::@s8.s::@s9.sub::@s10.a, formal_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>, internal_path = "m.s.a", internal_symbol = @s2.$root::@s4.m::@s5.m::@s8.s::@s9.sub::@s11.a, is_ansi = true, is_net = false, node_id = 9 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "m.e", referenced_symbol = @s2.$root::@s4.m::@s5.m::@s6.e, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> attributes {is_signed = false} {
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "b", formal_ordinal = 1 : i64, formal_path = "m.s.b", formal_symbol = @s2.$root::@s4.m::@s5.m::@s8.s::@s9.sub::@s12.b, formal_type = !talos.event, internal_path = "m.s.b", internal_symbol = @s2.$root::@s4.m::@s5.m::@s8.s::@s9.sub::@s13.b, is_ansi = true, is_net = true, node_id = 11 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !talos.event}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "m.e", referenced_symbol = @s2.$root::@s4.m::@s5.m::@s6.e, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> attributes {is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "i", formal_ordinal = 2 : i64, formal_path = "m.s.i", formal_symbol = @s2.$root::@s4.m::@s5.m::@s8.s::@s9.sub::@s14.i, formal_type = !talos.integral<32, true, false, 31 : 0, int>, internal_path = "m.s.i", internal_symbol = @s2.$root::@s4.m::@s5.m::@s8.s::@s9.sub::@s15.i, is_ansi = true, is_net = true, node_id = 15 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "m.n", referenced_symbol = @s2.$root::@s4.m::@s5.m::@s7.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            }
          }
          talos.sv.symbol.instance_body @s9.sub <{hierarchical_name = "m.s", name = "sub", node_id = 17 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
            talos.sv.symbol.port @s10.a <{direction = 3 : i32, hierarchical_name = "m.s.a", name = "a", node_id = 18 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> {
            }
            talos.sv.symbol.variable @s11.a <{hierarchical_name = "m.s.a", lifetime = 1 : i32, name = "a", node_id = 19 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.event>}> {
            }
            talos.sv.symbol.port @s12.b <{direction = 0 : i32, hierarchical_name = "m.s.b", name = "b", node_id = 20 : i64, semantic_type = !talos.event}> {
            }
            talos.sv.symbol.net @s13.b <{hierarchical_name = "m.s.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 21 : i64, semantic_type = !talos.event}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.port @s14.i <{direction = 0 : i32, hierarchical_name = "m.s.i", name = "i", node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
            talos.sv.symbol.net @s15.i <{hierarchical_name = "m.s.i", is_implicit = false, name = "i", net_kind = 1 : i32, node_id = 23 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {inferred_input_net} {
            }
          }
        }
      }
    }
  }
}
