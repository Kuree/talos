// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' > %t.threaded
// RUN: talos-opt %s --mlir-disable-threading '--lower-talos-to-sim=opt-level=0' > %t.serial
// RUN: diff -u %t.serial %t.threaded
// RUN: FileCheck %s < %t.threaded

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
        talos.sv.symbol.clocking_block @s8.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 8 : i64}> {
          talos.sv.symbol.clock_var @s9.out <{direction = 1 : i32, has_input_delay = false, has_output_delay = true, hierarchical_name = "top.cb.out", input_edge = 0 : i32, lifetime = 1 : i32, name = "out", node_id = 11 : i64, output_edge = 0 : i32, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            talos.sv.expression.concatenation <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
              talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
              talos.sv.expression.element_select <{node_id = 16 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
            talos.sv.timing.delay <{node_id = 24 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 19 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
              talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.cb.out", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.cb::@s9.out, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable} {}
              talos.sv.expression.integer_literal <{constant_value = "2'b10", node_id = 23 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {}
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0.$clocking_output.22.1
// CHECK: simulation.suspend.edge posedge
// CHECK: simulation.nba.enqueue {{.*}} <{clocking_output = [[GROUP:[0-9]+]] : i64
// CHECK-LABEL: simulation.func private @unit_0.$clocking_output.22.2
// CHECK: simulation.suspend.edge posedge
// CHECK: simulation.nba.enqueue {{.*}} <{clocking_output = [[GROUP]] : i64
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[A:.*]] = simulation.ref.extract %arg2 from 0
// CHECK: %[[B:.*]] = simulation.ref.extract %arg3 from 1
// CHECK: simulation.spawn @unit_0.$clocking_output.22.1(%arg0, %[[A]],
// CHECK: simulation.spawn @unit_0.$clocking_output.22.2(%arg0, %[[B]],
// CHECK-NOT: talos.sv.
