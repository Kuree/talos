// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// With --two-state, plain shared nets resolve as the bitwise OR of their
// drivers without masks or strength banks. Pulled nets (tri1) keep a low bank
// (releasing with 1) and a high bank (releasing with 0) when a driver can give
// z (IEEE 1800-2023 6.6.1, 6.6.5).

// CHECK: simulation.driver.decl 0 {{.*}} hierarchy "t.n"
// CHECK-NOT: strength_bank
// CHECK: simulation.driver.decl 1 {{.*}} hierarchy "t.n"
// CHECK-NOT: strength_bank
// CHECK: simulation.driver.decl 2 {{.*}} hierarchy "t.one"
// CHECK-NOT: strength_bank
// CHECK: simulation.driver.decl 3 {{.*}} hierarchy "t.up" {{.*}}strength1 = 0 : i32{{.*}}simulation.strength_bank = 0 : i32, simulation.strength_group = 3
// CHECK: simulation.driver.decl 4 {{.*}} hierarchy "t.up" {{.*}}strength0 = 0 : i32{{.*}}simulation.strength_bank = 1 : i32, simulation.strength_group = 3

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.driver.drive
// CHECK-NOT: simulation.driver.drive
// CHECK: simulation.suspend.any

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.driver.drive
// CHECK-NOT: simulation.driver.drive
// CHECK: simulation.suspend.any

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: ^bb7(%[[M:.*]]: !simulation.packed_array<3 : 0 x i1>):
// CHECK: %[[MASK:.*]] = simulation.packed.flatten %[[M]]
// CHECK: %[[VALUE:.*]] = simulation.packed.flatten
// CHECK: %[[DRIVEN:.*]] = arith.xori %[[MASK]], %{{.*}} : i4
// CHECK: %[[LOW:.*]] = arith.ori %[[VALUE]], %[[MASK]] : i4
// CHECK: %[[HIGH:.*]] = arith.andi %[[VALUE]], %[[DRIVEN]] : i4
// CHECK: %[[L:.*]] = simulation.packed.unflatten %[[LOW]]
// CHECK: simulation.driver.drive %arg4 = %[[L]] {schedule.defer_net_resolution}
// CHECK: %[[H:.*]] = simulation.packed.unflatten %[[HIGH]]
// CHECK: simulation.driver.drive %arg5 = %[[H]]
// CHECK-NOT: simulation.driver.drive
// CHECK: simulation.suspend.any %arg1, %arg2

!l = !talos.integral<1, false, false, 0 : 0, logic>
!v = !talos.ranged_packed_array<3 : 0 x !l>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{name = "t", node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 3 : i64}> {
        talos.sv.symbol.net @n <{hierarchical_name = "t.n", is_implicit = false, net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !v}> {}
        talos.sv.symbol.net @one <{hierarchical_name = "t.one", is_implicit = false, net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !v}> {}
        talos.sv.symbol.net @up <{hierarchical_name = "t.up", is_implicit = false, net_kind = 8 : i32, node_id = 6 : i64, semantic_type = !v}> {}
        talos.sv.symbol.variable @e <{hierarchical_name = "t.e", lifetime = 1 : i32, node_id = 7 : i64, semantic_type = !l}> {}
        talos.sv.symbol.variable @d <{hierarchical_name = "t.d", lifetime = 1 : i32, node_id = 8 : i64, semantic_type = !v}> {}
        talos.sv.symbol.continuous_assign @c0 <{hierarchical_name = "t", node_id = 9 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !v}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "t.n", referenced_symbol = @r::@t::@b::@n, semantic_type = !v}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 12 : i64, semantic_type = !v}> {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !l}> {}
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "t.d", referenced_symbol = @r::@t::@b::@d, semantic_type = !v}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "4'b0", node_id = 15 : i64, semantic_type = !v}> attributes {two_state_pattern = "4'bzzzz", unbased_literal_spelling = "'z"} {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @c1 <{hierarchical_name = "t", node_id = 16 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !v}> {
            talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "t.n", referenced_symbol = @r::@t::@b::@n, semantic_type = !v}> {}
            talos.sv.expression.integer_literal <{constant_value = "4'b1111", node_id = 19 : i64, semantic_type = !v}> {}
          }
        }
        talos.sv.symbol.continuous_assign @c2 <{hierarchical_name = "t", node_id = 20 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !v}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "t.one", referenced_symbol = @r::@t::@b::@one, semantic_type = !v}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 23 : i64, semantic_type = !v}> {
              talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !l}> {}
              talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "t.d", referenced_symbol = @r::@t::@b::@d, semantic_type = !v}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "4'b0", node_id = 26 : i64, semantic_type = !v}> attributes {two_state_pattern = "4'bzzzz", unbased_literal_spelling = "'z"} {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @c3 <{hierarchical_name = "t", node_id = 27 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !v}> {
            talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "t.up", referenced_symbol = @r::@t::@b::@up, semantic_type = !v}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 30 : i64, semantic_type = !v}> {
              talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "t.e", referenced_symbol = @r::@t::@b::@e, semantic_type = !l}> {}
              talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "t.d", referenced_symbol = @r::@t::@b::@d, semantic_type = !v}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "4'b0", node_id = 33 : i64, semantic_type = !v}> attributes {two_state_pattern = "4'bzzzz", unbased_literal_spelling = "'z"} {}
            }
          }
        }
      }
    }
  }
}
