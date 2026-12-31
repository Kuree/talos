// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// With two states the only driver of a network of switches needs no mask for z:
// its z gives the 0 that the nets have without a drive. Behind a delay the
// network can still have the older value of the driver, and there a 0 would be a
// second drive (IEEE 1800-2023 28.12.1, 28.16). Then the driver gets two strength
// banks, which release the network.
//
// wire x, y;
// assign x = e ? 1'b1 : 1'bz;
// tran (x, y);

// CHECK-LABEL: simulation.design
// CHECK: simulation.driver.decl 0 {{.*}} hierarchy "top.x"
// CHECK-NOT: strength_bank
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, false, 0 : 0, logic>
!bits = !talos.ranged_packed_array<0 : 0 x !logic>
module attributes {native.two_state} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.net @s6.x <{hierarchical_name = "top.x", is_implicit = false, name = "x", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.net @s7.y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.continuous_assign @s8 <{hierarchical_name = "top", node_id = 10 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.x, semantic_type = !logic}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 13 : i64, semantic_type = !bits}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.e, semantic_type = !bit}> {}
              talos.sv.expression.conversion <{node_id = 15 : i64, semantic_type = !bits}> attributes {folded_constant = "1'b1", is_implicit = true} {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !bit>}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 17 : i64, semantic_type = !bits}> attributes {two_state_pattern = "1'bz"} {}
            }
          }
        }
        talos.sv.symbol.primitive_instance @s9 <{hierarchical_name = "top", node_id = 18 : i64}> attributes {primitive_name = "tran", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.x, semantic_type = !logic}> {}
            talos.sv.expression.empty_argument <{node_id = 21 : i64, semantic_type = !logic}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !logic}> {}
            talos.sv.expression.empty_argument <{node_id = 24 : i64, semantic_type = !logic}> {}
          }
        }
      }
    }
  }
}

// -----

// The same with `wire #5 y`.

// CHECK-LABEL: simulation.design
// CHECK: simulation.driver.decl 0 {{.*}} hierarchy "top.x" {{.*}}simulation.strength_bank = 0
// CHECK: simulation.driver.decl 1 {{.*}} hierarchy "top.x" {{.*}}simulation.strength_bank = 1
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, false, 0 : 0, logic>
!bits = !talos.ranged_packed_array<0 : 0 x !logic>
module attributes {native.two_state} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.net @s6.x <{hierarchical_name = "top.x", is_implicit = false, name = "x", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.net @s7.y <{delay_fs = array<i64: 5000000>, hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !logic}> {
          talos.sv.timing.delay <{node_id = 8 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          }
        }
        talos.sv.symbol.continuous_assign @s8 <{hierarchical_name = "top", node_id = 10 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.x, semantic_type = !logic}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 13 : i64, semantic_type = !bits}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.e, semantic_type = !bit}> {}
              talos.sv.expression.conversion <{node_id = 15 : i64, semantic_type = !bits}> attributes {folded_constant = "1'b1", is_implicit = true} {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !bit>}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 17 : i64, semantic_type = !bits}> attributes {two_state_pattern = "1'bz"} {}
            }
          }
        }
        talos.sv.symbol.primitive_instance @s9 <{hierarchical_name = "top", node_id = 18 : i64}> attributes {primitive_name = "tran", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.x, semantic_type = !logic}> {}
            talos.sv.expression.empty_argument <{node_id = 21 : i64, semantic_type = !logic}> {}
          }
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !logic}> {}
            talos.sv.expression.empty_argument <{node_id = 24 : i64, semantic_type = !logic}> {}
          }
        }
      }
    }
  }
}

// -----

// The same with `nmos #5 (y, x, 1'b1)`.

// CHECK-LABEL: simulation.design
// CHECK: simulation.driver.decl 0 {{.*}} hierarchy "top.x" {{.*}}simulation.strength_bank = 0
// CHECK: simulation.driver.decl 1 {{.*}} hierarchy "top.x" {{.*}}simulation.strength_bank = 1
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, false, 0 : 0, logic>
!bits = !talos.ranged_packed_array<0 : 0 x !logic>
module attributes {native.two_state} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.net @s6.x <{hierarchical_name = "top.x", is_implicit = false, name = "x", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.net @s7.y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.continuous_assign @s8 <{hierarchical_name = "top", node_id = 10 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.x, semantic_type = !logic}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 13 : i64, semantic_type = !bits}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.e, semantic_type = !bit}> {}
              talos.sv.expression.conversion <{node_id = 15 : i64, semantic_type = !bits}> attributes {folded_constant = "1'b1", is_implicit = true} {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !bit>}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 17 : i64, semantic_type = !bits}> attributes {two_state_pattern = "1'bz"} {}
            }
          }
        }
        talos.sv.symbol.primitive_instance @s9 <{hierarchical_name = "top", node_id = 18 : i64}> attributes {delay_fs = array<i64: 5000000>, primitive_name = "nmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !logic}> {
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !logic}> {}
            talos.sv.expression.empty_argument <{node_id = 21 : i64, semantic_type = !logic}> {}
          }
          talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.x, semantic_type = !logic}> {}
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 23 : i64, semantic_type = !bits}> {}
        }
      }
    }
  }
}
