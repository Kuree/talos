// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Per-bit supply dominance for --two-state (IEEE 1800-2023 6.6.4, 23.3.3.7):
// a supply net dominates only the bits statically connected to it. When part of
// a mixed-strength port connects to supply1 and another part connects to a
// plain wire, the port's drivers keep exact high-z strength banks. When every
// driven bit connects to supply0/supply1 without competing supply drivers,
// strength banks are omitted. Covers scalar/packed (<=64, >64, >128b), packed
// struct/union, and unpacked array ports.

// 1. Partial supply port {supply1, wire} keeps 2 strength banks; full supply
// port {supply1, supply0} omits them.
// CHECK-LABEL: simulation.design
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.m.p" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.m.p" {{.*}}simulation.strength_bank = 1
// CHECK-NOT: hierarchy "top.full.p" {{.*}}simulation.strength_bank

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!l2 = !talos.ranged_packed_array<1 : 0 x !l1>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Child <{definition_kind = 0 : i32, hierarchical_name = "child", name = "child", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 6 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.net @s1 <{hierarchical_name = "top.s1", is_implicit = false, name = "s1", net_kind = 11 : i32, node_id = 7 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @s0 <{hierarchical_name = "top.s0", is_implicit = false, name = "s0", net_kind = 10 : i32, node_id = 8 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !l1}> {}
        // Partial supply: child m({s1, a})
        talos.sv.symbol.instance @m <{hierarchical_name = "top.m", is_uninstantiated = false, name = "m", node_id = 10 : i64, referenced_path = "child", referenced_symbol = @Child}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.m.p", formal_symbol = @root::@top::@body::@m::@mb::@pp, formal_type = !l2, internal_path = "top.m.p", internal_symbol = @root::@top::@body::@m::@mb::@p, is_ansi = true, is_net = true, node_id = 11 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !l2}> {
              talos.sv.expression.concatenation <{node_id = 13 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.s1", referenced_symbol = @root::@top::@body::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !l1}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 16 : i64, semantic_type = !l2}> {}
            }
          }
          talos.sv.symbol.instance_body @mb <{hierarchical_name = "top.m", name = "child", node_id = 17 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @pp <{direction = 2 : i32, hierarchical_name = "top.m.p", name = "p", node_id = 18 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "top.m.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 19 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.continuous_assign @cstrong <{hierarchical_name = "top.m", node_id = 20 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.m.p", referenced_symbol = @root::@top::@body::@m::@mb::@p, semantic_type = !l2}> {}
                talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 23 : i64, semantic_type = !l2}> {
                  talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !b1}> {}
                  talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 25 : i64, semantic_type = !l2}> {}
                  talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 26 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'bzz"} {}
                }
              }
            }
            talos.sv.symbol.continuous_assign @cweak <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "top.m", node_id = 27 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.m.p", referenced_symbol = @root::@top::@body::@m::@mb::@p, semantic_type = !l2}> {}
                talos.sv.expression.integer_literal <{constant_value = "2'b11", node_id = 30 : i64, semantic_type = !l2}> {}
              }
            }
          }
        }
        // Full supply: child full({s1, s0})
        talos.sv.symbol.instance @full <{hierarchical_name = "top.full", is_uninstantiated = false, name = "full", node_id = 40 : i64, referenced_path = "child", referenced_symbol = @Child}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.full.p", formal_symbol = @root::@top::@body::@full::@fb::@pp, formal_type = !l2, internal_path = "top.full.p", internal_symbol = @root::@top::@body::@full::@fb::@p, is_ansi = true, is_net = true, node_id = 41 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !l2}> {
              talos.sv.expression.concatenation <{node_id = 43 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.s1", referenced_symbol = @root::@top::@body::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.s0", referenced_symbol = @root::@top::@body::@s0, semantic_type = !l1}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 46 : i64, semantic_type = !l2}> {}
            }
          }
          talos.sv.symbol.instance_body @fb <{hierarchical_name = "top.full", name = "child", node_id = 47 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @pp <{direction = 2 : i32, hierarchical_name = "top.full.p", name = "p", node_id = 48 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "top.full.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 49 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.continuous_assign @cstrong <{hierarchical_name = "top.full", node_id = 50 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.full.p", referenced_symbol = @root::@top::@body::@full::@fb::@p, semantic_type = !l2}> {}
                talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 53 : i64, semantic_type = !l2}> {
                  talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !b1}> {}
                  talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 55 : i64, semantic_type = !l2}> {}
                  talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 56 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'bzz"} {}
                }
              }
            }
            talos.sv.symbol.continuous_assign @cweak <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "top.full", node_id = 57 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 58 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.full.p", referenced_symbol = @root::@top::@body::@full::@fb::@p, semantic_type = !l2}> {}
                talos.sv.expression.integer_literal <{constant_value = "2'b11", node_id = 60 : i64, semantic_type = !l2}> {}
              }
            }
          }
        }
      }
    }
  }
}

// -----

// 2. Type coverage: >64b (80b), >128b (144b), packed struct, and packed union
// partial supply ports keep 2 strength banks; full-width 80b/144b supply1 omit.
// CHECK-LABEL: simulation.design
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.w80.p" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.w80.p" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.w144.p" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.w144.p" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.wps.p" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.wps.p" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.wpu.p" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.wpu.p" {{.*}}simulation.strength_bank = 1
// CHECK-NOT: hierarchy "top.s80" {{.*}}simulation.strength_bank
// CHECK-NOT: hierarchy "top.s144" {{.*}}simulation.strength_bank

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!l2 = !talos.ranged_packed_array<1 : 0 x !l1>
!l79 = !talos.ranged_packed_array<78 : 0 x !l1>
!l80 = !talos.ranged_packed_array<79 : 0 x !l1>
!l143 = !talos.ranged_packed_array<142 : 0 x !l1>
!l144 = !talos.ranged_packed_array<143 : 0 x !l1>
!ps = !talos.source_aggregate<"ps_t", true, false, false, false, false, false, 2, 2, 2, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, type = !l1}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l1}]>
!pu = !talos.source_aggregate<"pu_t", true, true, false, false, false, false, 2, 2, 2, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !l2}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l2}]>
module attributes {native.two_state} {
  talos.sv.symbol.definition @C80 <{definition_kind = 0 : i32, hierarchical_name = "c80", name = "c80", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @C144 <{definition_kind = 0 : i32, hierarchical_name = "c144", name = "c144", node_id = 1 : i64}> {}
  talos.sv.symbol.definition @CPS <{definition_kind = 0 : i32, hierarchical_name = "cps", name = "cps", node_id = 2 : i64}> {}
  talos.sv.symbol.definition @CPU <{definition_kind = 0 : i32, hierarchical_name = "cpu", name = "cpu", node_id = 3 : i64}> {}
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 4 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 5 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 6 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 7 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 9 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.net @s1 <{hierarchical_name = "top.s1", is_implicit = false, name = "s1", net_kind = 11 : i32, node_id = 10 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @a1 <{hierarchical_name = "top.a1", is_implicit = false, name = "a1", net_kind = 1 : i32, node_id = 11 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @a79 <{hierarchical_name = "top.a79", is_implicit = false, name = "a79", net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !l79}> {}
        talos.sv.symbol.net @a143 <{hierarchical_name = "top.a143", is_implicit = false, name = "a143", net_kind = 1 : i32, node_id = 13 : i64, semantic_type = !l143}> {}
        talos.sv.symbol.net @s80 <{hierarchical_name = "top.s80", is_implicit = false, name = "s80", net_kind = 11 : i32, node_id = 14 : i64, semantic_type = !l80}> {}
        talos.sv.symbol.net @s144 <{hierarchical_name = "top.s144", is_implicit = false, name = "s144", net_kind = 11 : i32, node_id = 15 : i64, semantic_type = !l144}> {}
        // Direct full-width supply1 80b and 144b: skipped (no banks).
        talos.sv.symbol.continuous_assign @ds80 <{hierarchical_name = "top", node_id = 16 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !l80}> {
            talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.s80", referenced_symbol = @root::@top::@body::@s80, semantic_type = !l80}> {}
            talos.sv.expression.integer_literal <{constant_value = "80'h0", node_id = 19 : i64, semantic_type = !l80}> attributes {two_state_pattern = "80'hzzzzzzzzzzzzzzzzzzzz"} {}
          }
        }
        talos.sv.symbol.continuous_assign @ds80w <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "top", node_id = 20 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !l80}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.s80", referenced_symbol = @root::@top::@body::@s80, semantic_type = !l80}> {}
            talos.sv.expression.integer_literal <{constant_value = "80'h1", node_id = 23 : i64, semantic_type = !l80}> {}
          }
        }
        talos.sv.symbol.continuous_assign @ds144 <{hierarchical_name = "top", node_id = 24 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !l144}> {
            talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.s144", referenced_symbol = @root::@top::@body::@s144, semantic_type = !l144}> {}
            talos.sv.expression.integer_literal <{constant_value = "144'h0", node_id = 27 : i64, semantic_type = !l144}> attributes {two_state_pattern = "144'hzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"} {}
          }
        }
        talos.sv.symbol.continuous_assign @ds144w <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "top", node_id = 28 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, semantic_type = !l144}> {
            talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.s144", referenced_symbol = @root::@top::@body::@s144, semantic_type = !l144}> {}
            talos.sv.expression.integer_literal <{constant_value = "144'h1", node_id = 31 : i64, semantic_type = !l144}> {}
          }
        }
        // 80b partial supply port: {s1, a79}
        talos.sv.symbol.instance @w80 <{hierarchical_name = "top.w80", is_uninstantiated = false, name = "w80", node_id = 40 : i64, referenced_path = "c80", referenced_symbol = @C80}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.w80.p", formal_symbol = @root::@top::@body::@w80::@b::@pp, formal_type = !l80, internal_path = "top.w80.p", internal_symbol = @root::@top::@body::@w80::@b::@p, is_ansi = true, is_net = true, node_id = 41 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !l80}> {
              talos.sv.expression.concatenation <{node_id = 43 : i64, semantic_type = !l80}> {
                talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.s1", referenced_symbol = @root::@top::@body::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.a79", referenced_symbol = @root::@top::@body::@a79, semantic_type = !l79}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 46 : i64, semantic_type = !l80}> {}
            }
          }
          talos.sv.symbol.instance_body @b <{hierarchical_name = "top.w80", name = "c80", node_id = 47 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @pp <{direction = 2 : i32, hierarchical_name = "top.w80.p", name = "p", node_id = 48 : i64, semantic_type = !l80}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "top.w80.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 49 : i64, semantic_type = !l80}> {}
            talos.sv.symbol.continuous_assign @cs <{hierarchical_name = "top.w80", node_id = 50 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !l80}> {
                talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.w80.p", referenced_symbol = @root::@top::@body::@w80::@b::@p, semantic_type = !l80}> {}
                talos.sv.expression.integer_literal <{constant_value = "80'h0", node_id = 53 : i64, semantic_type = !l80}> attributes {two_state_pattern = "80'hzzzzzzzzzzzzzzzzzzzz"} {}
              }
            }
            talos.sv.symbol.continuous_assign @cw <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "top.w80", node_id = 54 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 55 : i64, semantic_type = !l80}> {
                talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.w80.p", referenced_symbol = @root::@top::@body::@w80::@b::@p, semantic_type = !l80}> {}
                talos.sv.expression.integer_literal <{constant_value = "80'h1", node_id = 57 : i64, semantic_type = !l80}> {}
              }
            }
          }
        }
        // 144b partial supply port: {s1, a143}
        talos.sv.symbol.instance @w144 <{hierarchical_name = "top.w144", is_uninstantiated = false, name = "w144", node_id = 60 : i64, referenced_path = "c144", referenced_symbol = @C144}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.w144.p", formal_symbol = @root::@top::@body::@w144::@b::@pp, formal_type = !l144, internal_path = "top.w144.p", internal_symbol = @root::@top::@body::@w144::@b::@p, is_ansi = true, is_net = true, node_id = 61 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 62 : i64, semantic_type = !l144}> {
              talos.sv.expression.concatenation <{node_id = 63 : i64, semantic_type = !l144}> {
                talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.s1", referenced_symbol = @root::@top::@body::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 65 : i64, referenced_path = "top.a143", referenced_symbol = @root::@top::@body::@a143, semantic_type = !l143}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 66 : i64, semantic_type = !l144}> {}
            }
          }
          talos.sv.symbol.instance_body @b <{hierarchical_name = "top.w144", name = "c144", node_id = 67 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @pp <{direction = 2 : i32, hierarchical_name = "top.w144.p", name = "p", node_id = 68 : i64, semantic_type = !l144}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "top.w144.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 69 : i64, semantic_type = !l144}> {}
            talos.sv.symbol.continuous_assign @cs <{hierarchical_name = "top.w144", node_id = 70 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 71 : i64, semantic_type = !l144}> {
                talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "top.w144.p", referenced_symbol = @root::@top::@body::@w144::@b::@p, semantic_type = !l144}> {}
                talos.sv.expression.integer_literal <{constant_value = "144'h0", node_id = 73 : i64, semantic_type = !l144}> attributes {two_state_pattern = "144'hzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"} {}
              }
            }
            talos.sv.symbol.continuous_assign @cw <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "top.w144", node_id = 74 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 75 : i64, semantic_type = !l144}> {
                talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "top.w144.p", referenced_symbol = @root::@top::@body::@w144::@b::@p, semantic_type = !l144}> {}
                talos.sv.expression.integer_literal <{constant_value = "144'h1", node_id = 77 : i64, semantic_type = !l144}> {}
              }
            }
          }
        }
        // Packed struct partial supply port: {s1, a1}
        talos.sv.symbol.instance @wps <{hierarchical_name = "top.wps", is_uninstantiated = false, name = "wps", node_id = 80 : i64, referenced_path = "cps", referenced_symbol = @CPS}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.wps.p", formal_symbol = @root::@top::@body::@wps::@b::@pp, formal_type = !ps, internal_path = "top.wps.p", internal_symbol = @root::@top::@body::@wps::@b::@p, is_ansi = true, is_net = true, node_id = 81 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 82 : i64, semantic_type = !ps}> {
              talos.sv.expression.concatenation <{node_id = 83 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "top.s1", referenced_symbol = @root::@top::@body::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "top.a1", referenced_symbol = @root::@top::@body::@a1, semantic_type = !l1}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 86 : i64, semantic_type = !ps}> {}
            }
          }
          talos.sv.symbol.instance_body @b <{hierarchical_name = "top.wps", name = "cps", node_id = 87 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @pp <{direction = 2 : i32, hierarchical_name = "top.wps.p", name = "p", node_id = 88 : i64, semantic_type = !ps}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "top.wps.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 89 : i64, semantic_type = !ps}> {}
            talos.sv.symbol.continuous_assign @cs <{hierarchical_name = "top.wps", node_id = 90 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 91 : i64, semantic_type = !ps}> {
                talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "top.wps.p", referenced_symbol = @root::@top::@body::@wps::@b::@p, semantic_type = !ps}> {}
                talos.sv.expression.conversion <{node_id = 93 : i64, semantic_type = !ps}> {
                  talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 94 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'bzz"} {}
                }
              }
            }
            talos.sv.symbol.continuous_assign @cw <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "top.wps", node_id = 95 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 96 : i64, semantic_type = !ps}> {
                talos.sv.expression.named_value <{node_id = 97 : i64, referenced_path = "top.wps.p", referenced_symbol = @root::@top::@body::@wps::@b::@p, semantic_type = !ps}> {}
                talos.sv.expression.conversion <{node_id = 98 : i64, semantic_type = !ps}> {
                  talos.sv.expression.integer_literal <{constant_value = "2'b11", node_id = 99 : i64, semantic_type = !l2}> {}
                }
              }
            }
          }
        }
        // Packed union partial supply port: {s1, a1}
        talos.sv.symbol.instance @wpu <{hierarchical_name = "top.wpu", is_uninstantiated = false, name = "wpu", node_id = 100 : i64, referenced_path = "cpu", referenced_symbol = @CPU}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "p", formal_ordinal = 0 : i64, formal_path = "top.wpu.p", formal_symbol = @root::@top::@body::@wpu::@b::@pp, formal_type = !pu, internal_path = "top.wpu.p", internal_symbol = @root::@top::@body::@wpu::@b::@p, is_ansi = true, is_net = true, node_id = 101 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 102 : i64, semantic_type = !pu}> {
              talos.sv.expression.concatenation <{node_id = 103 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 104 : i64, referenced_path = "top.s1", referenced_symbol = @root::@top::@body::@s1, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 105 : i64, referenced_path = "top.a1", referenced_symbol = @root::@top::@body::@a1, semantic_type = !l1}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 106 : i64, semantic_type = !pu}> {}
            }
          }
          talos.sv.symbol.instance_body @b <{hierarchical_name = "top.wpu", name = "cpu", node_id = 107 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @pp <{direction = 2 : i32, hierarchical_name = "top.wpu.p", name = "p", node_id = 108 : i64, semantic_type = !pu}> {}
            talos.sv.symbol.net @p <{hierarchical_name = "top.wpu.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 109 : i64, semantic_type = !pu}> {}
            talos.sv.symbol.continuous_assign @cs <{hierarchical_name = "top.wpu", node_id = 110 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 111 : i64, semantic_type = !pu}> {
                talos.sv.expression.named_value <{node_id = 112 : i64, referenced_path = "top.wpu.p", referenced_symbol = @root::@top::@body::@wpu::@b::@p, semantic_type = !pu}> {}
                talos.sv.expression.conversion <{node_id = 113 : i64, semantic_type = !pu}> {
                  talos.sv.expression.integer_literal <{constant_value = "2'b00", node_id = 114 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'bzz"} {}
                }
              }
            }
            talos.sv.symbol.continuous_assign @cw <{drive_strength0 = 3 : i32, drive_strength1 = 3 : i32, hierarchical_name = "top.wpu", node_id = 115 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 116 : i64, semantic_type = !pu}> {
                talos.sv.expression.named_value <{node_id = 117 : i64, referenced_path = "top.wpu.p", referenced_symbol = @root::@top::@body::@wpu::@b::@p, semantic_type = !pu}> {}
                talos.sv.expression.conversion <{node_id = 118 : i64, semantic_type = !pu}> {
                  talos.sv.expression.integer_literal <{constant_value = "2'b11", node_id = 119 : i64, semantic_type = !l2}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
