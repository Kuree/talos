// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The indexed range is evaluated after the preceding length field is stored.
// The dynamic array is resized, its unaffected prefix is copied, and stream
// elements are written at the selected indices.
// CHECK-LABEL: simulation.func private @unit_0
// CHECK: simulation.ref.store
// CHECK: %[[LENGTH:.*]] = simulation.ref.load
// CHECK: %[[LENGTH64:.*]] = arith.extui %[[LENGTH]]
// CHECK: arith.cmpi sgt
// CHECK: %[[RESIZED:.*]] = arith.addi %[[LENGTH64]],
// The available bit budget is divided by the element width before the
// range length is checked.
// CHECK: %[[CAPACITY:.*]] = arith.divui
// CHECK-NEXT: {{.*}} = arith.cmpi ule, %[[LENGTH64]], %[[CAPACITY]]
// CHECK: %[[OLD:.*]] = simulation.ref.load {{.*}} : !simulation.ref<!simulation.dynamic_array<i8>> -> !simulation.dynamic_array<i8>
// CHECK: %[[OLD_SIZE:.*]] = simulation.container.size %[[OLD]]
// CHECK: %[[NEW_SIZE:.*]] = arith.maxui %[[OLD_SIZE]], %[[RESIZED]]
// CHECK: %[[RESULT:.*]] = simulation.container.create %[[NEW_SIZE]]
// CHECK: simulation.container.read %[[OLD]]
// CHECK: simulation.container.write %[[RESULT]],
// CHECK: simulation.container.read
// CHECK: simulation.container.write %[[RESULT]],
// CHECK: simulation.ref.store
// CHECK-NOT: talos.sv.

module {
  talos.sv.symbol.definition @s0.with_unpack <{definition_kind = 0 : i32, hierarchical_name = "with_unpack", name = "with_unpack", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.with_unpack <{hierarchical_name = "with_unpack", is_uninstantiated = false, name = "with_unpack", node_id = 3 : i64, referenced_path = "with_unpack", referenced_symbol = @s0.with_unpack}> {
      talos.sv.symbol.instance_body @s4.with_unpack <{hierarchical_name = "with_unpack", name = "with_unpack", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.source <{hierarchical_name = "with_unpack.source", lifetime = 1 : i32, name = "source", node_id = 5 : i64, semantic_type = !talos.queue<!talos.integral<8, false, false, 7 : 0, byte>, 0>}> {
        }
        talos.sv.symbol.variable @s6.header <{hierarchical_name = "with_unpack.header", lifetime = 1 : i32, name = "header", node_id = 6 : i64, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s7.length <{hierarchical_name = "with_unpack.length", lifetime = 1 : i32, name = "length", node_id = 7 : i64, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s8.data <{hierarchical_name = "with_unpack.data", lifetime = 1 : i32, name = "data", node_id = 8 : i64, semantic_type = !talos.dynarray<!talos.integral<8, false, false, 7 : 0, byte>>}> {
        }
        talos.sv.symbol.variable @s9.crc <{hierarchical_name = "with_unpack.crc", lifetime = 1 : i32, name = "crc", node_id = 9 : i64, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "with_unpack", node_id = 10 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
              talos.sv.expression.streaming <{bitstream_width = 96 : i64, is_fixed_size = false, node_id = 13 : i64, semantic_type = !talos.void, slice_size = 0 : i64, stream_count = 4 : i64, stream_with_flags = array<i64: 0, 0, 1, 0>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "with_unpack.header", referenced_symbol = @s1.$root::@s3.with_unpack::@s4.with_unpack::@s6.header, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "with_unpack.length", referenced_symbol = @s1.$root::@s3.with_unpack::@s4.with_unpack::@s7.length, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "with_unpack.data", referenced_symbol = @s1.$root::@s3.with_unpack::@s4.with_unpack::@s8.data, semantic_type = !talos.dynarray<!talos.integral<8, false, false, 7 : 0, byte>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.range_select <{node_id = 17 : i64, selection_kind = 1 : i32, semantic_type = !talos.queue<!talos.integral<8, false, false, 7 : 0, byte>, 0>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "with_unpack.data", referenced_symbol = @s1.$root::@s3.with_unpack::@s4.with_unpack::@s8.data, semantic_type = !talos.dynarray<!talos.integral<8, false, false, 7 : 0, byte>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "with_unpack.length", referenced_symbol = @s1.$root::@s3.with_unpack::@s4.with_unpack::@s7.length, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "with_unpack.crc", referenced_symbol = @s1.$root::@s3.with_unpack::@s4.with_unpack::@s9.crc, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "with_unpack.source", referenced_symbol = @s1.$root::@s3.with_unpack::@s4.with_unpack::@s5.source, semantic_type = !talos.queue<!talos.integral<8, false, false, 7 : 0, byte>, 0>}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}
