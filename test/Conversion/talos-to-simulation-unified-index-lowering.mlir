// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// 5.7.1, 6.16.2, 7.4.5, 7.8.4, 7.8.5, 7.10.2, 10-1, 11.4.14.4.
// Unified index/key lowering:
//  - empty associative exists(logic) checks null before allocation;
//  - composite keys (unpacked struct, array, union) validate 4-state leaves
//    and honor constant_invalid_index without allocating;
//  - unbased '1 fills 32-bit signed integer (-1) for queue/string methods;
//  - streaming with checks four-state validity before range operations;
//  - mandatory elaboration net target call with X/Z never runs at run time.

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!byte = !talos.integral<8, false, false, 7 : 0, byte>
!int = !talos.integral<32, true, false, 31 : 0, int>
!w4 = !talos.ranged_packed_array<3 : 0 x !logic>
!w32 = !talos.ranged_packed_array<31 : 0 x !logic>
!w65 = !talos.ranged_packed_array<64 : 0 x !logic>
!w80 = !talos.ranged_packed_array<79 : 0 x !logic>
!w129 = !talos.ranged_packed_array<128 : 0 x !logic>
!u2 = !talos.ranged_unpacked_array<0 : 1 x !byte>
!us = !talos.source_aggregate<"S", false, false, false, false, false, false, 0, 128, 64, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !w65}]>
!uu = !talos.source_aggregate<"U", false, true, false, false, false, false, 0, 128, 64, 0, [
  {name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !w80},
  {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !w80}]>
!ua = !talos.ranged_unpacked_array<0 : 1 x !w129>
!aint = !talos.assoc<!int, !int, false>
!aus = !talos.assoc<!us, !int, false>
!auu = !talos.assoc<!uu, !int, false>
!aua = !talos.assoc<!ua, !int, false>
!queue = !talos.queue<!int, 0>
!str = !talos.string

module {
  talos.sv.symbol.root @r <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @h <{hierarchical_name = "top.h", lifetime = 1 : i32, name = "h", node_id = 10 : i64, semantic_type = !aint}> {}
        talos.sv.symbol.variable @hs <{hierarchical_name = "top.hs", lifetime = 1 : i32, name = "hs", node_id = 11 : i64, semantic_type = !aus}> {}
        talos.sv.symbol.variable @hu <{hierarchical_name = "top.hu", lifetime = 1 : i32, name = "hu", node_id = 12 : i64, semantic_type = !auu}> {}
        talos.sv.symbol.variable @ha <{hierarchical_name = "top.ha", lifetime = 1 : i32, name = "ha", node_id = 13 : i64, semantic_type = !aua}> {}
        talos.sv.symbol.variable @idx32 <{hierarchical_name = "top.idx32", lifetime = 1 : i32, name = "idx32", node_id = 14 : i64, semantic_type = !w32}> {}
        talos.sv.symbol.variable @ks <{hierarchical_name = "top.ks", lifetime = 1 : i32, name = "ks", node_id = 15 : i64, semantic_type = !us}> {}
        talos.sv.symbol.variable @ku <{hierarchical_name = "top.ku", lifetime = 1 : i32, name = "ku", node_id = 16 : i64, semantic_type = !uu}> {}
        talos.sv.symbol.variable @ka <{hierarchical_name = "top.ka", lifetime = 1 : i32, name = "ka", node_id = 17 : i64, semantic_type = !ua}> {}
        talos.sv.symbol.variable @q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 18 : i64, semantic_type = !queue}> {}
        talos.sv.symbol.variable @s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 19 : i64, semantic_type = !str}> {}
        talos.sv.symbol.variable @arr <{hierarchical_name = "top.arr", lifetime = 1 : i32, name = "arr", node_id = 20 : i64, semantic_type = !u2}> {}
        talos.sv.symbol.variable @idx4 <{hierarchical_name = "top.idx4", lifetime = 1 : i32, name = "idx4", node_id = 21 : i64, semantic_type = !w4}> {}
        talos.sv.symbol.variable @out <{hierarchical_name = "top.out", lifetime = 1 : i32, name = "out", node_id = 22 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @outb <{hierarchical_name = "top.outb", lifetime = 1 : i32, name = "outb", node_id = 23 : i64, semantic_type = !byte}> {}

        // Empty associative exists(logic[31:0]) must not allocate an array.
        // CHECK-LABEL: simulation.func private @unit_0(
        // CHECK-NOT: simulation.assoc.create
        // CHECK: simulation.managed.is_null %{{.+}} : (!simulation.assoc_array<i32, i32, true, false>) -> i1
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<32>, !simulation.logic<32>) -> i1
        // CHECK: simulation.assoc.exists %{{.+}}, %{{.+}} : (!simulation.assoc_array<i32, i32, true, false>, !simulation.logic<32>) -> i1
        talos.sv.symbol.procedural_block @exists_empty <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.out", referenced_symbol = @r::@top::@body::@out, semantic_type = !int}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "exists", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 34 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.h", referenced_symbol = @r::@top::@body::@h, semantic_type = !aint}> {}
                talos.sv.expression.conversion <{node_id = 36 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.idx32", referenced_symbol = @r::@top::@body::@idx32, semantic_type = !w32}> {}
                }
              }
            }
          }
        }

        // Composite keys validate 65-bit struct leaf, 80-bit union leaves, and
        // 129-bit unpacked array elements before probing.
        // CHECK-LABEL: simulation.func private @unit_1(
        // CHECK-NOT: simulation.assoc.create
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<65>, !simulation.logic<65>) -> i1
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<80>, !simulation.logic<80>) -> i1
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<80>, !simulation.logic<80>) -> i1
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<129>, !simulation.logic<129>) -> i1
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<129>, !simulation.logic<129>) -> i1
        talos.sv.symbol.procedural_block @composite_keys <{hierarchical_name = "top", node_id = 40 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 41 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 43 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.out", referenced_symbol = @r::@top::@body::@out, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "exists", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 45 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.hs", referenced_symbol = @r::@top::@body::@hs, semantic_type = !aus}> {}
                  talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.ks", referenced_symbol = @r::@top::@body::@ks, semantic_type = !us}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 48 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 49 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.out", referenced_symbol = @r::@top::@body::@out, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "exists", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 51 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.hu", referenced_symbol = @r::@top::@body::@hu, semantic_type = !auu}> {}
                  talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.ku", referenced_symbol = @r::@top::@body::@ku, semantic_type = !uu}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 54 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 55 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.out", referenced_symbol = @r::@top::@body::@out, semantic_type = !int}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "exists", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 57 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.ha", referenced_symbol = @r::@top::@body::@ha, semantic_type = !aua}> {}
                  talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.ka", referenced_symbol = @r::@top::@body::@ka, semantic_type = !ua}> {}
                }
              }
            }
          }
        }

        // Unbased '1 fills 32-bit signed integer (-1) for queue delete/insert
        // and string bracket select; streaming with checks 4-state index.
        // CHECK-LABEL: simulation.func private @unit_2(
        // CHECK: simulation.queue.delete %{{.+}}[%c-1_i64{{[^]]*}}]
        // CHECK: simulation.queue.insert %{{.+}} into %{{.+}}[%c-1_i64{{[^]]*}}]
        // CHECK: simulation.string.getc %{{.+}}, %c-1_i64
        // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<4>, !simulation.logic<4>) -> i1
        // CHECK: cf.cond_br %{{.+}}, ^bb{{[0-9]+}}, ^bb{{[0-9]+}}
        talos.sv.symbol.procedural_block @fill_and_stream <{hierarchical_name = "top", node_id = 60 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 61 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 62 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "delete", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 63 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.q", referenced_symbol = @r::@top::@body::@q, semantic_type = !queue}> {}
                talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "1'b1", node_id = 65 : i64, semantic_type = !bit}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 66 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "insert", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 67 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.q", referenced_symbol = @r::@top::@body::@q, semantic_type = !queue}> {}
                talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "1'b1", node_id = 69 : i64, semantic_type = !bit}> {}
                talos.sv.expression.integer_literal <{constant_value = "9", node_id = 70 : i64, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 71 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 72 : i64, semantic_type = !byte}> {
                talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "top.outb", referenced_symbol = @r::@top::@body::@outb, semantic_type = !byte}> {}
                talos.sv.expression.element_select <{node_id = 74 : i64, semantic_type = !byte}> {
                  talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "top.s", referenced_symbol = @r::@top::@body::@s, semantic_type = !str}> {}
                  talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "1'b1", node_id = 76 : i64, semantic_type = !bit}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 77 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 78 : i64, semantic_type = !byte}> {
                talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "top.outb", referenced_symbol = @r::@top::@body::@outb, semantic_type = !byte}> {}
                talos.sv.expression.streaming <{bitstream_width = 0 : i64, is_fixed_size = false, node_id = 80 : i64, semantic_type = !talos.void, slice_size = 0 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 1>}> {
                  talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "top.arr", referenced_symbol = @r::@top::@body::@arr, semantic_type = !u2}> {}
                  talos.sv.expression.element_select <{node_id = 82 : i64, semantic_type = !byte}> {
                    talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "top.arr", referenced_symbol = @r::@top::@body::@arr, semantic_type = !u2}> {}
                    talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "top.idx4", referenced_symbol = @r::@top::@body::@idx4, semantic_type = !w4}> {}
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
