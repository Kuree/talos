// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 10.3.2, 11.5.1: an assignment to a select of a net that
// reaches past both ends of the net drives the bits of the net with their bits
// of the value. No driver is wider than the net.
//
//   module top; wire [3:0] p; logic [5:0] d; assign p[4:-1] = d; endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[D:.*]] = simulation.ref.load %arg1
// CHECK: %[[VALUE:.*]] = simulation.packed.flatten %[[D]]
// CHECK: %[[DRIVER:.*]] = simulation.driver.extract %arg2 from 0 : {{.*}} -> !simulation.driver<!simulation.logic<4>>
// CHECK: %[[BITS:.*]] = simulation.logic.extract %[[VALUE]] from 1 : !simulation.logic<6> -> !simulation.logic<4>
// CHECK: simulation.driver.drive %[[DRIVER]] = %[[BITS]]
// CHECK-NOT: simulation.driver.drive

!bit = !talos.integral<1, false, true, 0 : 0, logic>
!idx = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @p <{hierarchical_name = "top.p", is_implicit = false, name = "p", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> {}
        talos.sv.symbol.variable @d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<5 : 0 x !bit>}> {}
        talos.sv.symbol.continuous_assign @s7 <{hierarchical_name = "top", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !talos.ranged_packed_array<4 : -1 x !bit>}> {
            talos.sv.expression.range_select <{node_id = 9 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<4 : -1 x !bit>}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.p", referenced_symbol = @root::@top::@body::@p, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> {}
              talos.sv.expression.integer_literal <{constant_value = "4", node_id = 11 : i64, semantic_type = !idx}> attributes {is_signed = true} {}
              talos.sv.expression.integer_literal <{constant_value = "-1", node_id = 12 : i64, semantic_type = !idx}> attributes {is_signed = true} {}
            }
            talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.d", referenced_symbol = @root::@top::@body::@d, semantic_type = !talos.ranged_packed_array<5 : 0 x !bit>}> {}
          }
        }
      }
    }
  }
}
