// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.10.1, 11.4.14.4: both bounds of a queue slice and both
// bounds/widths of a streaming with-range appear in inferred waits for
// always_comb and @*.

!int = !talos.integral<32, true, false, 31 : 0, int>
!q = !talos.queue<!int, 0>
!arr = !talos.ranged_unpacked_array<0 : 3 x !int>
!v128 = !talos.ranged_packed_array<127 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>

talos.sv.symbol.definition @dt <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {}
talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
  talos.sv.symbol.instance @t <{hierarchical_name = "t", name = "t", node_id = 3 : i64, referenced_path = "t", referenced_symbol = @dt}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 4 : i64}> {
      talos.sv.symbol.variable @q <{hierarchical_name = "t.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !q}> {}
      talos.sv.symbol.variable @a <{hierarchical_name = "t.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !arr}> {}
      talos.sv.symbol.variable @lo <{hierarchical_name = "t.lo", lifetime = 1 : i32, name = "lo", node_id = 7 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @hi <{hierarchical_name = "t.hi", lifetime = 1 : i32, name = "hi", node_id = 8 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @w <{hierarchical_name = "t.w", lifetime = 1 : i32, name = "w", node_id = 9 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @oq <{hierarchical_name = "t.oq", lifetime = 1 : i32, name = "oq", node_id = 10 : i64, semantic_type = !q}> {}
      talos.sv.symbol.variable @sq <{hierarchical_name = "t.sq", lifetime = 1 : i32, name = "sq", node_id = 11 : i64, semantic_type = !q}> {}
      talos.sv.symbol.variable @y <{hierarchical_name = "t.y", lifetime = 1 : i32, name = "y", node_id = 12 : i64, semantic_type = !v128}> {}
      talos.sv.symbol.variable @z <{hierarchical_name = "t.z", lifetime = 1 : i32, name = "z", node_id = 13 : i64, semantic_type = !v128}> {}

      // always_comb oq = q[lo:hi];
      talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "t", node_id = 20 : i64, procedure_kind = 3 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !q}> {
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "t.oq", referenced_symbol = @r::@t::@b::@oq, semantic_type = !q}> {}
            talos.sv.expression.range_select <{node_id = 24 : i64, selection_kind = 0 : i32, semantic_type = !q}> {
              talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "t.q", referenced_symbol = @r::@t::@b::@q, semantic_type = !q}> {}
              talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "t.lo", referenced_symbol = @r::@t::@b::@lo, semantic_type = !int}> {}
              talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "t.hi", referenced_symbol = @r::@t::@b::@hi, semantic_type = !int}> {}
            }
          }
        }
      }
      // always @* sq = q[lo:hi];
      talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "t", node_id = 30 : i64, procedure_kind = 2 : i32}> {
        talos.sv.statement.timed <{node_id = 31 : i64}> {
          talos.sv.timing.implicit_event <{node_id = 32 : i64}> {}
          talos.sv.statement.expression_statement <{node_id = 33 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 34 : i64, semantic_type = !q}> {
              talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "t.sq", referenced_symbol = @r::@t::@b::@sq, semantic_type = !q}> {}
              talos.sv.expression.range_select <{node_id = 36 : i64, selection_kind = 0 : i32, semantic_type = !q}> {
                talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "t.q", referenced_symbol = @r::@t::@b::@q, semantic_type = !q}> {}
                talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "t.lo", referenced_symbol = @r::@t::@b::@lo, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "t.hi", referenced_symbol = @r::@t::@b::@hi, semantic_type = !int}> {}
              }
            }
          }
        }
      }
      // always_comb y = {>>{a with [lo:hi]}};
      talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "t", node_id = 40 : i64, procedure_kind = 3 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !v128}> {
            talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "t.y", referenced_symbol = @r::@t::@b::@y, semantic_type = !v128}> {}
            talos.sv.expression.streaming <{bitstream_width = 0 : i64, is_fixed_size = false, node_id = 44 : i64, semantic_type = !talos.void, slice_size = 1 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 1>}> {
              talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !arr}> {}
              talos.sv.expression.range_select <{node_id = 46 : i64, selection_kind = 0 : i32, semantic_type = !arr}> {
                talos.sv.expression.empty_argument <{node_id = 47 : i64, semantic_type = !talos.void}> {}
                talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "t.lo", referenced_symbol = @r::@t::@b::@lo, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "t.hi", referenced_symbol = @r::@t::@b::@hi, semantic_type = !int}> {}
              }
            }
          }
        }
      }
      // always_comb z = {>>{a with [lo +: w]}};
      talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "t", node_id = 50 : i64, procedure_kind = 3 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 51 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 52 : i64, semantic_type = !v128}> {
            talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "t.z", referenced_symbol = @r::@t::@b::@z, semantic_type = !v128}> {}
            talos.sv.expression.streaming <{bitstream_width = 0 : i64, is_fixed_size = false, node_id = 54 : i64, semantic_type = !talos.void, slice_size = 1 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 1>}> {
              talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "t.a", referenced_symbol = @r::@t::@b::@a, semantic_type = !arr}> {}
              talos.sv.expression.range_select <{node_id = 56 : i64, selection_kind = 1 : i32, semantic_type = !arr}> {
                talos.sv.expression.empty_argument <{node_id = 57 : i64, semantic_type = !talos.void}> {}
                talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "t.lo", referenced_symbol = @r::@t::@b::@lo, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "t.w", referenced_symbol = @r::@t::@b::@w, semantic_type = !int}> {}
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
