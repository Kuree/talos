// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// 5.7.1, 6.16.2, 7.4.5, 7.8.4, 7.8.5, 7.10.2, 10-1, 11.4.14.4:
// Unified index/key lowering: empty assoc exists(logic) checks null without
// allocating; composite keys (struct, union, unpacked array) validate 4-state
// leaves; unbased '1 fills -1 for queue/string methods; streaming `with` checks
// 4-state index validity.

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
!us = !talos.source_aggregate<"S", false, false, false, false, false, false, 0, 128, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !w65}]>
!uu = !talos.source_aggregate<"U", false, true, false, false, false, false, 0, 128, 64, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !w80}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !w80}]>
!ua = !talos.ranged_unpacked_array<0 : 1 x !w129>
!ai = !talos.assoc<!int, !int, false>
!as = !talos.assoc<!us, !int, false>
!au = !talos.assoc<!uu, !int, false>
!aa = !talos.assoc<!ua, !int, false>
!q = !talos.queue<!int, 0>
!str = !talos.string

talos.sv.symbol.root @r <{hierarchical_name = "r", name = "$root", node_id = 1 : i64}> {
  talos.sv.symbol.instance @t <{hierarchical_name = "t", name = "t", node_id = 2 : i64}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
      talos.sv.symbol.variable @h <{hierarchical_name = "t.h", lifetime = 1 : i32, name = "h", node_id = 10 : i64, semantic_type = !ai}> {}
      talos.sv.symbol.variable @hs <{hierarchical_name = "t.hs", lifetime = 1 : i32, name = "hs", node_id = 11 : i64, semantic_type = !as}> {}
      talos.sv.symbol.variable @hu <{hierarchical_name = "t.hu", lifetime = 1 : i32, name = "hu", node_id = 12 : i64, semantic_type = !au}> {}
      talos.sv.symbol.variable @ha <{hierarchical_name = "t.ha", lifetime = 1 : i32, name = "ha", node_id = 13 : i64, semantic_type = !aa}> {}
      talos.sv.symbol.variable @i32 <{hierarchical_name = "t.i32", lifetime = 1 : i32, name = "i32", node_id = 14 : i64, semantic_type = !w32}> {}
      talos.sv.symbol.variable @ks <{hierarchical_name = "t.ks", lifetime = 1 : i32, name = "ks", node_id = 15 : i64, semantic_type = !us}> {}
      talos.sv.symbol.variable @ku <{hierarchical_name = "t.ku", lifetime = 1 : i32, name = "ku", node_id = 16 : i64, semantic_type = !uu}> {}
      talos.sv.symbol.variable @ka <{hierarchical_name = "t.ka", lifetime = 1 : i32, name = "ka", node_id = 17 : i64, semantic_type = !ua}> {}
      talos.sv.symbol.variable @q <{hierarchical_name = "t.q", lifetime = 1 : i32, name = "q", node_id = 18 : i64, semantic_type = !q}> {}
      talos.sv.symbol.variable @s <{hierarchical_name = "t.s", lifetime = 1 : i32, name = "s", node_id = 19 : i64, semantic_type = !str}> {}
      talos.sv.symbol.variable @arr <{hierarchical_name = "t.arr", lifetime = 1 : i32, name = "arr", node_id = 20 : i64, semantic_type = !u2}> {}
      talos.sv.symbol.variable @i4 <{hierarchical_name = "t.i4", lifetime = 1 : i32, name = "i4", node_id = 21 : i64, semantic_type = !w4}> {}
      talos.sv.symbol.variable @o <{hierarchical_name = "t.o", lifetime = 1 : i32, name = "o", node_id = 22 : i64, semantic_type = !int}> {}
      talos.sv.symbol.variable @ob <{hierarchical_name = "t.ob", lifetime = 1 : i32, name = "ob", node_id = 23 : i64, semantic_type = !byte}> {}

      // Empty assoc exists(logic[31:0]) and composite keys (65b struct, 80b
      // union, 129b unpacked array) check null/4-state leaves without allocating.
      // CHECK-LABEL: simulation.func private @unit_0(
      // CHECK-NOT: simulation.assoc.create
      // CHECK: simulation.managed.is_null %{{.+}} : (!simulation.assoc_array<i32, i32, true, false>) -> i1
      // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<32>, !simulation.logic<32>) -> i1
      // CHECK: simulation.assoc.exists %{{.+}}, %{{.+}} : (!simulation.assoc_array<i32, i32, true, false>, !simulation.logic<32>) -> i1
      // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<65>, !simulation.logic<65>) -> i1
      // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<80>, !simulation.logic<80>) -> i1
      // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<80>, !simulation.logic<80>) -> i1
      // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<129>, !simulation.logic<129>) -> i1
      // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<129>, !simulation.logic<129>) -> i1
      talos.sv.symbol.procedural_block @p0 <{hierarchical_name = "t", node_id = 30 : i64, procedure_kind = 0 : i32}> {
        talos.sv.statement.list <{node_id = 31 : i64}> {
          talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 33 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !int}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "exists", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 35 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "t.h", referenced_symbol = @r::@t::@b::@h, semantic_type = !ai}> {}
                talos.sv.expression.conversion <{node_id = 37 : i64, semantic_type = !int}> attributes {is_implicit = true} {
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "t.i32", referenced_symbol = @r::@t::@b::@i32, semantic_type = !w32}> {}
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 40 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !int}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "exists", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 43 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "t.hs", referenced_symbol = @r::@t::@b::@hs, semantic_type = !as}> {}
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "t.ks", referenced_symbol = @r::@t::@b::@ks, semantic_type = !us}> {}
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 46 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !int}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "exists", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 49 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "t.hu", referenced_symbol = @r::@t::@b::@hu, semantic_type = !au}> {}
                talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "t.ku", referenced_symbol = @r::@t::@b::@ku, semantic_type = !uu}> {}
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 52 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 53 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "t.o", referenced_symbol = @r::@t::@b::@o, semantic_type = !int}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "exists", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 55 : i64, semantic_type = !int, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "t.ha", referenced_symbol = @r::@t::@b::@ha, semantic_type = !aa}> {}
                talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "t.ka", referenced_symbol = @r::@t::@b::@ka, semantic_type = !ua}> {}
              }
            }
          }
        }
      }

      // Unbased '1 fills -1 for queue delete/insert and string select;
      // streaming `with` validates 4-state index.
      // CHECK-LABEL: simulation.func private @unit_1(
      // CHECK: simulation.queue.delete %{{.+}}[%c-1_i64{{[^]]*}}]
      // CHECK: simulation.queue.insert %{{.+}} into %{{.+}}[%c-1_i64{{[^]]*}}]
      // CHECK: simulation.string.getc %{{.+}}, %c-1_i64
      // CHECK: simulation.logic.compare case_eq %{{.+}}, %{{.+}} : (!simulation.logic<4>, !simulation.logic<4>) -> i1
      // CHECK: cf.cond_br %{{.+}}, ^bb{{[0-9]+}}, ^bb{{[0-9]+}}
      talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "t", node_id = 60 : i64, procedure_kind = 0 : i32}> {
        talos.sv.statement.list <{node_id = 61 : i64}> {
          talos.sv.statement.expression_statement <{node_id = 62 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "delete", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 63 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "t.q", referenced_symbol = @r::@t::@b::@q, semantic_type = !q}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "1'b1", node_id = 65 : i64, semantic_type = !bit}> {}
            }
          }
          talos.sv.statement.expression_statement <{node_id = 66 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "insert", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = true, is_super_class = false, is_system_call = true, node_id = 67 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "t.q", referenced_symbol = @r::@t::@b::@q, semantic_type = !q}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "1'b1", node_id = 69 : i64, semantic_type = !bit}> {}
              talos.sv.expression.integer_literal <{constant_value = "9", node_id = 70 : i64, semantic_type = !int}> {}
            }
          }
          talos.sv.statement.expression_statement <{node_id = 71 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 72 : i64, semantic_type = !byte}> {
              talos.sv.expression.named_value <{node_id = 73 : i64, referenced_path = "t.ob", referenced_symbol = @r::@t::@b::@ob, semantic_type = !byte}> {}
              talos.sv.expression.element_select <{node_id = 74 : i64, semantic_type = !byte}> {
                talos.sv.expression.named_value <{node_id = 75 : i64, referenced_path = "t.s", referenced_symbol = @r::@t::@b::@s, semantic_type = !str}> {}
                talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "1'b1", node_id = 76 : i64, semantic_type = !bit}> {}
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 77 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 78 : i64, semantic_type = !byte}> {
              talos.sv.expression.named_value <{node_id = 79 : i64, referenced_path = "t.ob", referenced_symbol = @r::@t::@b::@ob, semantic_type = !byte}> {}
              talos.sv.expression.streaming <{bitstream_width = 0 : i64, is_fixed_size = false, node_id = 80 : i64, semantic_type = !talos.void, slice_size = 0 : i64, stream_count = 1 : i64, stream_with_flags = array<i64: 1>}> {
                talos.sv.expression.named_value <{node_id = 81 : i64, referenced_path = "t.arr", referenced_symbol = @r::@t::@b::@arr, semantic_type = !u2}> {}
                talos.sv.expression.element_select <{node_id = 82 : i64, semantic_type = !byte}> {
                  talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "t.arr", referenced_symbol = @r::@t::@b::@arr, semantic_type = !u2}> {}
                  talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "t.i4", referenced_symbol = @r::@t::@b::@i4, semantic_type = !w4}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
