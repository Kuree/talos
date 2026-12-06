// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 10.8 and 23.3.3 make an output-port connection an
// assignment-like continuous assignment. Clause 11.4.14.3 therefore permits
// its external lvalue to be a streaming concatenation.
module {
  talos.sv.symbol.definition @child_def <{definition_kind = 0 : i32, hierarchical_name = "child", name = "child", node_id = 0 : i64}> {
  }
  talos.sv.symbol.definition @top_def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 3 : i64}> {
    }
    talos.sv.symbol.instance @top_i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, referenced_path = "top", referenced_symbol = @top_def}> {
      talos.sv.symbol.instance_body @top_b <{hierarchical_name = "top", name = "top", node_id = 5 : i64}> {
        talos.sv.symbol.variable @dst <{hierarchical_name = "top.dst", lifetime = 1 : i32, name = "dst", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {
        }
        talos.sv.symbol.instance @child_i <{hierarchical_name = "top.child", is_uninstantiated = false, name = "child", node_id = 7 : i64, referenced_path = "child", referenced_symbol = @child_def}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 1 : i32, formal_name = "out", formal_ordinal = 0 : i64, formal_path = "top.child.out", formal_symbol = @root::@top_i::@top_b::@child_i::@child_b::@out_p, formal_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, internal_path = "top.child.out", internal_symbol = @root::@top_i::@top_b::@child_i::@child_b::@out_v, is_ansi = true, is_net = false, node_id = 8 : i64, provenance = 0 : i32}> {
          } {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !talos.void}> {
              talos.sv.expression.streaming <{bitstream_width = 8 : i64, is_fixed_size = true, node_id = 10 : i64, semantic_type = !talos.void, slice_size = 0 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 0>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.dst", referenced_symbol = @root::@top_i::@top_b::@dst, semantic_type = !talos.ranged_unpacked_array<0 : 1 x !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {
                }
              }
              talos.sv.expression.empty_argument <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
              }
            }
          }
          talos.sv.symbol.instance_body @child_b <{hierarchical_name = "top.child", name = "child", node_id = 13 : i64}> {
            talos.sv.symbol.port @out_p <{direction = 1 : i32, hierarchical_name = "top.child.out", name = "out", node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
            talos.sv.symbol.variable @out_v <{hierarchical_name = "top.child.out", lifetime = 1 : i32, name = "out", node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.code_unit.decl {{[0-9]+}} in {{[0-9]+}} port_output
// CHECK: %[[OUT:.*]] = simulation.ref.load %arg2
// CHECK-NEXT: %[[PACKED:.*]] = simulation.packed.flatten %[[OUT]] {{.*}} -> !simulation.logic<8>
// CHECK-NEXT: %[[VALUE:.*]] = simulation.aggregate.import_bitstream %[[PACKED]]
// CHECK-NEXT: simulation.ref.store %[[VALUE]] to %arg1 {simulation.continuous_store}
// CHECK-NOT: talos.sv.
