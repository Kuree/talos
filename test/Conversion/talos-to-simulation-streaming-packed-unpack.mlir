// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--test-talos-edit-attributes=op=talos.sv.expression.streaming set={slice_size = 0 : i64}' '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=FORWARD

// IEEE 1800-2023 11.4.14.2–11.4.14.3 (LRM lines 18804–18810 and
// 18823–18829) consumes the high 24 bits. Reversing the three bytes
// in 0x12345678 unpacks 0x563412, and the forward control unpacks 0x123456.

module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @dst <{hierarchical_name = "top.dst", lifetime = 1 : i32, name = "dst", node_id = 6 : i64, semantic_type = !talos.integral<24, false, false, 23 : 0, bit>}> {
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
              talos.sv.expression.streaming <{bitstream_width = 24 : i64, is_fixed_size = true, node_id = 10 : i64, semantic_type = !talos.void, slice_size = 8 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 0>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.dst", referenced_symbol = @root::@instance::@body::@dst, semantic_type = !talos.integral<24, false, false, 23 : 0, bit>}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{node_id = 12 : i64, constant_value = "32'd305419896", is_declared_unsized = false, semantic_type = !talos.integral<32, false, false, 31 : 0, bit>}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[VALUE:.*]] = arith.constant {{.*}}5649426 : i24
// CHECK: simulation.ref.store %[[VALUE]] to {{.*}} : i24, !simulation.ref<i24>
// FORWARD-LABEL: simulation.func private @unit_0
// FORWARD: %[[VALUE:.*]] = arith.constant {{.*}}1193046 : i24
// FORWARD: simulation.ref.store %[[VALUE]] to {{.*}} : i24, !simulation.ref<i24>
