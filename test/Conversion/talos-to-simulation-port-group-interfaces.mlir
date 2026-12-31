// RUN: talos-opt %s --talos-sim-prepare=optimize-input-nets=true | FileCheck %s

// A net of an interface belongs to the same group under each of its names, also
// in a modport and in a concatenation of a modport expression (IEEE 1800-2023
// 25.5.4). A concatenation connects all of its nets.

// A concatenation keeps the group test independent of whole-net sharing.
// CHECK-DAG: simulation.net.decl [[W:[0-9]+]] {{.*}}hierarchy "t.m.w"
// CHECK-DAG: simulation.net.decl [[A:[0-9]+]] {{.*}}hierarchy "t.two.a"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.m.u1.pa"
// CHECK-DAG: simulation.port.decl {{.*}}source [[W]] net = true {{.*}}hierarchy "t.m.u1.pw"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.m.u1.pb"
// CHECK-DAG: simulation.port.decl {{.*}}source [[A]] net = true {{.*}}hierarchy "t.d.u2.pa"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.d.u2.pc"
// CHECK-DAG: simulation.port.decl {{.*}}net = false {{.*}}hierarchy "t.u3.pp"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u3.pt"
// CHECK-DAG: simulation.port.decl {{.*}}net = true {{.*}}hierarchy "t.u3.ph"

!l = !talos.integral<1, false, true, 0 : 0, logic>
!l2 = !talos.ranged_packed_array<1 : 0 x !l>
!i = !talos.integral<32, true, false, 31 : 0, int>
!s = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!vi = !talos.virtual_interface<@r::@b::@one, "">

talos.sv.symbol.definition @bus <{definition_kind = 1 : i32, node_id = 0 : i64}> {}
talos.sv.symbol.root @r <{node_id = 1 : i64}> {
  talos.sv.symbol.instance @t <{name = "t", node_id = 2 : i64}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 3 : i64}> {
      talos.sv.symbol.instance @one <{name = "one", node_id = 10 : i64, referenced_symbol = @bus}> {
        talos.sv.symbol.instance_body @b1 <{hierarchical_name = "t.one", name = "bus", node_id = 11 : i64}> attributes {virtual_interface_identity = @r::@b::@one} {
          talos.sv.symbol.net @a1 <{hierarchical_name = "t.one.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !l}> {}
          talos.sv.symbol.net @bn1 <{hierarchical_name = "t.one.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 13 : i64, semantic_type = !l}> {}
          talos.sv.symbol.net @c1 <{hierarchical_name = "t.one.c", is_implicit = false, name = "c", net_kind = 1 : i32, node_id = 14 : i64, semantic_type = !l}> {}
          talos.sv.symbol.modport @mp <{hierarchical_name = "t.one.m", name = "m", node_id = 15 : i64}> {
            talos.sv.symbol.modport_port @ma <{hierarchical_name = "t.one.m.a", name = "a", node_id = 16 : i64, semantic_type = !l}> attributes {direction = 0 : i32} {
              talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "t.one.a", referenced_symbol = @r::@t::@b::@one::@b1::@a1, semantic_type = !l}> {}
            }
            talos.sv.symbol.modport_port @mx <{hierarchical_name = "t.one.m.x", name = "x", node_id = 18 : i64, semantic_type = !l2}> attributes {direction = 0 : i32, modport_explicit_connection} {
              talos.sv.expression.concatenation <{node_id = 19 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "t.one.b", referenced_symbol = @r::@t::@b::@one::@b1::@bn1, semantic_type = !l}> {}
                talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "t.one.c", referenced_symbol = @r::@t::@b::@one::@b1::@c1, semantic_type = !l}> {}
              }
            }
          }
        }
      }
      talos.sv.symbol.instance @two <{name = "two", node_id = 22 : i64, referenced_symbol = @bus}> {
        talos.sv.symbol.instance_body @b2 <{hierarchical_name = "t.two", name = "bus", node_id = 23 : i64}> attributes {virtual_interface_identity = @r::@b::@one} {
          talos.sv.symbol.net @a2 <{hierarchical_name = "t.two.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 24 : i64, semantic_type = !l}> {}
          talos.sv.symbol.net @c2 <{hierarchical_name = "t.two.c", is_implicit = false, name = "c", net_kind = 1 : i32, node_id = 26 : i64, semantic_type = !l}> {}
        }
      }
      // Modport access: %v on i.a keeps pa a net; unrelated w shares W;
      // i.x[1] shares group with one.b -> u.pt -> half (pullup).
      talos.sv.symbol.instance @m <{name = "m", node_id = 34 : i64}> {
        talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 0 : i64, formal_path = "t.m.i", formal_symbol = @r::@t::@b::@m::@mb::@mi, formal_type = !talos.untyped, interface_instance_path = "t.one", interface_instance_symbol = @r::@t::@b::@one, interface_shape = array<i64>, is_ansi = false, is_net = false, node_id = 35 : i64, provenance = 0 : i32, selected_modport = "m"}> {} {
          talos.sv.expression.arbitrary_symbol <{node_id = 36 : i64, referenced_path = "t.one", referenced_symbol = @r::@t::@b::@one, semantic_type = !vi}> {}
        }
        talos.sv.symbol.instance_body @mb <{hierarchical_name = "t.m", name = "mid", node_id = 37 : i64}> {
          talos.sv.symbol.interface_port @mi <{node_id = 38 : i64}> {}
          talos.sv.symbol.net @w <{hierarchical_name = "t.m.w", is_implicit = false, net_kind = 1 : i32, node_id = 45 : i64, semantic_type = !l}> {}
          talos.sv.symbol.instance @u1 <{hierarchical_name = "t.m.u1", name = "u1", node_id = 39 : i64}> {
            talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "t.m.u1.pa", formal_symbol = @r::@t::@b::@m::@mb::@u1::@l1::@p1, formal_type = !l, internal_path = "t.m.u1.pa", internal_symbol = @r::@t::@b::@m::@mb::@u1::@l1::@n1, is_ansi = true, is_net = true, node_id = 40 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
              talos.sv.expression.hierarchical_value <{node_id = 41 : i64, referenced_path = "t.one.m.a", referenced_symbol = @r::@t::@b::@one::@b1::@mp::@ma, semantic_type = !l}> {}
            }
            talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 1 : i64, formal_path = "t.m.u1.pw", formal_symbol = @r::@t::@b::@m::@mb::@u1::@l1::@p2, formal_type = !l, internal_path = "t.m.u1.pw", internal_symbol = @r::@t::@b::@m::@mb::@u1::@l1::@n2, is_ansi = true, is_net = true, node_id = 47 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
              talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "t.m.w", referenced_symbol = @r::@t::@b::@m::@mb::@w, semantic_type = !l}> {}
            }
            talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 2 : i64, formal_path = "t.m.u1.pb", formal_symbol = @r::@t::@b::@m::@mb::@u1::@l1::@p3, formal_type = !l, internal_path = "t.m.u1.pb", internal_symbol = @r::@t::@b::@m::@mb::@u1::@l1::@n3, is_ansi = true, is_net = true, node_id = 53 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
              talos.sv.expression.element_select <{node_id = 54 : i64, semantic_type = !l}> {
                talos.sv.expression.hierarchical_value <{node_id = 55 : i64, referenced_path = "t.one.m.x", referenced_symbol = @r::@t::@b::@one::@b1::@mp::@mx, semantic_type = !l2}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 56 : i64, semantic_type = !i}> {}
              }
            }
            talos.sv.symbol.instance_body @l1 <{hierarchical_name = "t.m.u1", node_id = 42 : i64}> {
              talos.sv.symbol.port @p1 <{direction = 0 : i32, node_id = 43 : i64, semantic_type = !l}> {}
              talos.sv.symbol.net @n1 <{hierarchical_name = "t.m.u1.pa", is_implicit = false, net_kind = 1 : i32, node_id = 44 : i64, semantic_type = !l}> attributes {inferred_input_net} {}
              talos.sv.symbol.port @p2 <{direction = 0 : i32, node_id = 50 : i64, semantic_type = !l}> {}
              talos.sv.symbol.net @n2 <{hierarchical_name = "t.m.u1.pw", is_implicit = false, net_kind = 1 : i32, node_id = 51 : i64, semantic_type = !l}> attributes {inferred_input_net} {}
              talos.sv.symbol.port @p3 <{direction = 0 : i32, node_id = 58 : i64, semantic_type = !l}> {}
              talos.sv.symbol.net @n3 <{hierarchical_name = "t.m.u1.pb", is_implicit = false, net_kind = 1 : i32, node_id = 59 : i64, semantic_type = !l}> attributes {inferred_input_net} {}
            }
          }
          talos.sv.symbol.procedural_block @pm <{hierarchical_name = "t.m", node_id = 60 : i64, procedure_kind = 0 : i32}> {
            talos.sv.statement.expression_statement <{node_id = 61 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 62 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
                talos.sv.expression.string_literal <{constant_value = "%v", node_id = 63 : i64, semantic_type = !s}> {}
                talos.sv.expression.hierarchical_value <{node_id = 64 : i64, referenced_path = "t.one.m.a", referenced_symbol = @r::@t::@b::@one::@b1::@mp::@ma, semantic_type = !l}> {}
              }
            }
          }
        }
      }
      // Direct interface port: force on two.c keeps d.u.pc a net; two.a shares A.
      talos.sv.symbol.instance @d <{name = "d", node_id = 65 : i64}> {
        talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 0 : i64, formal_path = "t.d.i", formal_symbol = @r::@t::@b::@d::@db::@di, formal_type = !talos.untyped, interface_instance_path = "t.two", interface_instance_symbol = @r::@t::@b::@two, interface_shape = array<i64>, is_ansi = false, is_net = false, node_id = 66 : i64, provenance = 0 : i32}> {} {
          talos.sv.expression.arbitrary_symbol <{node_id = 67 : i64, referenced_path = "t.two", referenced_symbol = @r::@t::@b::@two, semantic_type = !vi}> {}
        }
        talos.sv.symbol.instance_body @db <{hierarchical_name = "t.d", name = "direct", node_id = 68 : i64}> {
          talos.sv.symbol.interface_port @di <{node_id = 69 : i64}> {}
          talos.sv.symbol.instance @u2 <{hierarchical_name = "t.d.u2", name = "u2", node_id = 70 : i64}> {
            talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "t.d.u2.pa", formal_symbol = @r::@t::@b::@d::@db::@u2::@l2::@p4, formal_type = !l, internal_path = "t.d.u2.pa", internal_symbol = @r::@t::@b::@d::@db::@u2::@l2::@n4, is_ansi = true, is_net = true, node_id = 71 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
              talos.sv.expression.hierarchical_value <{node_id = 72 : i64, referenced_path = "t.two.a", referenced_symbol = @r::@t::@b::@two::@b2::@a2, semantic_type = !l}> {}
            }
            talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 1 : i64, formal_path = "t.d.u2.pc", formal_symbol = @r::@t::@b::@d::@db::@u2::@l2::@p5, formal_type = !l, internal_path = "t.d.u2.pc", internal_symbol = @r::@t::@b::@d::@db::@u2::@l2::@n5, is_ansi = true, is_net = true, node_id = 77 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
              talos.sv.expression.concatenation <{node_id = 78 : i64, semantic_type = !l}> {
                talos.sv.expression.hierarchical_value <{node_id = 79 : i64, referenced_path = "t.two.c", referenced_symbol = @r::@t::@b::@two::@b2::@c2, semantic_type = !l}> {}
              }
            }
            talos.sv.symbol.instance_body @l2 <{hierarchical_name = "t.d.u2", node_id = 73 : i64}> {
              talos.sv.symbol.port @p4 <{direction = 0 : i32, node_id = 74 : i64, semantic_type = !l}> {}
              talos.sv.symbol.net @n4 <{hierarchical_name = "t.d.u2.pa", is_implicit = false, net_kind = 1 : i32, node_id = 75 : i64, semantic_type = !l}> attributes {inferred_input_net} {}
              talos.sv.symbol.port @p5 <{direction = 0 : i32, node_id = 81 : i64, semantic_type = !l}> {}
              talos.sv.symbol.net @n5 <{hierarchical_name = "t.d.u2.pc", is_implicit = false, net_kind = 1 : i32, node_id = 82 : i64, semantic_type = !l}> attributes {inferred_input_net} {}
            }
          }
          talos.sv.symbol.procedural_block @pd <{hierarchical_name = "t.d", node_id = 83 : i64, procedure_kind = 0 : i32}> {
            talos.sv.statement.procedural_assign <{is_force = true, node_id = 84 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 85 : i64, semantic_type = !l}> {
                talos.sv.expression.hierarchical_value <{node_id = 86 : i64, referenced_path = "t.two.c", referenced_symbol = @r::@t::@b::@two::@b2::@c2, semantic_type = !l}> {}
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 87 : i64, semantic_type = !l}> {}
              }
            }
          }
        }
      }
      // Negative case: plain element select u.pp becomes a value port (net = false).
      // Concatenation {half, one.b} joins pullup(half) with one.b.
      talos.sv.symbol.net @pair <{hierarchical_name = "t.pair", is_implicit = false, net_kind = 1 : i32, node_id = 89 : i64, semantic_type = !l2}> {}
      talos.sv.symbol.net @half <{hierarchical_name = "t.half", is_implicit = false, net_kind = 1 : i32, node_id = 90 : i64, semantic_type = !l}> {}
      talos.sv.symbol.instance @u3 <{hierarchical_name = "t.u3", name = "u3", node_id = 91 : i64}> {
        talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 0 : i64, formal_path = "t.u3.pp", formal_symbol = @r::@t::@b::@u3::@l3::@p6, formal_type = !l, internal_path = "t.u3.pp", internal_symbol = @r::@t::@b::@u3::@l3::@n6, is_ansi = true, is_net = true, node_id = 92 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
          talos.sv.expression.element_select <{node_id = 93 : i64, semantic_type = !l}> {
            talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "t.pair", referenced_symbol = @r::@t::@b::@pair, semantic_type = !l2}> {}
            talos.sv.expression.integer_literal <{constant_value = "0", node_id = 95 : i64, semantic_type = !i}> {}
          }
        }
        talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 1 : i64, formal_path = "t.u3.pt", formal_symbol = @r::@t::@b::@u3::@l3::@p7, formal_type = !l2, internal_path = "t.u3.pt", internal_symbol = @r::@t::@b::@u3::@l3::@n7, is_ansi = true, is_net = true, node_id = 100 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
          talos.sv.expression.concatenation <{node_id = 101 : i64, semantic_type = !l2}> {
            talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "t.half", referenced_symbol = @r::@t::@b::@half, semantic_type = !l}> {}
            talos.sv.expression.hierarchical_value <{node_id = 103 : i64, referenced_path = "t.one.b", referenced_symbol = @r::@t::@b::@one::@b1::@bn1, semantic_type = !l}> {}
          }
        }
        talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_ordinal = 2 : i64, formal_path = "t.u3.ph", formal_symbol = @r::@t::@b::@u3::@l3::@p8, formal_type = !l, internal_path = "t.u3.ph", internal_symbol = @r::@t::@b::@u3::@l3::@n8, is_ansi = true, is_net = true, node_id = 108 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {} {
          talos.sv.expression.concatenation <{node_id = 109 : i64, semantic_type = !l}> {
            talos.sv.expression.named_value <{node_id = 110 : i64, referenced_path = "t.half", referenced_symbol = @r::@t::@b::@half, semantic_type = !l}> {}
          }
        }
        talos.sv.symbol.instance_body @l3 <{hierarchical_name = "t.u3", node_id = 96 : i64}> {
          talos.sv.symbol.port @p6 <{direction = 0 : i32, node_id = 97 : i64, semantic_type = !l}> {}
          talos.sv.symbol.net @n6 <{hierarchical_name = "t.u3.pp", is_implicit = false, net_kind = 1 : i32, node_id = 98 : i64, semantic_type = !l}> attributes {inferred_input_net} {}
          talos.sv.symbol.port @p7 <{direction = 0 : i32, node_id = 105 : i64, semantic_type = !l2}> {}
          talos.sv.symbol.net @n7 <{hierarchical_name = "t.u3.pt", is_implicit = false, net_kind = 1 : i32, node_id = 106 : i64, semantic_type = !l2}> attributes {inferred_input_net} {}
          talos.sv.symbol.port @p8 <{direction = 0 : i32, node_id = 112 : i64, semantic_type = !l}> {}
          talos.sv.symbol.net @n8 <{hierarchical_name = "t.u3.ph", is_implicit = false, net_kind = 1 : i32, node_id = 113 : i64, semantic_type = !l}> attributes {inferred_input_net} {}
        }
      }
      talos.sv.symbol.primitive_instance @pu <{hierarchical_name = "t", node_id = 114 : i64}> attributes {primitive_name = "pullup"} {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 115 : i64, semantic_type = !l}> {
          talos.sv.expression.named_value <{node_id = 116 : i64, referenced_path = "t.half", referenced_symbol = @r::@t::@b::@half, semantic_type = !l}> {}
          talos.sv.expression.empty_argument <{node_id = 117 : i64, semantic_type = !l}> {}
        }
      }
    }
  }
}
