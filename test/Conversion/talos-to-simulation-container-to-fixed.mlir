// RUN: talos-opt %s '--pass-pipeline=builtin.module(talos-sim-prepare,talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// 7.6, 7.7. Check size before exporting in each direction of a call and
// before capturing an NBA. Elements include all four aggregate kinds.
!int = !talos.integral<32, true, false, 31 : 0, int>
!bits = !talos.ranged_packed_array<79 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
!logic = !talos.ranged_packed_array<135 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!ps = !talos.source_aggregate<"top", true, false, false, false, false, false, 80, 80, 80, 0, [
  {name = "v", ordinal = 0 : i32, packed_offset = 0 : i64, type = !bits}]>
!pu = !talos.source_aggregate<"top", true, true, false, false, true, false, 136, 136, 136, 0, [
  {name = "v", ordinal = 0 : i32, packed_offset = 0 : i64, type = !logic}]>
!s = !talos.source_aggregate<"top", false, false, false, false, false, false, 0, 216, 216, 0, [
  {name = "p", ordinal = 0 : i32, packed_offset = 0 : i64, type = !ps},
  {name = "u", ordinal = 1 : i32, packed_offset = 0 : i64, type = !pu}]>
!u = !talos.source_aggregate<"top", false, true, false, false, false, false, 0, 32, 32, 0, [
  {name = "x", ordinal = 0 : i32, packed_offset = 0 : i64, type = !int}]>
!q = !talos.queue<!u, 0>
!d = !talos.dynarray<!s>
!a = !talos.ranged_unpacked_array<4 : 3 x !u>
!b = !talos.ranged_unpacked_array<0 : 1 x !s>
module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @m <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 4 : i64, semantic_type = !q}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 5 : i64, semantic_type = !b}> {}
        talos.sv.symbol.subroutine @t <{hierarchical_name = "top.t", name = "t", node_id = 6 : i64, semantic_type = !talos.subroutine<(!a) -> (), true>, subroutine_kind = 1 : i32}> {
          talos.sv.statement.list <{node_id = 7 : i64}> {}
          talos.sv.symbol.formal_argument @x <{direction = 2 : i32, hierarchical_name = "top.t.x", name = "x", node_id = 8 : i64, semantic_type = !a}> {}
        }
        talos.sv.symbol.subroutine @f <{hierarchical_name = "top.f", name = "f", node_id = 9 : i64, semantic_type = !talos.subroutine<(!d) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 10 : i64}> {}
          talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "top.f.y", name = "y", node_id = 11 : i64, semantic_type = !d}> {}
        }
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 12 : i64, semantic_type = !a}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 14 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "t", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 16 : i64, referenced_path = "top.t", referenced_symbol = @r::@i::@m::@t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !q}> {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.q", referenced_symbol = @r::@i::@m::@q, semantic_type = !q}> {}
                  talos.sv.expression.conversion <{node_id = 19 : i64, semantic_type = !q}> {
                    talos.sv.expression.empty_argument <{node_id = 20 : i64, semantic_type = !a}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 22 : i64, referenced_path = "top.f", referenced_symbol = @r::@i::@m::@f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !b}> {
                  talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.b", referenced_symbol = @r::@i::@m::@b, semantic_type = !b}> {}
                  talos.sv.expression.conversion <{node_id = 25 : i64, semantic_type = !b}> {
                    talos.sv.expression.empty_argument <{node_id = 26 : i64, semantic_type = !d}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 28 : i64, semantic_type = !a}> {
                talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.a", referenced_symbol = @r::@i::@m::@a, semantic_type = !a}> {}
                talos.sv.expression.conversion <{node_id = 30 : i64, semantic_type = !a}> attributes {is_implicit = true} {
                  talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.q", referenced_symbol = @r::@i::@m::@q, semantic_type = !q}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: %[[SIZE:.*]] = simulation.container.size %[[Q:[0-9]+]]
// CHECK: %[[TWO:.*]] = arith.constant 2 : i64
// CHECK: %[[OK:.*]] = arith.cmpi eq, %[[SIZE]], %[[TWO]]
// CHECK: cf.cond_br %[[OK]], ^[[COPY:bb[0-9]+]], ^[[ERR:bb[0-9]+]]
// CHECK: ^[[COPY]]:
// CHECK: %[[IN:.*]] = simulation.container.export_fixed %[[Q]] <{element_span = 32 : i64}>
// CHECK: simulation.task.call @unit_0(%arg0, %[[IN]],
// CHECK: ^[[ERR]]:
// CHECK: error: source and fixed array have different sizes
// CHECK: simulation.fatal
// CHECK-NEXT: simulation.return
// CHECK: %[[D:.*]] = simulation.call @unit_1
// CHECK: simulation.container.size %[[D]]
// CHECK: cf.cond_br
// CHECK: %[[OUT:.*]] = simulation.container.export_fixed %[[D]] <{element_span = 216 : i64}>
// CHECK: simulation.ref.store %[[OUT]]
// CHECK: simulation.container.size
// CHECK: cf.cond_br
// CHECK: %[[NBA:.*]] = simulation.container.export_fixed
// CHECK: simulation.nba.enqueue %[[NBA]]
