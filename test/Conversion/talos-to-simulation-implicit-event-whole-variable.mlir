// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// module top; struct { int k; int q[2][$]; } s; int z;
//   always @* z = s.q[1][0];
// endmodule
// IEEE 1800-2023 9.4.2.2: @* waits for the variable s, so also for the contents
// of the queue that the statement does not select. In-place container updates
// notify the owning variable, so @* waits directly on s without watching
// individual queues.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[S:[a-z0-9]+]]: !simulation.ref<!simulation.unpacked_struct<
// CHECK-NOT: simulation.managed.watch container_size
// CHECK: simulation.suspend.change %[[S]] to ^bb2

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 5 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 34, 32, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "q", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !talos.queue<!int, 0>>}]>}> {}
        talos.sv.symbol.variable @s6.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 6 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 8 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 9 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.z, semantic_type = !int}> attributes {is_signed = true} {}
                talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  talos.sv.expression.element_select <{node_id = 14 : i64, semantic_type = !talos.queue<!int, 0>}> attributes {is_signed = false} {
                    talos.sv.expression.member_access <{node_id = 15 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8::@s10.q, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.queue<!int, 0>>}> attributes {field_ordinal = 1 : i64, is_signed = false, member_name = "q", packed_offset = 32 : i64} {
                      talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.s, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 34, 32, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "q", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !talos.queue<!int, 0>>}]>}> attributes {is_signed = false} {}
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s8 <{hierarchical_name = "top", node_id = 19 : i64, semantic_type = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 34, 32, 0, [{name = "k", ordinal = 0 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !int}, {name = "q", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.ranged_unpacked_array<0 : 1 x !talos.queue<!int, 0>>}]>}> {
          talos.sv.symbol.field @s9.k <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.k", name = "k", node_id = 20 : i64, semantic_type = !int}> {}
          talos.sv.symbol.field @s10.q <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "top.q", name = "q", node_id = 21 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.queue<!int, 0>>}> {}
        }
      }
    }
  }
}
