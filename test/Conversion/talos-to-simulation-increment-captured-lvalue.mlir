// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 11.4.2 defines increment and decrement as a read of the
// variable followed by a blocking assignment back to it, so they reach their
// destination the way a compound assignment (11.4.1) does: through a captured
// lvalue. A queue element (7.10) has no interior reference for its member to
// load and store through, and only the capture path can rebuild the element
// around the new value.

module {
  talos.sv.symbol.definition @s0.queue_member_increment <{definition_kind = 0 : i32, hierarchical_name = "queue_member_increment", name = "queue_member_increment", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.queue_member_increment <{hierarchical_name = "queue_member_increment", is_uninstantiated = false, name = "queue_member_increment", node_id = 3 : i64, referenced_path = "queue_member_increment", referenced_symbol = @s0.queue_member_increment}> {
      talos.sv.symbol.instance_body @s4.queue_member_increment <{hierarchical_name = "queue_member_increment", name = "queue_member_increment", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.type_alias @s5.s_t <{hierarchical_name = "queue_member_increment.s_t", name = "s_t", node_id = 5 : i64, semantic_type = !talos.source_aggregate<"queue_member_increment", false, false, false, false, false, false, 0, 32, 32, 0, [{name = "v", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> {
        }
        talos.sv.symbol.variable @s6.q <{hierarchical_name = "queue_member_increment.q", lifetime = 1 : i32, name = "q", node_id = 6 : i64, semantic_type = !talos.queue<!talos.source_aggregate<"queue_member_increment", false, false, false, false, false, false, 0, 32, 32, 0, [{name = "v", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>, 0>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "queue_member_increment", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
            talos.sv.expression.unary_op <{node_id = 9 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.member_access <{node_id = 10 : i64, referenced_path = "queue_member_increment.v", referenced_symbol = @s1.$root::@s3.queue_member_increment::@s4.queue_member_increment::@s8::@s9.v, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 0 : i64, is_signed = true, member_name = "v", packed_offset = 0 : i64} {
                talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !talos.source_aggregate<"queue_member_increment", false, false, false, false, false, false, 0, 32, 32, 0, [{name = "v", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "queue_member_increment.q", referenced_symbol = @s1.$root::@s3.queue_member_increment::@s4.queue_member_increment::@s6.q, semantic_type = !talos.queue<!talos.source_aggregate<"queue_member_increment", false, false, false, false, false, false, 0, 32, 32, 0, [{name = "v", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>, 0>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s8 <{hierarchical_name = "queue_member_increment", node_id = 14 : i64, semantic_type = !talos.source_aggregate<"queue_member_increment", false, false, false, false, false, false, 0, 32, 32, 0, [{name = "v", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> {
          talos.sv.symbol.field @s9.v <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "queue_member_increment.v", name = "v", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK:      %[[ELEMENT:.*]] = simulation.container.read
// CHECK:      %[[OLD:.*]] = simulation.aggregate.extract %[[ELEMENT]][0]
// CHECK:      %[[NEW:.*]] = arith.addi %[[OLD]]
// CHECK:      %[[UPDATED:.*]] = simulation.aggregate.insert %[[NEW]] into %[[ELEMENT]][0]
// CHECK:      simulation.container.write {{.*}}, %[[UPDATED]]
