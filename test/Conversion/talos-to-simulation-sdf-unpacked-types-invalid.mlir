// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 --verify-diagnostics

// A delay of an input port that is not of a packed type, such as an unpacked
// array, an unpacked struct or a real, is an error. The annotator refuses the
// record before; the lowering accepts no delay that it can't apply.

!a4_8 = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>
!a4_100 = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<99 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>
!a4_200 = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<199 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>
!a2_8 = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>
!a2_100 = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<99 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>
!a2_200 = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<199 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>
!mixed = !talos.source_aggregate<"$unit", false, false, false, false, false, false, 0, 101, 101, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<99 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}]>
#delays = array<i64: 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 3000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 1000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000, 2000000>

module {
  talos.sv.symbol.definition @s0.load <{definition_kind = 0 : i32, hierarchical_name = "load", name = "load", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 5 : i64, referenced_path = "top", referenced_symbol = @s1.top}> {
      talos.sv.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {simulation.vpi_definition_name = "top", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s7.n4_8 <{hierarchical_name = "top.n4_8", is_implicit = false, name = "n4_8", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !a4_8}> {
        }
        talos.sv.symbol.net @s8.n4_100 <{hierarchical_name = "top.n4_100", is_implicit = false, name = "n4_100", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !a4_100}> {
        }
        talos.sv.symbol.net @s9.n4_200 <{hierarchical_name = "top.n4_200", is_implicit = false, name = "n4_200", net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !a4_200}> {
        }
        talos.sv.symbol.variable @s10.n2_8 <{hierarchical_name = "top.n2_8", lifetime = 1 : i32, name = "n2_8", node_id = 10 : i64, semantic_type = !a2_8}> {
        }
        talos.sv.symbol.variable @s11.n2_100 <{hierarchical_name = "top.n2_100", lifetime = 1 : i32, name = "n2_100", node_id = 11 : i64, semantic_type = !a2_100}> {
        }
        talos.sv.symbol.variable @s12.n2_200 <{hierarchical_name = "top.n2_200", lifetime = 1 : i32, name = "n2_200", node_id = 12 : i64, semantic_type = !a2_200}> {
        }
        talos.sv.symbol.variable @s13.ns <{hierarchical_name = "top.ns", lifetime = 1 : i32, name = "ns", node_id = 13 : i64, semantic_type = !mixed}> {
        }
        talos.sv.symbol.variable @s14.nr <{hierarchical_name = "top.nr", lifetime = 1 : i32, name = "nr", node_id = 14 : i64, semantic_type = !talos.real}> {
        }
        talos.sv.symbol.instance @s15.l <{hierarchical_name = "top.l", is_uninstantiated = false, name = "l", node_id = 15 : i64, referenced_path = "load", referenced_symbol = @s0.load}> {
          // expected-error @+1 {{an SDF interconnect delay needs an input port of an integral type}}
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "a4_8", formal_ordinal = 0 : i64, formal_path = "top.l.a4_8", formal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s17.a4_8, formal_type = !a4_8, internal_path = "top.l.a4_8", internal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s18.a4_8, is_ansi = true, is_net = true, node_id = 16 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #delays} {
          } {
            talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.n4_8", referenced_symbol = @s2.$root::@s5.top::@s6.top::@s7.n4_8, semantic_type = !a4_8}> {
            }
          }
          // expected-error @+1 {{an SDF interconnect delay needs an input port of an integral type}}
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "a4_100", formal_ordinal = 1 : i64, formal_path = "top.l.a4_100", formal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s19.a4_100, formal_type = !a4_100, internal_path = "top.l.a4_100", internal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s20.a4_100, is_ansi = true, is_net = true, node_id = 18 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #delays} {
          } {
            talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.n4_100", referenced_symbol = @s2.$root::@s5.top::@s6.top::@s8.n4_100, semantic_type = !a4_100}> {
            }
          }
          // expected-error @+1 {{an SDF interconnect delay needs an input port of an integral type}}
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "a4_200", formal_ordinal = 2 : i64, formal_path = "top.l.a4_200", formal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s21.a4_200, formal_type = !a4_200, internal_path = "top.l.a4_200", internal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s22.a4_200, is_ansi = true, is_net = true, node_id = 20 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port, sdf_interconnect = #delays} {
          } {
            talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.n4_200", referenced_symbol = @s2.$root::@s5.top::@s6.top::@s9.n4_200, semantic_type = !a4_200}> {
            }
          }
          // expected-error @+1 {{an SDF interconnect delay needs an input port of an integral type}}
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "a2_8", formal_ordinal = 3 : i64, formal_path = "top.l.a2_8", formal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s23.a2_8, formal_type = !a2_8, internal_path = "top.l.a2_8", internal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s24.a2_8, is_ansi = true, is_net = false, node_id = 22 : i64, provenance = 0 : i32}> attributes {sdf_interconnect = #delays} {
          } {
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.n2_8", referenced_symbol = @s2.$root::@s5.top::@s6.top::@s10.n2_8, semantic_type = !a2_8}> {
            }
          }
          // expected-error @+1 {{an SDF interconnect delay needs an input port of an integral type}}
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "a2_100", formal_ordinal = 4 : i64, formal_path = "top.l.a2_100", formal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s25.a2_100, formal_type = !a2_100, internal_path = "top.l.a2_100", internal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s26.a2_100, is_ansi = true, is_net = false, node_id = 24 : i64, provenance = 0 : i32}> attributes {sdf_interconnect = #delays} {
          } {
            talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.n2_100", referenced_symbol = @s2.$root::@s5.top::@s6.top::@s11.n2_100, semantic_type = !a2_100}> {
            }
          }
          // expected-error @+1 {{an SDF interconnect delay needs an input port of an integral type}}
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "a2_200", formal_ordinal = 5 : i64, formal_path = "top.l.a2_200", formal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s27.a2_200, formal_type = !a2_200, internal_path = "top.l.a2_200", internal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s28.a2_200, is_ansi = true, is_net = false, node_id = 26 : i64, provenance = 0 : i32}> attributes {sdf_interconnect = #delays} {
          } {
            talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.n2_200", referenced_symbol = @s2.$root::@s5.top::@s6.top::@s12.n2_200, semantic_type = !a2_200}> {
            }
          }
          // expected-error @+1 {{an SDF interconnect delay needs an input port of an integral type}}
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "s", formal_ordinal = 6 : i64, formal_path = "top.l.s", formal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s29.s, formal_type = !mixed, internal_path = "top.l.s", internal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s30.s, is_ansi = true, is_net = false, node_id = 28 : i64, provenance = 0 : i32}> attributes {sdf_interconnect = #delays} {
          } {
            talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.ns", referenced_symbol = @s2.$root::@s5.top::@s6.top::@s13.ns, semantic_type = !mixed}> {
            }
          }
          // expected-error @+1 {{an SDF interconnect delay needs an input port of an integral type}}
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "r", formal_ordinal = 7 : i64, formal_path = "top.l.r", formal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s31.r, formal_type = !talos.real, internal_path = "top.l.r", internal_symbol = @s2.$root::@s5.top::@s6.top::@s15.l::@s16.load::@s32.r, is_ansi = true, is_net = false, node_id = 30 : i64, provenance = 0 : i32}> attributes {sdf_interconnect = #delays} {
          } {
            talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.nr", referenced_symbol = @s2.$root::@s5.top::@s6.top::@s14.nr, semantic_type = !talos.real}> {
            }
          }
          talos.sv.symbol.instance_body @s16.load <{hierarchical_name = "top.l", name = "load", node_id = 32 : i64}> attributes {simulation.vpi_definition_name = "load", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @s17.a4_8 <{direction = 0 : i32, hierarchical_name = "top.l.a4_8", name = "a4_8", node_id = 33 : i64, semantic_type = !a4_8}> {
            }
            talos.sv.symbol.net @s18.a4_8 <{hierarchical_name = "top.l.a4_8", is_implicit = false, name = "a4_8", net_kind = 1 : i32, node_id = 34 : i64, semantic_type = !a4_8}> {
            }
            talos.sv.symbol.port @s19.a4_100 <{direction = 0 : i32, hierarchical_name = "top.l.a4_100", name = "a4_100", node_id = 35 : i64, semantic_type = !a4_100}> {
            }
            talos.sv.symbol.net @s20.a4_100 <{hierarchical_name = "top.l.a4_100", is_implicit = false, name = "a4_100", net_kind = 1 : i32, node_id = 36 : i64, semantic_type = !a4_100}> {
            }
            talos.sv.symbol.port @s21.a4_200 <{direction = 0 : i32, hierarchical_name = "top.l.a4_200", name = "a4_200", node_id = 37 : i64, semantic_type = !a4_200}> {
            }
            talos.sv.symbol.net @s22.a4_200 <{hierarchical_name = "top.l.a4_200", is_implicit = false, name = "a4_200", net_kind = 1 : i32, node_id = 38 : i64, semantic_type = !a4_200}> {
            }
            talos.sv.symbol.port @s23.a2_8 <{direction = 0 : i32, hierarchical_name = "top.l.a2_8", name = "a2_8", node_id = 39 : i64, semantic_type = !a2_8}> {
            }
            talos.sv.symbol.variable @s24.a2_8 <{hierarchical_name = "top.l.a2_8", lifetime = 1 : i32, name = "a2_8", node_id = 40 : i64, semantic_type = !a2_8}> {
            }
            talos.sv.symbol.port @s25.a2_100 <{direction = 0 : i32, hierarchical_name = "top.l.a2_100", name = "a2_100", node_id = 41 : i64, semantic_type = !a2_100}> {
            }
            talos.sv.symbol.variable @s26.a2_100 <{hierarchical_name = "top.l.a2_100", lifetime = 1 : i32, name = "a2_100", node_id = 42 : i64, semantic_type = !a2_100}> {
            }
            talos.sv.symbol.port @s27.a2_200 <{direction = 0 : i32, hierarchical_name = "top.l.a2_200", name = "a2_200", node_id = 43 : i64, semantic_type = !a2_200}> {
            }
            talos.sv.symbol.variable @s28.a2_200 <{hierarchical_name = "top.l.a2_200", lifetime = 1 : i32, name = "a2_200", node_id = 44 : i64, semantic_type = !a2_200}> {
            }
            talos.sv.symbol.port @s29.s <{direction = 0 : i32, hierarchical_name = "top.l.s", name = "s", node_id = 45 : i64, semantic_type = !mixed}> {
            }
            talos.sv.symbol.variable @s30.s <{hierarchical_name = "top.l.s", lifetime = 1 : i32, name = "s", node_id = 46 : i64, semantic_type = !mixed}> {
            }
            talos.sv.symbol.port @s31.r <{direction = 0 : i32, hierarchical_name = "top.l.r", name = "r", node_id = 47 : i64, semantic_type = !talos.real}> {
            }
            talos.sv.symbol.variable @s32.r <{hierarchical_name = "top.l.r", lifetime = 1 : i32, name = "r", node_id = 48 : i64, semantic_type = !talos.real}> {
            }
          }
        }
      }
    }
  }
}
