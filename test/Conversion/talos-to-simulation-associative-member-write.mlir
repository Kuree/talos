// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 7.8: an associative array's element comes into existence when
// it is written, so the element holds no interior reference of its own.
// Writing one member of a structure element therefore rebuilds the element and
// writes it back, the same treatment a queue element gets.

module {
  talos.sv.symbol.definition @s0.associative_member_write <{definition_kind = 0 : i32, hierarchical_name = "associative_member_write", name = "associative_member_write", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.associative_member_write <{hierarchical_name = "associative_member_write", is_uninstantiated = false, name = "associative_member_write", node_id = 3 : i64, referenced_path = "associative_member_write", referenced_symbol = @s0.associative_member_write}> {
      talos.sv.symbol.instance_body @s4.associative_member_write <{hierarchical_name = "associative_member_write", name = "associative_member_write", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.type_alias @s5.result_t <{hierarchical_name = "associative_member_write.result_t", name = "result_t", node_id = 5 : i64, semantic_type = !talos.source_aggregate<"associative_member_write", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "fails", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "passs", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> {
        }
        talos.sv.symbol.variable @s6.results <{hierarchical_name = "associative_member_write.results", lifetime = 1 : i32, name = "results", node_id = 6 : i64, semantic_type = !talos.assoc<!talos.integral<32, true, false, 31 : 0, int>, !talos.source_aggregate<"associative_member_write", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "fails", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "passs", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>, false>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "associative_member_write", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.member_access <{node_id = 11 : i64, referenced_path = "associative_member_write.passs", referenced_symbol = @s1.$root::@s3.associative_member_write::@s4.associative_member_write::@s8::@s10.passs, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {field_ordinal = 1 : i64, is_signed = true, member_name = "passs", packed_offset = 32 : i64} {
                  talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !talos.source_aggregate<"associative_member_write", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "fails", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "passs", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "associative_member_write.results", referenced_symbol = @s1.$root::@s3.associative_member_write::@s4.associative_member_write::@s6.results, semantic_type = !talos.assoc<!talos.integral<32, true, false, 31 : 0, int>, !talos.source_aggregate<"associative_member_write", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "fails", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "passs", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>, false>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.type.unpacked_struct_type @s8 <{hierarchical_name = "associative_member_write", node_id = 16 : i64, semantic_type = !talos.source_aggregate<"associative_member_write", false, false, false, false, false, false, 0, 64, 64, 0, [{name = "fails", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "passs", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> {
          talos.sv.symbol.field @s9.fails <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "associative_member_write.fails", name = "fails", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
          talos.sv.symbol.field @s10.passs <{bit_offset = 32 : i64, field_index = 1 : i64, hierarchical_name = "associative_member_write.passs", name = "passs", node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// 7.8.6: reading a key that is not there yet yields the element type's default
// value, so the element the member is written into comes from either arm of
// that choice.
// CHECK:      simulation.aggregate.default
// CHECK:      simulation.assoc.read
// CHECK:      %[[UPDATED:.*]] = simulation.aggregate.insert {{.*}}[1]
// CHECK:      simulation.assoc.write {{.*}}, %[[UPDATED]]
