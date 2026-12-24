// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// An assertion reads the value that a real element of an unpacked array had in
// the Preponed region (IEEE 1800-2023 16.5.1).
//
//   assert property (@(posedge clk) r[0] > 1.0);

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.suspend.edge posedge %arg1
// CHECK: %[[R:.+]] = simulation.assert.sampled_read %arg0 from %{{.+}} : (!simulation.context, !simulation.ref<f64>) -> f64
// CHECK: arith.cmpf ogt, %[[R]]

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @s6.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.real>}> {}
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 8 : i64}> {
            talos.sv.assertion.clocking <{node_id = 9 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !logic}> {}
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 12 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.binary_op <{node_id = 13 : i64, operator_kind = 14 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                  talos.sv.expression.element_select <{node_id = 14 : i64, semantic_type = !talos.real}> {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.real>}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.real_literal <{constant_value = "1", node_id = 17 : i64, semantic_type = !talos.real}> attributes {real_literal_spelling = "1.0"} {}
                }
              }
            }
            talos.sv.statement.empty <{node_id = 18 : i64}> {}
          }
        }
      }
    }
  }
}

