// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A pattern gives its variables values, which nothing writes later. A block
// waits for the variable that is matched, whether the pattern is in the block
// or in a function that it calls (IEEE 1800-2023 9.2.2.2.1, 9.4.2.2, 12.6).

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[U:[a-z0-9]+]]: !simulation.ref<!simulation.packed_union<
// CHECK: simulation.suspend.change %[[U]] to
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[P:[a-z0-9]+]]: !simulation.ref<!simulation.packed_struct<
// CHECK: simulation.suspend.change %[[P]] to
// CHECK-SAME: simulation.implicit_event_wait

!l = !talos.integral<1, false, true, 0 : 0, logic>
!l4 = !talos.ranged_packed_array<3 : 0 x !l>
!l8 = !talos.ranged_packed_array<7 : 0 x !l>
!u = !talos.source_aggregate<"t", true, true, true, false, true, false, 9, 9, 9, 1, [{name = "None", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.void}, {name = "A", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l8}]>
!p = !talos.source_aggregate<"t", true, false, false, false, true, false, 12, 12, 12, 0, [{name = "o", ordinal = 0 : i32, packed_offset = 8 : i64, type = !l4}, {name = "x", ordinal = 1 : i32, packed_offset = 0 : i64, type = !l8}]>

talos.sv.symbol.root @r <{node_id = 1 : i64}> {
  talos.sv.symbol.instance @t <{name = "t", node_id = 6 : i64}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 7 : i64}> {
      talos.sv.type.packed_union_type @tu <{node_id = 3 : i64, semantic_type = !u}> {
        talos.sv.symbol.field @f0 <{bit_offset = 0 : i64, field_index = 0 : i64, name = "None", node_id = 4 : i64, semantic_type = !talos.void}> {}
        talos.sv.symbol.field @f1 <{bit_offset = 0 : i64, field_index = 1 : i64, name = "A", node_id = 5 : i64, semantic_type = !l8}> {}
      }
      talos.sv.symbol.variable @u <{hierarchical_name = "t.u", lifetime = 1 : i32, node_id = 8 : i64, semantic_type = !u}> {}
      talos.sv.symbol.variable @p <{hierarchical_name = "t.p", lifetime = 1 : i32, node_id = 9 : i64, semantic_type = !p}> {}
      talos.sv.symbol.variable @y <{hierarchical_name = "t.y", lifetime = 1 : i32, node_id = 10 : i64, semantic_type = !l8}> {}
      talos.sv.symbol.variable @z <{hierarchical_name = "t.z", lifetime = 1 : i32, node_id = 11 : i64, semantic_type = !l8}> {}
      // Function matching tagged union u: always_comb waits for u.
      talos.sv.symbol.subroutine @f <{hierarchical_name = "t.f", node_id = 12 : i64, return_variable_path = "t.f.f", return_variable_symbol = @r::@t::@b::@f::@rf, semantic_type = !talos.subroutine<() -> !l8, false>, subroutine_kind = 0 : i32}> {
        talos.sv.statement.pattern_case <{check_kind = 0 : i32, condition_kind = 0 : i32, has_default = false, item_count = 1 : i64, item_filter_flags = array<i64: 0>, node_id = 13 : i64}> {
          talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "t.u", referenced_symbol = @r::@t::@b::@u, semantic_type = !u}> {}
          talos.sv.pattern.tagged <{field_ordinal = 1 : i64, node_id = 15 : i64, packed_offset = 0 : i64, referenced_path = ".A", referenced_symbol = @r::@t::@b::@tu::@f1}> {
            talos.sv.pattern.variable <{node_id = 16 : i64, referenced_path = "t.f.v", referenced_symbol = @r::@t::@b::@f::@sb1::@v}> {}
          }
          talos.sv.statement.block <{block_symbol = @r::@t::@b::@f::@sb1, node_id = 17 : i64}> {
            talos.sv.statement.return <{node_id = 18 : i64}> {
              talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "t.f.v", referenced_symbol = @r::@t::@b::@f::@sb1::@v, semantic_type = !l8}> {}
            }
          }
        }
        talos.sv.symbol.variable @rf <{hierarchical_name = "t.f.f", is_compiler_generated, node_id = 22 : i64, semantic_type = !l8}> {}
        talos.sv.symbol.statement_block @sb1 <{block_kind = 0 : i32, node_id = 23 : i64}> {
          talos.sv.symbol.pattern_var @v <{hierarchical_name = "t.f.v", is_const, node_id = 24 : i64, semantic_type = !l8}> {}
        }
      }
      talos.sv.symbol.procedural_block @pb1 <{hierarchical_name = "t", node_id = 25 : i64, procedure_kind = 3 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 27 : i64, semantic_type = !l8}> {
            talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "t.y", referenced_symbol = @r::@t::@b::@y, semantic_type = !l8}> {}
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 29 : i64, referenced_symbol = @r::@t::@b::@f, semantic_type = !l8, subroutine_kind = 0 : i32}> {}
          }
        }
      }
      // @* matching packed struct p: waits for p with implicit_event_wait.
      talos.sv.symbol.statement_block @sb2 <{block_kind = 0 : i32, node_id = 30 : i64}> {
        talos.sv.symbol.pattern_var @w <{hierarchical_name = "t.w", is_const, node_id = 31 : i64, semantic_type = !l8}> {}
        talos.sv.symbol.statement_block @sb3 <{block_kind = 0 : i32, node_id = 32 : i64}> {}
      }
      talos.sv.symbol.procedural_block @pb2 <{hierarchical_name = "t", node_id = 33 : i64, procedure_kind = 2 : i32}> {
        talos.sv.statement.timed <{node_id = 34 : i64}> {
          talos.sv.timing.implicit_event <{node_id = 35 : i64}> {}
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 1>, has_else = false, node_id = 36 : i64}> {
            talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "t.p", referenced_symbol = @r::@t::@b::@p, semantic_type = !p}> {}
            talos.sv.pattern.structure <{field_ordinals = array<i64: 0, 1>, node_id = 38 : i64}> {
              talos.sv.pattern.constant <{node_id = 39 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "4'b1", node_id = 40 : i64, semantic_type = !l4}> {}
              }
              talos.sv.pattern.variable <{node_id = 41 : i64, referenced_path = "t.w", referenced_symbol = @r::@t::@b::@sb2::@w}> {}
            }
            talos.sv.statement.block <{block_symbol = @r::@t::@b::@sb2::@sb3, node_id = 42 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 43 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 44 : i64, semantic_type = !l8}> {
                  talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "t.z", referenced_symbol = @r::@t::@b::@z, semantic_type = !l8}> {}
                  talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "t.w", referenced_symbol = @r::@t::@b::@sb2::@w, semantic_type = !l8}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
