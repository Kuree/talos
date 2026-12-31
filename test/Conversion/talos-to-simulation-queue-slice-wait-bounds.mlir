// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.10.1, 11.4.14.4: both bounds of a queue slice and both
// bounds/widths of a streaming with-range are run-time expressions and appear
// in inferred waits for always_comb, always_latch, and @*.

!int = !talos.integral<32, true, false, 31 : 0, int>
!queue = !talos.queue<!int, 0>
!arr4 = !talos.ranged_unpacked_array<0 : 3 x !int>
!vec128 = !talos.ranged_packed_array<127 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !queue}> {}
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !arr4}> {}
        talos.sv.symbol.variable @s7.lo <{hierarchical_name = "top.lo", lifetime = 1 : i32, name = "lo", node_id = 7 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s8.hi <{hierarchical_name = "top.hi", lifetime = 1 : i32, name = "hi", node_id = 8 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s9.w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 9 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @s10.outq <{hierarchical_name = "top.outq", lifetime = 1 : i32, name = "outq", node_id = 10 : i64, semantic_type = !queue}> {}
        talos.sv.symbol.variable @s11.starq <{hierarchical_name = "top.starq", lifetime = 1 : i32, name = "starq", node_id = 11 : i64, semantic_type = !queue}> {}
        talos.sv.symbol.variable @s12.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 12 : i64, semantic_type = !vec128}> {}
        talos.sv.symbol.variable @s13.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 13 : i64, semantic_type = !vec128}> {}

        // always_comb outq = q[lo:hi];
        talos.sv.symbol.procedural_block @s20 <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !queue}> {
              talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.outq", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.outq, semantic_type = !queue}> {}
              talos.sv.expression.range_select <{node_id = 24 : i64, selection_kind = 0 : i32, semantic_type = !queue}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> {}
                talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.lo", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.lo, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.hi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hi, semantic_type = !int}> {}
              }
            }
          }
        }

        // always @* starq = q[lo:hi];
        talos.sv.symbol.procedural_block @s30 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 31 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 32 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 33 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 34 : i64, semantic_type = !queue}> {
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.starq", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.starq, semantic_type = !queue}> {}
                talos.sv.expression.range_select <{node_id = 36 : i64, selection_kind = 0 : i32, semantic_type = !queue}> {
                  talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !queue}> {}
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.lo", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.lo, semantic_type = !int}> {}
                  talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.hi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hi, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // always_comb y = {>>{a with [lo:hi]}};
        talos.sv.symbol.procedural_block @s40 <{hierarchical_name = "top", node_id = 40 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !vec128}> {
              talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.y, semantic_type = !vec128}> {}
              talos.sv.expression.streaming <{bitstream_width = 0 : i64, is_fixed_size = false, node_id = 44 : i64, semantic_type = !talos.void, slice_size = 1 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 1>}> {
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !arr4}> {}
                talos.sv.expression.range_select <{node_id = 46 : i64, selection_kind = 0 : i32, semantic_type = !arr4}> {
                  talos.sv.expression.empty_argument <{node_id = 47 : i64, semantic_type = !talos.void}> {}
                  talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.lo", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.lo, semantic_type = !int}> {}
                  talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.hi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hi, semantic_type = !int}> {}
                }
              }
            }
          }
        }

        // always_comb z = {>>{a with [lo +: w]}};
        talos.sv.symbol.procedural_block @s50 <{hierarchical_name = "top", node_id = 50 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 52 : i64, semantic_type = !vec128}> {
              talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.z, semantic_type = !vec128}> {}
              talos.sv.expression.streaming <{bitstream_width = 0 : i64, is_fixed_size = false, node_id = 54 : i64, semantic_type = !talos.void, slice_size = 1 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 1>}> {
                talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !arr4}> {}
                talos.sv.expression.range_select <{node_id = 56 : i64, selection_kind = 1 : i32, semantic_type = !arr4}> {
                  talos.sv.expression.empty_argument <{node_id = 57 : i64, semantic_type = !talos.void}> {}
                  talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.lo", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.lo, semantic_type = !int}> {}
                  talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.w, semantic_type = !int}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %arg1: !simulation.ref<!simulation.queue<i32, 0>> {{.*}}simulation.descriptor_id = 0 : i64
// CHECK-SAME: %arg2: !simulation.ref<i32> {{.*}}simulation.descriptor_id = 2 : i64
// CHECK-SAME: %arg3: !simulation.ref<i32> {{.*}}simulation.descriptor_id = 3 : i64
// CHECK: simulation.suspend.any %arg1, %arg2, %arg3

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %arg1: !simulation.ref<!simulation.queue<i32, 0>> {{.*}}simulation.descriptor_id = 0 : i64
// CHECK-SAME: %arg2: !simulation.ref<i32> {{.*}}simulation.descriptor_id = 2 : i64
// CHECK-SAME: %arg3: !simulation.ref<i32> {{.*}}simulation.descriptor_id = 3 : i64
// CHECK: simulation.suspend.any %arg1, %arg2, %arg3

// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %arg1: !simulation.ref<!simulation.unpacked_array<0 : 3 x i32>> {{.*}}simulation.descriptor_id = 1 : i64
// CHECK-SAME: %arg2: !simulation.ref<i32> {{.*}}simulation.descriptor_id = 2 : i64
// CHECK-SAME: %arg3: !simulation.ref<i32> {{.*}}simulation.descriptor_id = 3 : i64
// CHECK: simulation.suspend.any %arg1, %arg2, %arg3

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %arg1: !simulation.ref<!simulation.unpacked_array<0 : 3 x i32>> {{.*}}simulation.descriptor_id = 1 : i64
// CHECK-SAME: %arg2: !simulation.ref<i32> {{.*}}simulation.descriptor_id = 2 : i64
// CHECK-SAME: %arg3: !simulation.ref<i32> {{.*}}simulation.descriptor_id = 4 : i64
// CHECK: simulation.suspend.any %arg1, %arg2, %arg3
