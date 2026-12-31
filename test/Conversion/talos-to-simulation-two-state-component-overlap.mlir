// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Connected-component overlap detection for --two-state (IEEE 1800-2023 6.6.1,
// 23.3.3.7, 28.8): two bits of one net meeting through a switch (tran,
// tranif1, nmos) or a repeated wand port connection ({b, b}) require high-z
// strength banks; non-overlapping connected bits (c.w) do not. Covers widths
// 1, <=64 (2b), 65..128 (80b), >128 (144b), packed struct/union, unpacked array.

// CHECK-LABEL: simulation.design
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.s" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.s" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.v80" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.v80" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.v144" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.v144" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.ps" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.ps" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.pu" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.pu" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.ua" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.ua" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.d.w" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "t.d.w" {{.*}}simulation.strength_bank = 1
// CHECK-NOT: hierarchy "t.c.w" {{.*}}simulation.strength_bank

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l2 = !talos.ranged_packed_array<1 : 0 x !l1>
!l80 = !talos.ranged_packed_array<79 : 0 x !l1>
!l144 = !talos.ranged_packed_array<143 : 0 x !l1>
!ps = !talos.source_aggregate<"ps", true, false, false, false, false, false, 2, 2, 2, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, type = !l1}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l1}]>
!pu = !talos.source_aggregate<"pu", true, true, false, false, false, false, 2, 2, 2, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !l2}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l2}]>
!ua = !talos.ranged_unpacked_array<0 : 1 x !l1>

module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{name = "t", node_id = 3 : i64}> {
        talos.sv.symbol.variable @en <{lifetime = 1 : i32, name = "en", node_id = 4 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.net @s <{hierarchical_name = "t.s", is_implicit = false, net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !l2}> {}
        talos.sv.symbol.net @v80 <{hierarchical_name = "t.v80", is_implicit = false, net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !l80}> {}
        talos.sv.symbol.net @v144 <{hierarchical_name = "t.v144", is_implicit = false, net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !l144}> {}
        talos.sv.symbol.net @ps <{hierarchical_name = "t.ps", is_implicit = false, net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !ps}> {}
        talos.sv.symbol.net @pu <{hierarchical_name = "t.pu", is_implicit = false, net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !pu}> {}
        talos.sv.symbol.net @ua <{hierarchical_name = "t.ua", is_implicit = false, net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !ua}> {}
        talos.sv.symbol.net @w1 <{hierarchical_name = "t.w1", is_implicit = false, net_kind = 2 : i32, node_id = 11 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @nb <{hierarchical_name = "t.nb", is_implicit = false, net_kind = 2 : i32, node_id = 12 : i64, semantic_type = !l2}> {}

        // Switches: tran (2b, ps, pu, ua), tranif1 (80b), nmos (144b).
        talos.sv.symbol.primitive_instance @sw_s <{node_id = 20 : i64}> attributes {primitive_name = "tran"} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 22 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "t.s", referenced_symbol = @r::@t::@b::@s, semantic_type = !l2}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 24 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 25 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 26 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 27 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "t.s", referenced_symbol = @r::@t::@b::@s, semantic_type = !l2}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 29 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 30 : i64, semantic_type = !l1}> {}
          }
        }
        talos.sv.symbol.primitive_instance @sw80 <{name = "sw80", node_id = 31 : i64}> attributes {primitive_name = "tranif1"} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "t.v80", referenced_symbol = @r::@t::@b::@v80, semantic_type = !l80}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 35 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 36 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 38 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "t.v80", referenced_symbol = @r::@t::@b::@v80, semantic_type = !l80}> {}
              talos.sv.expression.integer_literal <{constant_value = "70", node_id = 40 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 41 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "t.en", referenced_symbol = @r::@t::@b::@en, semantic_type = !b1}> {}
        }
        talos.sv.symbol.primitive_instance @sw144 <{name = "sw144", node_id = 43 : i64}> attributes {primitive_name = "nmos"} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 44 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 45 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "t.v144", referenced_symbol = @r::@t::@b::@v144, semantic_type = !l144}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 47 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 48 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.element_select <{node_id = 49 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "t.v144", referenced_symbol = @r::@t::@b::@v144, semantic_type = !l144}> {}
            talos.sv.expression.integer_literal <{constant_value = "135", node_id = 51 : i64, semantic_type = !i32}> {}
          }
          talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "t.en", referenced_symbol = @r::@t::@b::@en, semantic_type = !b1}> {}
        }
        talos.sv.symbol.primitive_instance @swps <{node_id = 53 : i64}> attributes {primitive_name = "tran"} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 54 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 55 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "t.ps", referenced_symbol = @r::@t::@b::@ps, semantic_type = !ps}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 57 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 58 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 59 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 60 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "t.ps", referenced_symbol = @r::@t::@b::@ps, semantic_type = !ps}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 62 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 63 : i64, semantic_type = !l1}> {}
          }
        }
        talos.sv.symbol.primitive_instance @swpu <{node_id = 64 : i64}> attributes {primitive_name = "tran"} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 65 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 66 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "t.pu", referenced_symbol = @r::@t::@b::@pu, semantic_type = !pu}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 68 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 69 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 70 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 71 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "t.pu", referenced_symbol = @r::@t::@b::@pu, semantic_type = !pu}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 73 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 74 : i64, semantic_type = !l1}> {}
          }
        }
        talos.sv.symbol.primitive_instance @swua <{node_id = 75 : i64}> attributes {primitive_name = "tran"} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 76 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 77 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 78 : i64, referenced_path = "t.ua", referenced_symbol = @r::@t::@b::@ua, semantic_type = !ua}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 79 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 80 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 81 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 82 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "t.ua", referenced_symbol = @r::@t::@b::@ua, semantic_type = !ua}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 84 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 85 : i64, semantic_type = !l1}> {}
          }
        }

        // Single drivers with z masks on switched nets.
        talos.sv.symbol.continuous_assign @cs <{hierarchical_name = "t", node_id = 90 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 91 : i64, semantic_type = !l2}> {
            talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "t.s", referenced_symbol = @r::@t::@b::@s, semantic_type = !l2}> {}
            talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 93 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
          }
        }
        talos.sv.symbol.continuous_assign @c80 <{hierarchical_name = "t", node_id = 94 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 95 : i64, semantic_type = !l80}> {
            talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "t.v80", referenced_symbol = @r::@t::@b::@v80, semantic_type = !l80}> {}
            talos.sv.expression.integer_literal <{constant_value = "80'h0", node_id = 97 : i64, semantic_type = !l80}> attributes {two_state_pattern = "80'h0000000000000000000z"} {}
          }
        }
        talos.sv.symbol.continuous_assign @c144 <{hierarchical_name = "t", node_id = 98 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 99 : i64, semantic_type = !l144}> {
            talos.sv.expression.named_value <{node_id = 100 : i64, referenced_path = "t.v144", referenced_symbol = @r::@t::@b::@v144, semantic_type = !l144}> {}
            talos.sv.expression.integer_literal <{constant_value = "144'h0", node_id = 101 : i64, semantic_type = !l144}> attributes {two_state_pattern = "144'h00000000000000000000000000000000000z"} {}
          }
        }
        talos.sv.symbol.continuous_assign @cps <{hierarchical_name = "t", node_id = 102 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 103 : i64, semantic_type = !ps}> {
            talos.sv.expression.named_value <{node_id = 104 : i64, referenced_path = "t.ps", referenced_symbol = @r::@t::@b::@ps, semantic_type = !ps}> {}
            talos.sv.expression.conversion <{node_id = 105 : i64, semantic_type = !ps}> {
              talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 106 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @cpu <{hierarchical_name = "t", node_id = 107 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 108 : i64, semantic_type = !pu}> {
            talos.sv.expression.named_value <{node_id = 109 : i64, referenced_path = "t.pu", referenced_symbol = @r::@t::@b::@pu, semantic_type = !pu}> {}
            talos.sv.expression.conversion <{node_id = 110 : i64, semantic_type = !pu}> {
              talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 111 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @cua0 <{hierarchical_name = "t", node_id = 112 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 113 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 114 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 115 : i64, referenced_path = "t.ua", referenced_symbol = @r::@t::@b::@ua, semantic_type = !ua}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 116 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 117 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'bz"} {}
          }
        }
        talos.sv.symbol.continuous_assign @cua1 <{hierarchical_name = "t", node_id = 118 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 119 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 120 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 121 : i64, referenced_path = "t.ua", referenced_symbol = @r::@t::@b::@ua, semantic_type = !ua}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 122 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 123 : i64, semantic_type = !l1}> {}
          }
        }

        // Repeated wand inout port {w1, w1} vs non-overlapping wand port nb.
        talos.sv.symbol.instance @d <{node_id = 130 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 0 : i64, formal_path = "t.d.w", formal_symbol = @r::@t::@b::@d::@db::@pw1, formal_type = !l2, internal_path = "t.d.w", is_ansi = true, is_net = true, node_id = 131 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 132 : i64, semantic_type = !l2}> {
              talos.sv.expression.concatenation <{node_id = 133 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "t.w1", referenced_symbol = @r::@t::@b::@w1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 135 : i64, referenced_path = "t.w1", referenced_symbol = @r::@t::@b::@w1, semantic_type = !l1}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 136 : i64, semantic_type = !l2}> {}
            }
          }
          talos.sv.symbol.instance_body @db <{name = "drv", node_id = 137 : i64}> {
            talos.sv.symbol.port @pw1 <{direction = 2 : i32, node_id = 138 : i64}> {}
            talos.sv.symbol.net @dw <{hierarchical_name = "t.d.w", is_implicit = false, net_kind = 2 : i32, node_id = 139 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.continuous_assign @cd <{hierarchical_name = "t.d", node_id = 140 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 141 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 142 : i64, referenced_path = "t.d.w", referenced_symbol = @r::@t::@b::@d::@db::@dw, semantic_type = !l2}> {}
                talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 143 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
              }
            }
          }
        }
        talos.sv.symbol.instance @c <{node_id = 150 : i64}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_ordinal = 0 : i64, formal_path = "t.c.w", formal_symbol = @r::@t::@b::@c::@cb::@pw2, formal_type = !l2, internal_path = "t.c.w", is_ansi = true, is_net = true, node_id = 151 : i64, provenance = 0 : i32}> {} {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 152 : i64, semantic_type = !l2}> {
              talos.sv.expression.named_value <{node_id = 153 : i64, referenced_path = "t.nb", referenced_symbol = @r::@t::@b::@nb, semantic_type = !l2}> {}
              talos.sv.expression.empty_argument <{node_id = 154 : i64, semantic_type = !l2}> {}
            }
          }
          talos.sv.symbol.instance_body @cb <{name = "drv", node_id = 155 : i64}> {
            talos.sv.symbol.port @pw2 <{direction = 2 : i32, node_id = 156 : i64}> {}
            talos.sv.symbol.net @cw <{hierarchical_name = "t.c.w", is_implicit = false, net_kind = 2 : i32, node_id = 157 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.continuous_assign @cc <{hierarchical_name = "t.c", node_id = 158 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 159 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 160 : i64, referenced_path = "t.c.w", referenced_symbol = @r::@t::@b::@c::@cb::@cw, semantic_type = !l2}> {}
                talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 161 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
              }
            }
          }
        }
      }
    }
  }
}
