// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 11.4.14 makes a fixed unpacked array of bit-stream types a
// bit-stream type, so `{<<{dst}}` is a legal assignment target: the stream is
// laid into the array's elements in the left-to-right order the pack direction
// flattens them.
//
// 11.4.14.3 also fixes which bits reach it -- "if the source expression
// contains more bits than are needed, the appropriate number of bits shall be
// consumed from its left (most significant) end". The eight-bit source here
// feeds a six-bit target, so the left-to-right reordering covers those six
// leading bits and not the whole source; reordering all eight first and taking
// the front of the result would hand the target the source's *trailing* bits
// instead.

module {
  talos.sv.symbol.definition @s0.t <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.t <{hierarchical_name = "t", is_uninstantiated = false, name = "t", node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t}> {
      talos.sv.symbol.instance_body @s4.t <{hierarchical_name = "t", name = "t", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.dst <{hierarchical_name = "t.dst", lifetime = 1 : i32, name = "dst", node_id = 5 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {
        }
        talos.sv.symbol.variable @s6.src <{hierarchical_name = "t.src", lifetime = 1 : i32, name = "src", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "t", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                talos.sv.expression.streaming <{bitstream_width = 6 : i64, is_fixed_size = true, node_id = 11 : i64, semantic_type = !talos.void, slice_size = 1 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 0>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "t.dst", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.dst, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "t.src", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.src, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

// The six leading source bits are concatenated from low to high.
// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[PACKED:.*]] = simulation.packed.flatten {{.*}} -> !simulation.logic<8>
// CHECK-NEXT: %[[BIT2:.*]] = simulation.logic.extract %[[PACKED]] from 2 : !simulation.logic<8> -> !simulation.logic<1>
// CHECK-NEXT: %[[BIT3:.*]] = simulation.logic.extract %[[PACKED]] from 3 : !simulation.logic<8> -> !simulation.logic<1>
// CHECK-NEXT: %[[BIT4:.*]] = simulation.logic.extract %[[PACKED]] from 4 : !simulation.logic<8> -> !simulation.logic<1>
// CHECK-NEXT: %[[BIT5:.*]] = simulation.logic.extract %[[PACKED]] from 5 : !simulation.logic<8> -> !simulation.logic<1>
// CHECK-NEXT: %[[BIT6:.*]] = simulation.logic.extract %[[PACKED]] from 6 : !simulation.logic<8> -> !simulation.logic<1>
// CHECK-NEXT: %[[BIT7:.*]] = simulation.logic.extract %[[PACKED]] from 7 : !simulation.logic<8> -> !simulation.logic<1>
// CHECK-NEXT: %[[REVERSED:.*]] = simulation.logic.concat %[[BIT2]], %[[BIT3]], %[[BIT4]], %[[BIT5]], %[[BIT6]], %[[BIT7]] {{.*}} -> !simulation.logic<6>

// The fixed aggregate is imported through one compact repeat-aware plan. This
// keeps wide target lowering independent of its element count.
// CHECK-COUNT-1: simulation.aggregate.import_bitstream %[[REVERSED]]
// CHECK-SAME: plan [5407724624, 2, 6, 6, 4294967298, 0, 3, 2, 2, 2,
// CHECK-SAME: 3, 0, 2, 0, 0, 2]
// CHECK-SAME: -> !simulation.unpacked_array<0 : 2 x !simulation.packed_array<1 : 0 x !simulation.logic<1>>>
