// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Connected-component overlap detection for --two-state (IEEE 1800-2023 6.6.1,
// 23.3.3.7, 28.8): two bits of a single vector or port that meet through a
// switch (tranif1, tran, directed nmos) or a repeated port connection ({b, b})
// require high-z strength banks; non-overlapping connected bits do not.
// Covers scalar/packed (<=64, >64, >128b), packed struct/union, unpacked
// array/struct/union.

// 1. Self-overlapping single driver across tranif1, tran, and directed nmos.
// CHECK-LABEL: simulation.design
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.s" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.s" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.u" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.u" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.m" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.m" {{.*}}simulation.strength_bank = 1

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l2 = !talos.ranged_packed_array<1 : 0 x !l1>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @en <{hierarchical_name = "top.en", lifetime = 1 : i32, name = "en", node_id = 5 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.net @s <{hierarchical_name = "top.s", is_implicit = false, name = "s", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !l2}> {}
        talos.sv.symbol.net @u <{hierarchical_name = "top.u", is_implicit = false, name = "u", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !l2}> {}
        talos.sv.symbol.net @m <{hierarchical_name = "top.m", is_implicit = false, name = "m", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !l2}> {}
        talos.sv.symbol.primitive_instance @sw_tif <{hierarchical_name = "top.sw_tif", name = "sw_tif", node_id = 10 : i64}> attributes {primitive_name = "tranif1", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.s", referenced_symbol = @root::@top::@body::@s, semantic_type = !l2}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 14 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 15 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 17 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.s", referenced_symbol = @root::@top::@body::@s, semantic_type = !l2}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 19 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 20 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
        }
        talos.sv.symbol.primitive_instance @sw_tr <{hierarchical_name = "top.sw_tr", name = "sw_tr", node_id = 22 : i64}> attributes {primitive_name = "tran", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 24 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.u", referenced_symbol = @root::@top::@body::@u, semantic_type = !l2}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 26 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 27 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 29 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.u", referenced_symbol = @root::@top::@body::@u, semantic_type = !l2}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 31 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 32 : i64, semantic_type = !l1}> {}
          }
        }
        talos.sv.symbol.primitive_instance @sw_mos <{hierarchical_name = "top.sw_mos", name = "sw_mos", node_id = 33 : i64}> attributes {primitive_name = "nmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 34 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 35 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.m", referenced_symbol = @root::@top::@body::@m, semantic_type = !l2}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 37 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 38 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.element_select <{node_id = 39 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.m", referenced_symbol = @root::@top::@body::@m, semantic_type = !l2}> {}
            talos.sv.expression.integer_literal <{constant_value = "1", node_id = 41 : i64, semantic_type = !i32}> {}
          }
          talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
        }
        talos.sv.symbol.continuous_assign @cs <{hierarchical_name = "top", node_id = 50 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !l2}> {
            talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.s", referenced_symbol = @root::@top::@body::@s, semantic_type = !l2}> {}
            talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 53 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
          }
        }
        talos.sv.symbol.continuous_assign @cu_a <{hierarchical_name = "top", node_id = 54 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 55 : i64, semantic_type = !l2}> {
            talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.u", referenced_symbol = @root::@top::@body::@u, semantic_type = !l2}> {}
            talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 57 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
          }
        }
        talos.sv.symbol.continuous_assign @cm <{hierarchical_name = "top", node_id = 58 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 59 : i64, semantic_type = !l2}> {
            talos.sv.expression.named_value <{node_id = 60 : i64, referenced_path = "top.m", referenced_symbol = @root::@top::@body::@m, semantic_type = !l2}> {}
            talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 61 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
          }
        }
      }
    }
  }
}

// -----

// 2. Repeated wand inout port connection {b, b} vs non-overlapping wand port.
// CHECK-LABEL: simulation.design
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.d.w" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.d.w" {{.*}}simulation.strength_bank = 1
// CHECK-NOT: hierarchy "top.c.w" {{.*}}simulation.strength_bank

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
!l2 = !talos.ranged_packed_array<1 : 0 x !l1>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Drivers <{definition_kind = 0 : i32, hierarchical_name = "drivers", name = "drivers", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @b <{hierarchical_name = "top.b", is_implicit = false, name = "b", net_kind = 2 : i32, node_id = 6 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @nb <{hierarchical_name = "top.nb", is_implicit = false, name = "nb", net_kind = 2 : i32, node_id = 7 : i64, semantic_type = !l2}> {}
        talos.sv.symbol.variable @en <{hierarchical_name = "top.en", lifetime = 1 : i32, name = "en", node_id = 8 : i64, semantic_type = !b1}> {}
        // Tied: drivers d({b, b}, en)
        talos.sv.symbol.instance @d <{hierarchical_name = "top.d", is_uninstantiated = false, name = "d", node_id = 10 : i64, referenced_path = "drivers", referenced_symbol = @Drivers}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "w", formal_ordinal = 0 : i64, formal_path = "top.d.w", formal_symbol = @root::@top::@body::@d::@db::@pw, formal_type = !l2, internal_path = "top.d.w", internal_symbol = @root::@top::@body::@d::@db::@w, is_ansi = true, is_net = true, node_id = 11 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !l2}> {
              talos.sv.expression.concatenation <{node_id = 13 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !l1}> {}
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !l1}> {}
              }
              talos.sv.expression.empty_argument <{node_id = 16 : i64, semantic_type = !l2}> {}
            }
          }
          talos.sv.symbol.instance_body @db <{hierarchical_name = "top.d", name = "drivers", node_id = 17 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @pw <{direction = 2 : i32, hierarchical_name = "top.d.w", name = "w", node_id = 18 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.net @w <{hierarchical_name = "top.d.w", is_implicit = false, name = "w", net_kind = 2 : i32, node_id = 19 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top.d", node_id = 20 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.d.w", referenced_symbol = @root::@top::@body::@d::@db::@w, semantic_type = !l2}> {}
                talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 23 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
              }
            }
          }
        }
        // Control (non-overlapping): drivers c(nb)
        talos.sv.symbol.instance @c <{hierarchical_name = "top.c", is_uninstantiated = false, name = "c", node_id = 30 : i64, referenced_path = "drivers", referenced_symbol = @Drivers}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 2 : i32, formal_name = "w", formal_ordinal = 0 : i64, formal_path = "top.c.w", formal_symbol = @root::@top::@body::@c::@cb::@pw, formal_type = !l2, internal_path = "top.c.w", internal_symbol = @root::@top::@body::@c::@cb::@w, is_ansi = true, is_net = true, node_id = 31 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !l2}> {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.nb", referenced_symbol = @root::@top::@body::@nb, semantic_type = !l2}> {}
              talos.sv.expression.empty_argument <{node_id = 34 : i64, semantic_type = !l2}> {}
            }
          }
          talos.sv.symbol.instance_body @cb <{hierarchical_name = "top.c", name = "drivers", node_id = 35 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.symbol.port @pw <{direction = 2 : i32, hierarchical_name = "top.c.w", name = "w", node_id = 36 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.net @w <{hierarchical_name = "top.c.w", is_implicit = false, name = "w", net_kind = 2 : i32, node_id = 37 : i64, semantic_type = !l2}> {}
            talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top.c", node_id = 38 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !l2}> {
                talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.c.w", referenced_symbol = @root::@top::@body::@c::@cb::@w, semantic_type = !l2}> {}
                talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 41 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
              }
            }
          }
        }
      }
    }
  }
}

// -----

// 3. Type coverage: >64b (80b), >128b (144b), packed struct, packed union,
// and unpacked array nets whose distinct bits meet through a switch.
// CHECK-LABEL: simulation.design
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.v80" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.v80" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.v144" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.v144" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.ps" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.ps" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.pu" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.pu" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.ua" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.ua" {{.*}}simulation.strength_bank = 1

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!i32 = !talos.integral<32, true, false, 31 : 0, int>
!l2 = !talos.ranged_packed_array<1 : 0 x !l1>
!l80 = !talos.ranged_packed_array<79 : 0 x !l1>
!l144 = !talos.ranged_packed_array<143 : 0 x !l1>
!ps = !talos.source_aggregate<"ps_t", true, false, false, false, false, false, 2, 2, 2, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, type = !l1}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l1}]>
!pu = !talos.source_aggregate<"pu_t", true, true, false, false, false, false, 2, 2, 2, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !l2}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l2}]>
!ua = !talos.ranged_unpacked_array<0 : 1 x !l1>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @v80 <{hierarchical_name = "top.v80", is_implicit = false, name = "v80", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !l80}> {}
        talos.sv.symbol.net @v144 <{hierarchical_name = "top.v144", is_implicit = false, name = "v144", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !l144}> {}
        talos.sv.symbol.net @ps <{hierarchical_name = "top.ps", is_implicit = false, name = "ps", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !ps}> {}
        talos.sv.symbol.net @pu <{hierarchical_name = "top.pu", is_implicit = false, name = "pu", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !pu}> {}
        talos.sv.symbol.net @ua <{hierarchical_name = "top.ua", is_implicit = false, name = "ua", net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !ua}> {}
        // Switches joining bit 0 and a high bit in each net.
        talos.sv.symbol.primitive_instance @sw80 <{hierarchical_name = "top.sw80", name = "sw80", node_id = 10 : i64}> attributes {primitive_name = "tran", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.v80", referenced_symbol = @root::@top::@body::@v80, semantic_type = !l80}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 14 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 15 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 17 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.v80", referenced_symbol = @root::@top::@body::@v80, semantic_type = !l80}> {}
              talos.sv.expression.integer_literal <{constant_value = "70", node_id = 19 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 20 : i64, semantic_type = !l1}> {}
          }
        }
        talos.sv.symbol.primitive_instance @sw144 <{hierarchical_name = "top.sw144", name = "sw144", node_id = 21 : i64}> attributes {primitive_name = "tran", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 23 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.v144", referenced_symbol = @root::@top::@body::@v144, semantic_type = !l144}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 25 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 26 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 27 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 28 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.v144", referenced_symbol = @root::@top::@body::@v144, semantic_type = !l144}> {}
              talos.sv.expression.integer_literal <{constant_value = "135", node_id = 30 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 31 : i64, semantic_type = !l1}> {}
          }
        }
        talos.sv.symbol.primitive_instance @swps <{hierarchical_name = "top.swps", name = "swps", node_id = 32 : i64}> attributes {primitive_name = "tran", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 34 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.ps", referenced_symbol = @root::@top::@body::@ps, semantic_type = !ps}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 36 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 37 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 38 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 39 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.ps", referenced_symbol = @root::@top::@body::@ps, semantic_type = !ps}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 41 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 42 : i64, semantic_type = !l1}> {}
          }
        }
        talos.sv.symbol.primitive_instance @swpu <{hierarchical_name = "top.swpu", name = "swpu", node_id = 43 : i64}> attributes {primitive_name = "tran", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 44 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 45 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.pu", referenced_symbol = @root::@top::@body::@pu, semantic_type = !pu}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 47 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 48 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 49 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 50 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.pu", referenced_symbol = @root::@top::@body::@pu, semantic_type = !pu}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 52 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 53 : i64, semantic_type = !l1}> {}
          }
        }
        talos.sv.symbol.primitive_instance @swua <{hierarchical_name = "top.swua", name = "swua", node_id = 54 : i64}> attributes {primitive_name = "tran", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 55 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 56 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.ua", referenced_symbol = @root::@top::@body::@ua, semantic_type = !ua}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 58 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 59 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 60 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 61 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.ua", referenced_symbol = @root::@top::@body::@ua, semantic_type = !ua}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 63 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.empty_argument <{node_id = 64 : i64, semantic_type = !l1}> {}
          }
        }
        // Single continuous drivers with exact z masks.
        talos.sv.symbol.continuous_assign @c80 <{hierarchical_name = "top", node_id = 70 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 71 : i64, semantic_type = !l80}> {
            talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "top.v80", referenced_symbol = @root::@top::@body::@v80, semantic_type = !l80}> {}
            talos.sv.expression.integer_literal <{constant_value = "80'h0", node_id = 73 : i64, semantic_type = !l80}> attributes {two_state_pattern = "80'h0000000000000000000z"} {}
          }
        }
        talos.sv.symbol.continuous_assign @c144 <{hierarchical_name = "top", node_id = 74 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 75 : i64, semantic_type = !l144}> {
            talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "top.v144", referenced_symbol = @root::@top::@body::@v144, semantic_type = !l144}> {}
            talos.sv.expression.integer_literal <{constant_value = "144'h0", node_id = 77 : i64, semantic_type = !l144}> attributes {two_state_pattern = "144'h00000000000000000000000000000000000z"} {}
          }
        }
        talos.sv.symbol.continuous_assign @cps <{hierarchical_name = "top", node_id = 78 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 79 : i64, semantic_type = !ps}> {
            talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.ps", referenced_symbol = @root::@top::@body::@ps, semantic_type = !ps}> {}
            talos.sv.expression.conversion <{node_id = 81 : i64, semantic_type = !ps}> {
              talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 82 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @cpu <{hierarchical_name = "top", node_id = 83 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 84 : i64, semantic_type = !pu}> {
            talos.sv.expression.named_value <{node_id = 85 : i64, referenced_path = "top.pu", referenced_symbol = @root::@top::@body::@pu, semantic_type = !pu}> {}
            talos.sv.expression.conversion <{node_id = 86 : i64, semantic_type = !pu}> {
              talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 87 : i64, semantic_type = !l2}> attributes {two_state_pattern = "2'b1z"} {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @cua0 <{hierarchical_name = "top", node_id = 88 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 89 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 90 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 91 : i64, referenced_path = "top.ua", referenced_symbol = @root::@top::@body::@ua, semantic_type = !ua}> {}
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 92 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 93 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'bz"} {}
          }
        }
        talos.sv.symbol.continuous_assign @cua1 <{hierarchical_name = "top", node_id = 94 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 95 : i64, semantic_type = !l1}> {
            talos.sv.expression.element_select <{node_id = 96 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 97 : i64, referenced_path = "top.ua", referenced_symbol = @root::@top::@body::@ua, semantic_type = !ua}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 98 : i64, semantic_type = !i32}> {}
            }
            talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 99 : i64, semantic_type = !l1}> {}
          }
        }
      }
    }
  }
}
