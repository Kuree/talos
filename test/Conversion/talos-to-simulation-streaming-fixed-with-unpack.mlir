// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 11.4.14.4 (LRM lines 18885–18896 and 18911–18912)
// evaluates the range at unpack and updates only its selected elements.
// The selected 16 bits come from the MSB end of the 24-bit source.

!byte = !talos.integral<8, false, false, 7 : 0, byte>
!idx = !talos.integral<32, true, false, 31 : 0, int>
!slice = !talos.ranged_unpacked_array<-2 : -1 x !byte>
!arr = !talos.ranged_unpacked_array<-3 : 0 x !byte>

module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @instance <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @src <{hierarchical_name = "top.src", lifetime = 1 : i32, name = "src", node_id = 5 : i64, semantic_type = !talos.integral<24, false, false, 23 : 0, bit>}> {
        }
        talos.sv.symbol.variable @dst <{hierarchical_name = "top.dst", lifetime = 1 : i32, name = "dst", node_id = 6 : i64, semantic_type = !arr}> {
        }
        talos.sv.symbol.procedural_block @initial <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
              talos.sv.expression.streaming <{bitstream_width = 16 : i64, is_fixed_size = true, node_id = 10 : i64, semantic_type = !talos.void, slice_size = 8 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 1>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.dst", referenced_symbol = @root::@instance::@body::@dst, semantic_type = !arr}> attributes {is_signed = false} {
                }
                talos.sv.expression.range_select <{node_id = 13 : i64, selection_kind = 0 : i32, semantic_type = !slice}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.dst", referenced_symbol = @root::@instance::@body::@dst, semantic_type = !arr}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "-2", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !idx}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "-1", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !idx}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.src", referenced_symbol = @root::@instance::@body::@src, semantic_type = !talos.integral<24, false, false, 23 : 0, bit>}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK: simulation.container.size
// CHECK: %[[WIDTH:.*]] = arith.constant {{.*}}16 : i64
// CHECK: arith.cmpi uge, {{.*}}, %[[WIDTH]] : i64
// CHECK: %[[ORDERED:.*]] = simulation.container.create
// CHECK: %[[INITIAL:.*]] = simulation.ref.load %[[REF:[a-zA-Z0-9_]+]] : !simulation.ref<!simulation.unpacked_array<-3 : 0 x i8>>
// CHECK: cf.br ^[[LOOP:bb[0-9]+]]({{.*}}, %[[INITIAL]] : i64, !simulation.unpacked_array<-3 : 0 x i8>)
// CHECK: ^[[LOOP]](%[[ORDINAL:.*]]: i64, %[[ARRAY:.*]]: !simulation.unpacked_array<-3 : 0 x i8>):
// CHECK: %[[COUNT:.*]] = arith.constant {{.*}}2 : i64
// CHECK: arith.cmpi ult, %[[ORDINAL]], %[[COUNT]] : i64
// CHECK: simulation.container.read %[[ORDERED]],
// CHECK: %[[WIDE:.*]] = arith.extui %[[ORDINAL]] : i64 to i66
// CHECK: %[[FIRST:.*]] = arith.constant {{.*}}-2 : i66
// CHECK: %[[INDEX:.*]] = arith.addi %[[WIDE]], %[[FIRST]] : i66
// CHECK: %[[UPDATED:.*]] = simulation.array.insert_dynamic {{.*}} into %[[ARRAY]][%[[INDEX]]]
// CHECK: cf.br ^[[LOOP]]({{.*}}, %[[UPDATED]] : i64, !simulation.unpacked_array<-3 : 0 x i8>)
// CHECK: simulation.ref.store %[[ARRAY]] to %[[REF]]
