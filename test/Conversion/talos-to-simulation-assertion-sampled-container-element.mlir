// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A concurrent assertion reads the sampled value of a member of a queue
// element, and not the one that it has in the Observed region (IEEE 1800-2023
// 16.5.1). The queue itself is thus not read there.
//
//   struct {int k; string s;} q[$];
//   assert property (@(posedge clk) q[0].k == 1);

// CHECK-LABEL: simulation.func private @unit_0.$sampled_value.
// CHECK: simulation.suspend.observe {{.+}} <{resume_region = 16
// CHECK: %[[MEMBER:.+]] = simulation.call @[[READ:observer_[0-9_]+]](%arg0, %arg1)
// CHECK: simulation.assert.clocked_sample_update %arg0 from %[[MEMBER]] gate %{{.+}} id [[ID:[0-9]+]] depth 1
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.suspend.edge posedge %arg1 {{.+}} <{resume_region = 8
// CHECK: %[[SAMPLE:.+]] = simulation.assert.clocked_sample_read %arg0 id [[ID]] depth 1 age 0
// CHECK-NOT: simulation.ref.load
// CHECK: arith.cmpi {{.+}} %[[SAMPLE]]
// CHECK: simulation.func private @[[READ]](

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @s6.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 6 : i64, semantic_type = !talos.queue<!talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 32, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}]>, 0>}> {}
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 8 : i64}> {
            talos.sv.assertion.clocking <{node_id = 9 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !logic}> {}
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 12 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.binary_op <{node_id = 13 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                  talos.sv.expression.member_access <{node_id = 14 : i64, referenced_path = "top.k", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8::@s9.k, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "k", packed_offset = 0 : i64} {
                    talos.sv.expression.element_select <{node_id = 15 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 32, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}]>}> {
                      talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.q, semantic_type = !talos.queue<!talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 32, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}]>, 0>}> {}
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.statement.empty <{node_id = 19 : i64}> {}
          }
        }
        talos.sv.type.unpacked_struct_type @s8 <{hierarchical_name = "top", node_id = 20 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 33, 32, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "s", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.string}]>}> {
          talos.sv.symbol.field @s9.k <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.k", name = "k", node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.field @s10.s <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.s", name = "s", node_id = 22 : i64, semantic_type = !talos.string}> {}
        }
      }
    }
  }
}

