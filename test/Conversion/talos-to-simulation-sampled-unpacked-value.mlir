// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

//   module top; bit clk; int d[2][2];
//   typedef struct { int x; bit f; } s_t; s_t s, t;
//   assert property (@(posedge clk) d[0] == d[1]);
//   assert property (@(posedge clk) s == t);
//   endmodule
// A variable or an element of an unpacked type that a concurrent assertion uses
// as a whole has its sampled value too (IEEE 1800-2023 16.5.1).

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-NOT: simulation.ref.load
// CHECK: %[[A:.+]] = simulation.ref.subelement %arg2{{\[\[}}0]]
// CHECK: %[[A0:.+]] = simulation.assert.sampled_read %arg0 from %[[A]]
// CHECK: %[[B:.+]] = simulation.ref.subelement %arg2{{\[\[}}1]]
// CHECK: %[[B0:.+]] = simulation.assert.sampled_read %arg0 from %[[B]]
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-NOT: simulation.ref.load
// CHECK: %[[S:.+]] = simulation.assert.sampled_read %arg0 from %arg2
// CHECK: %[[T:.+]] = simulation.assert.sampled_read %arg0 from %arg3
// CHECK: simulation.aggregate.extract %[[S]][0]
// CHECK: simulation.aggregate.extract %[[T]][0]

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        talos.sv.symbol.variable @s6.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.integral<32, true, false, 31 : 0, int>>>}> {}
        talos.sv.type.type_alias @s7.s_t <{hierarchical_name = "top.s_t", name = "s_t", node_id = 7 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 33, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "f", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> attributes {vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s7.s_t], path = array<i64>}]} {}
        talos.sv.symbol.variable @s8.s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 8 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 33, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "f", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s7.s_t], path = array<i64>}]} {}
        talos.sv.symbol.variable @s9.t <{hierarchical_name = "top.t", lifetime = 1 : i32, name = "t", node_id = 9 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 33, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "f", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s7.s_t], path = array<i64>}]} {}
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 11 : i64}> {
            talos.sv.assertion.clocking <{node_id = 12 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 13 : i64}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 15 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.binary_op <{node_id = 16 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                  talos.sv.expression.element_select <{node_id = 17 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.integral<32, true, false, 31 : 0, int>>}> {
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.integral<32, true, false, 31 : 0, int>>>}> {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.element_select <{node_id = 20 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.integral<32, true, false, 31 : 0, int>>}> {
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_unpacked_array<0 : 1 x !talos.integral<32, true, false, 31 : 0, int>>>}> {}
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 23 : i64}> {}
          }
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 24 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 25 : i64}> {
            talos.sv.assertion.clocking <{node_id = 26 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 27 : i64}> {
                talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 29 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.binary_op <{node_id = 30 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                  talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.s, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 33, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "f", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s7.s_t], path = array<i64>}]} {}
                  talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.t, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 33, 0, [{name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "f", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, false, 0 : 0, bit>}]>}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s7.s_t], path = array<i64>}]} {}
                }
              }
            }
            talos.sv.statement.empty <{node_id = 33 : i64}> {}
          }
        }
      }
    }
  }
}
