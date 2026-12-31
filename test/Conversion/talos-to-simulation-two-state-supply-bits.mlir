// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Per-bit supply dominance for --two-state (IEEE 1800-2023 6.6.4, 23.3.3.7):
// partial supply ports ({supply1, wire}) keep 2 strength banks across widths
// <=64 (2b), 65..128 (80b), >128 (144b), packed struct, and packed union; full
// supply ports ({supply1, supply0}) and full-width 80b/144b supply1 omit them.

// CHECK-LABEL: simulation.design
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.c.pm" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.c.pm" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.c.p80" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.c.p80" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.c.p144" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.c.p144" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.c.pps" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.c.pps" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.c.ppu" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.c.ppu" {{.*}}simulation.strength_bank = 1
// CHECK-NOT: hierarchy "t.c.pfull" {{.*}}simulation.strength_bank
// CHECK-NOT: hierarchy "t.s80" {{.*}}simulation.strength_bank
// CHECK-NOT: hierarchy "t.s144" {{.*}}simulation.strength_bank

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!l2 = !talos.ranged_packed_array<1 : 0 x !l1>
!l79 = !talos.ranged_packed_array<78 : 0 x !l1>
!l80 = !talos.ranged_packed_array<79 : 0 x !l1>
!l143 = !talos.ranged_packed_array<142 : 0 x !l1>
!l144 = !talos.ranged_packed_array<143 : 0 x !l1>
!ps = !talos.source_aggregate<"ps", true, false, false, false, false, false, 2, 2, 2, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, type = !l1}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l1}]>
!pu = !talos.source_aggregate<"pu", true, true, false, false, false, false, 2, 2, 2, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !l2}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l2}]>

module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{name = "t", node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 3 : i64}> {
        talos.sv.symbol.variable @e <{hierarchical_name = "t.e", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.net @s1 <{hierarchical_name = "t.s1", is_implicit = false, net_kind = 11 : i32, node_id = 5 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @s0 <{hierarchical_name = "t.s0", is_implicit = false, net_kind = 10 : i32, node_id = 6 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @a <{hierarchical_name = "t.a", is_implicit = false, net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @a79 <{hierarchical_name = "t.a79", is_implicit = false, net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !l79}> {}
        talos.sv.symbol.net @a143 <{hierarchical_name = "t.a143", is_implicit = false, net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !l143}> {}
        talos.sv.symbol.net @s80 <{hierarchical_name = "t.s80", is_implicit = false, net_kind = 11 : i32, node_id = 10 : i64, semantic_type = !l80}> {}
        talos.sv.symbol.net @s144 <{hierarchical_name = "t.s144", is_implicit = false, net_kind = 11 : i32, node_id = 11 : i64, semantic_type = !l144}> {}
        // One child with 5 partial supply ports (2b, 80b, 144b, packed struct/union)
        // and 1 full supply port {s1, s0}.
        talos.sv.symbol.instance @c <{name = "c", node_id = 30 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 0 : i64, formal_path = "t.c.pm", formal_symbol = @r::@t::@b::@c::@cb::@p1, formal_type = !l2, internal_path = "t.c.pm", internal_symbol = @r::@t::@b::@c::@cb::@n1, is_ansi = true, is_net = true, node_id = 31 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !l2}> {
              talos.sv.expression.concatenation <{node_id = 33 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "t.s1", referenced_symbol = @r::@t::@b::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !l1}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 36 : i64, semantic_type = !l2}> {}
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 1 : i64, formal_path = "t.c.p80", formal_symbol = @r::@t::@b::@c::@cb::@p3, formal_type = !l80, internal_path = "t.c.p80", internal_symbol = @r::@t::@b::@c::@cb::@n3, is_ansi = true, is_net = true, node_id = 91 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 92 : i64, semantic_type = !l80}> {
              talos.sv.expression.concatenation <{node_id = 93 : i64, semantic_type = !l80}> {
                talos.sv.expression.named_value <{node_id = 94 : i64, referenced_path = "t.s1", referenced_symbol = @r::@t::@b::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 95 : i64, referenced_path = "t.a79", referenced_symbol = @r::@t::@b::@a79, semantic_type = !l79}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 96 : i64, semantic_type = !l80}> {}
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 2 : i64, formal_path = "t.c.p144", formal_symbol = @r::@t::@b::@c::@cb::@p4, formal_type = !l144, internal_path = "t.c.p144", internal_symbol = @r::@t::@b::@c::@cb::@n4, is_ansi = true, is_net = true, node_id = 111 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 112 : i64, semantic_type = !l144}> {
              talos.sv.expression.concatenation <{node_id = 113 : i64, semantic_type = !l144}> {
                talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "t.s1", referenced_symbol = @r::@t::@b::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "t.a143", referenced_symbol = @r::@t::@b::@a143, semantic_type = !l143}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 116 : i64, semantic_type = !l144}> {}
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 3 : i64, formal_path = "t.c.pps", formal_symbol = @r::@t::@b::@c::@cb::@p5, formal_type = !ps, internal_path = "t.c.pps", internal_symbol = @r::@t::@b::@c::@cb::@n5, is_ansi = true, is_net = true, node_id = 131 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 132 : i64, semantic_type = !ps}> {
              talos.sv.expression.concatenation <{node_id = 133 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "t.s1", referenced_symbol = @r::@t::@b::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 135 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !l1}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 136 : i64, semantic_type = !ps}> {}
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 4 : i64, formal_path = "t.c.ppu", formal_symbol = @r::@t::@b::@c::@cb::@p6, formal_type = !pu, internal_path = "t.c.ppu", internal_symbol = @r::@t::@b::@c::@cb::@n6, is_ansi = true, is_net = true, node_id = 151 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 152 : i64, semantic_type = !pu}> {
              talos.sv.expression.concatenation <{node_id = 153 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 154 : i64, referenced_path = "t.s1", referenced_symbol = @r::@t::@b::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 155 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !l1}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 156 : i64, semantic_type = !pu}> {}
            }
          }
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 5 : i64, formal_path = "t.c.pfull", formal_symbol = @r::@t::@b::@c::@cb::@p2, formal_type = !l2, internal_path = "t.c.pfull", internal_symbol = @r::@t::@b::@c::@cb::@n2, is_ansi = true, is_net = true, node_id = 61 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 62 : i64, semantic_type = !l2}> {
              talos.sv.expression.concatenation <{node_id = 63 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "t.s1", referenced_symbol = @r::@t::@b::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "t.s0", referenced_symbol = @r::@t::@b::@s0, semantic_type = !l1}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 66 : i64, semantic_type = !l2}> {}
            }
          }
          talos.sv.symbol.instance_body @cb <{hierarchical_name = "t.c", node_id = 37 : i64}> {
            talos.sv.symbol.port @p1 <{direction = 2 : i32, node_id = 38 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.net @n1 <{hierarchical_name = "t.c.pm", is_implicit = false, net_kind = 1 : i32, node_id = 39 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.port @p3 <{direction = 2 : i32, node_id = 98 : i64, semantic_type = !l80}> {}
            talos.sv.symbol.net @n3 <{hierarchical_name = "t.c.p80", is_implicit = false, net_kind = 1 : i32, node_id = 99 : i64, semantic_type = !l80}> {}
            talos.sv.symbol.port @p4 <{direction = 2 : i32, node_id = 118 : i64, semantic_type = !l144}> {}
            talos.sv.symbol.net @n4 <{hierarchical_name = "t.c.p144", is_implicit = false, net_kind = 1 : i32, node_id = 119 : i64, semantic_type = !l144}> {}
            talos.sv.symbol.port @p5 <{direction = 2 : i32, node_id = 138 : i64, semantic_type = !ps}> {}
            talos.sv.symbol.net @n5 <{hierarchical_name = "t.c.pps", is_implicit = false, net_kind = 1 : i32, node_id = 139 : i64, semantic_type = !ps}> {}
            talos.sv.symbol.port @p6 <{direction = 2 : i32, node_id = 158 : i64, semantic_type = !pu}> {}
            talos.sv.symbol.net @n6 <{hierarchical_name = "t.c.ppu", is_implicit = false, net_kind = 1 : i32, node_id = 159 : i64, semantic_type = !pu}> {}
            talos.sv.symbol.port @p2 <{direction = 2 : i32, node_id = 68 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.net @n2 <{hierarchical_name = "t.c.pfull", is_implicit = false, net_kind = 1 : i32, node_id = 69 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.continuous_assign @cms <{hierarchical_name = "t.c", node_id = 40 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "t.c.pm", referenced_symbol = @r::@t::@b::@c::@cb::@n1, semantic_type = !l2}> {}
                talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 43 : i64, semantic_type = !l2}> {
                  talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !b1}> {}
                  talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 45 : i64, semantic_type = !l2}> {}
                  talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 46 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'bzz"} {}
                }
              }
            }
            talos.sv.symbol.continuous_assign @cmw <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "t.c", node_id = 47 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 48 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "t.c.pm", referenced_symbol = @r::@t::@b::@c::@cb::@n1, semantic_type = !l2}> {}
                talos.sv.expression.integer_literal <{constant_value = "2'b11", node_id = 50 : i64, semantic_type = !l2}> {}
              }
            }
            talos.sv.symbol.continuous_assign @c80s <{hierarchical_name = "t.c", node_id = 100 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 101 : i64, semantic_type = !l80}> {
                talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "t.c.p80", referenced_symbol = @r::@t::@b::@c::@cb::@n3, semantic_type = !l80}> {}
                talos.sv.expression.integer_literal <{constant_value = "80'h0", node_id = 103 : i64, semantic_type = !l80}> attributes {two_state_pattern = "80'hzzzzzzzzzzzzzzzzzzzz"} {}
              }
            }
            talos.sv.symbol.continuous_assign @c80w <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "t.c", node_id = 104 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 105 : i64, semantic_type = !l80}> {
                talos.sv.expression.named_value <{node_id = 106 : i64, referenced_path = "t.c.p80", referenced_symbol = @r::@t::@b::@c::@cb::@n3, semantic_type = !l80}> {}
                talos.sv.expression.integer_literal <{constant_value = "80'h1", node_id = 107 : i64, semantic_type = !l80}> {}
              }
            }
            talos.sv.symbol.continuous_assign @c144s <{hierarchical_name = "t.c", node_id = 120 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 121 : i64, semantic_type = !l144}> {
                talos.sv.expression.named_value <{node_id = 122 : i64, referenced_path = "t.c.p144", referenced_symbol = @r::@t::@b::@c::@cb::@n4, semantic_type = !l144}> {}
                talos.sv.expression.integer_literal <{constant_value = "144'h0", node_id = 123 : i64, semantic_type = !l144}> attributes {two_state_pattern = "144'hzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"} {}
              }
            }
            talos.sv.symbol.continuous_assign @c144w <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "t.c", node_id = 124 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 125 : i64, semantic_type = !l144}> {
                talos.sv.expression.named_value <{node_id = 126 : i64, referenced_path = "t.c.p144", referenced_symbol = @r::@t::@b::@c::@cb::@n4, semantic_type = !l144}> {}
                talos.sv.expression.integer_literal <{constant_value = "144'h1", node_id = 127 : i64, semantic_type = !l144}> {}
              }
            }
            talos.sv.symbol.continuous_assign @cpss <{hierarchical_name = "t.c", node_id = 140 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 141 : i64, semantic_type = !ps}> {
                talos.sv.expression.named_value <{node_id = 142 : i64, referenced_path = "t.c.pps", referenced_symbol = @r::@t::@b::@c::@cb::@n5, semantic_type = !ps}> {}
                talos.sv.expression.conversion <{node_id = 143 : i64, semantic_type = !ps}> {
                  talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 144 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'bzz"} {}
                }
              }
            }
            talos.sv.symbol.continuous_assign @cpsw <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "t.c", node_id = 145 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 146 : i64, semantic_type = !ps}> {
                talos.sv.expression.named_value <{node_id = 147 : i64, referenced_path = "t.c.pps", referenced_symbol = @r::@t::@b::@c::@cb::@n5, semantic_type = !ps}> {}
                talos.sv.expression.conversion <{node_id = 148 : i64, semantic_type = !ps}> {
                  talos.sv.expression.integer_literal <{constant_value = "2'b11", node_id = 149 : i64, semantic_type = !l2}> {}
                }
              }
            }
            talos.sv.symbol.continuous_assign @cpus <{hierarchical_name = "t.c", node_id = 160 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 161 : i64, semantic_type = !pu}> {
                talos.sv.expression.named_value <{node_id = 162 : i64, referenced_path = "t.c.ppu", referenced_symbol = @r::@t::@b::@c::@cb::@n6, semantic_type = !pu}> {}
                talos.sv.expression.conversion <{node_id = 163 : i64, semantic_type = !pu}> {
                  talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 164 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'bzz"} {}
                }
              }
            }
            talos.sv.symbol.continuous_assign @cpuw <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "t.c", node_id = 165 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 166 : i64, semantic_type = !pu}> {
                talos.sv.expression.named_value <{node_id = 167 : i64, referenced_path = "t.c.ppu", referenced_symbol = @r::@t::@b::@c::@cb::@n6, semantic_type = !pu}> {}
                talos.sv.expression.conversion <{node_id = 168 : i64, semantic_type = !pu}> {
                  talos.sv.expression.integer_literal <{constant_value = "2'b11", node_id = 169 : i64, semantic_type = !l2}> {}
                }
              }
            }
            talos.sv.symbol.continuous_assign @cfs <{hierarchical_name = "t.c", node_id = 70 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 71 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "t.c.pfull", referenced_symbol = @r::@t::@b::@c::@cb::@n2, semantic_type = !l2}> {}
                talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 76 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'bzz"} {}
              }
            }
            talos.sv.symbol.continuous_assign @cfw <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "t.c", node_id = 77 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 78 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "t.c.pfull", referenced_symbol = @r::@t::@b::@c::@cb::@n2, semantic_type = !l2}> {}
                talos.sv.expression.integer_literal <{constant_value = "2'b11", node_id = 80 : i64, semantic_type = !l2}> {}
              }
            }
          }
        }
        // Full-width 80b/144b direct supply1 nets: omit strength banks.
        talos.sv.symbol.continuous_assign @ds80 <{hierarchical_name = "t", node_id = 12 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 13 : i64, semantic_type = !l80}> {
            talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "t.s80", referenced_symbol = @r::@t::@b::@s80, semantic_type = !l80}> {}
            talos.sv.expression.integer_literal <{constant_value = "80'h0", node_id = 15 : i64, semantic_type = !l80}> attributes {two_state_pattern = "80'hzzzzzzzzzzzzzzzzzzzz"} {}
          }
        }
        talos.sv.symbol.continuous_assign @ds80w <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "t", node_id = 16 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !l80}> {
            talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "t.s80", referenced_symbol = @r::@t::@b::@s80, semantic_type = !l80}> {}
            talos.sv.expression.integer_literal <{constant_value = "80'h1", node_id = 19 : i64, semantic_type = !l80}> {}
          }
        }
        talos.sv.symbol.continuous_assign @ds144 <{hierarchical_name = "t", node_id = 20 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !l144}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "t.s144", referenced_symbol = @r::@t::@b::@s144, semantic_type = !l144}> {}
            talos.sv.expression.integer_literal <{constant_value = "144'h0", node_id = 23 : i64, semantic_type = !l144}> attributes {two_state_pattern = "144'hzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"} {}
          }
        }
        talos.sv.symbol.continuous_assign @ds144w <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "t", node_id = 24 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !l144}> {
            talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "t.s144", referenced_symbol = @r::@t::@b::@s144, semantic_type = !l144}> {}
            talos.sv.expression.integer_literal <{constant_value = "144'h1", node_id = 27 : i64, semantic_type = !l144}> {}
          }
        }
      }
    }
  }
}
