// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 11.4.14.2–11.4.14.3 (LRM lines 18807–18810 and
// 18823–18829) reverses the 24 five-bit blocks. The lowering may use
// small groups while preserving the original width of the result.

!wide = !talos.integral<120, false, false, 119 : 0, bit>

module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @src <{hierarchical_name = "top.src", lifetime = 1 : i32, name = "src", node_id = 5 : i64, semantic_type = !wide}> {
        }
        talos.sv.symbol.variable @dst <{hierarchical_name = "top.dst", lifetime = 1 : i32, name = "dst", node_id = 6 : i64, semantic_type = !wide}> {
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
              talos.sv.expression.streaming <{bitstream_width = 120 : i64, is_fixed_size = true, node_id = 10 : i64, semantic_type = !talos.void, slice_size = 5 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 0>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.dst", referenced_symbol = @root::@instance::@body::@dst, semantic_type = !wide}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.src", referenced_symbol = @root::@instance::@body::@src, semantic_type = !wide}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK-NOT: i{{(129|1[3-9][0-9]|[2-9][0-9][0-9]|[1-9][0-9]{3,})}}
// CHECK: simulation.ref.store {{.*}} : i120, !simulation.ref<i120>
