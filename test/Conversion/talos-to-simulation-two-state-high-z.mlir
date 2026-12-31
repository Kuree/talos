// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 6.6.1: a z bit of one driver takes no part in the resolution
// of the net. With two states, a driver that can give z has a low driver, which
// releases a bit with 1, and a high driver, which releases it with 0, if it
// shares its net. The driver of a net with one driver stays as it is.
//
//   module top; wire [3:0] n, one; logic e; logic [3:0] d;
//     assign n = e ? d : 'z; assign n = 4'b1111; assign one = e ? d : 'z;
//   endmodule

// CHECK: simulation.driver.decl 0 {{.*}} hierarchy "top.n" {{.*}}strength1 = 0 : i32{{.*}}simulation.strength_bank = 0 : i32, simulation.strength_group = 0
// CHECK: simulation.driver.decl 1 {{.*}} hierarchy "top.n" {{.*}}strength0 = 0 : i32{{.*}}simulation.strength_bank = 1 : i32, simulation.strength_group = 0
// CHECK: simulation.driver.decl 2 {{.*}} hierarchy "top.n"
// CHECK-NOT: strength_bank
// CHECK: simulation.driver.decl 3 {{.*}} hierarchy "top.one"
// CHECK-NOT: strength_bank

// CHECK-LABEL: simulation.func private @unit_0(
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

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.driver.drive
// CHECK-NOT: simulation.driver.drive
// CHECK: simulation.suspend.any

!bit = !talos.integral<1, false, false, 0 : 0, logic>
!vec = !talos.ranged_packed_array<3 : 0 x !bit>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @n <{hierarchical_name = "top.n", is_implicit = false, name = "n", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.net @one <{hierarchical_name = "top.one", is_implicit = false, name = "one", net_kind = 1 : i32, node_id = 30 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.variable @e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 7 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.continuous_assign @s8 <{hierarchical_name = "top", node_id = 8 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.n", referenced_symbol = @root::@top::@body::@n, semantic_type = !vec}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 11 : i64, semantic_type = !vec}> {
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !bit}> {}
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.d", referenced_symbol = @root::@top::@body::@d, semantic_type = !vec}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "4'b0", node_id = 14 : i64, semantic_type = !vec}> attributes {two_state_pattern = "4'bzzzz", unbased_literal_spelling = "'z"} {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @s9 <{hierarchical_name = "top", node_id = 15 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.n", referenced_symbol = @root::@top::@body::@n, semantic_type = !vec}> {}
            talos.sv.expression.conversion <{node_id = 18 : i64, semantic_type = !vec}> attributes {folded_constant = "4'b1111"} {
              talos.sv.expression.integer_literal <{constant_value = "4'b1111", node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @s31 <{hierarchical_name = "top", node_id = 38 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.one", referenced_symbol = @root::@top::@body::@one, semantic_type = !vec}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 41 : i64, semantic_type = !vec}> {
              talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !bit}> {}
              talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.d", referenced_symbol = @root::@top::@body::@d, semantic_type = !vec}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "4'b0", node_id = 44 : i64, semantic_type = !vec}> attributes {two_state_pattern = "4'bzzzz", unbased_literal_spelling = "'z"} {}
            }
          }
        }
      }
    }
  }
}

