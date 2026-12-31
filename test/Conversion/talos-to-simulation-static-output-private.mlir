// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 --split-input-file | FileCheck %s

// Static function outputs become design storage when another formal is named
// (`f.a`) or when some path does not write the output (`o`, `p`); calls from
// `$strobe` run on private copies (IEEE 1800-2023 4.4.2.9, 6.21, 13.4.2, 13.5).

// f: both f.a and f.b are privatized in $strobe because f.a is hierarchically named.
// CHECK-LABEL: simulation.func private @unit_0.__private(
// CHECK-SAME: %[[A:[^ :]+]]: !simulation.ref<i1>
// CHECK-SAME: %[[B:[^ :]+]]: !simulation.ref<i32>
// CHECK-NOT: simulation.context.storage
// CHECK: simulation.ref.store %{{.+}} to %[[A]]
// CHECK: simulation.ref.store %{{.+}} to %[[B]]
// CHECK: simulation.return %{{.+}} : i32

// o: conditionally written output is design storage even for ordinary calls.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[OUT:.+]] = simulation.context.storage
// CHECK: simulation.ref.store %{{.+}} to %[[OUT]]
// CHECK: %[[OLD:.+]] = simulation.ref.load %[[OUT]]
// CHECK: simulation.return %[[OLD]]

// p: conditionally written output called only in $strobe gets a private copy.
// CHECK-LABEL: simulation.func private @unit_2.__private(
// CHECK-SAME: %[[P:[^ :]+]]: !simulation.ref<i32>
// CHECK-NOT: simulation.context.storage
// CHECK: simulation.ref.store %{{.+}} to %[[P]]
// CHECK: simulation.return

// g: transitive postponed caller forwards private copies to both f and p.
// CHECK-LABEL: simulation.func private @unit_3.__private(
// CHECK: simulation.call @unit_0.__private(
// CHECK: simulation.call @unit_2.__private(

// $strobe fork copies storage into private allocs for f.a, f.b, and p.y.
// CHECK-LABEL: simulation.func private @unit_4.fork
// CHECK: simulation.context.storage
// CHECK: simulation.ref.alloc
// CHECK: simulation.ref.alloc
// CHECK: simulation.ref.alloc
// CHECK: simulation.call @unit_3.__private(

!b = !talos.integral<1, false, false, 0 : 0, bit>
!i = !talos.integral<32, true, false, 31 : 0, int>
!s3 = !talos.ranged_packed_array<23 : 0 x !b>

talos.sv.symbol.definition @dt <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {}
talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
  talos.sv.symbol.instance @t <{hierarchical_name = "t", name = "t", node_id = 2 : i64, referenced_path = "t", referenced_symbol = @dt}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 3 : i64}> {
      talos.sv.symbol.variable @v <{hierarchical_name = "t.r", lifetime = 1 : i32, name = "r", node_id = 4 : i64, semantic_type = !b}> {}
      talos.sv.symbol.variable @u <{hierarchical_name = "t.u", lifetime = 1 : i32, name = "u", node_id = 5 : i64, semantic_type = !i}> {}
      talos.sv.symbol.subroutine @f <{default_lifetime = 1 : i32, hierarchical_name = "t.f", name = "f", node_id = 6 : i64, semantic_type = !talos.subroutine<(!b, !i) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 7 : i64}> {
          talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "t.f.a", referenced_symbol = @r::@t::@b::@f::@a, semantic_type = !b}> {}
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !i}> {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "t.f.b", referenced_symbol = @r::@t::@b::@f::@b, semantic_type = !i}> {}
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 12 : i64, semantic_type = !i}> {}
            }
          }
        }
        talos.sv.symbol.formal_argument @a <{direction = 0 : i32, hierarchical_name = "t.f.a", lifetime = 1 : i32, name = "a", node_id = 13 : i64, semantic_type = !b}> {}
        talos.sv.symbol.formal_argument @b <{direction = 1 : i32, hierarchical_name = "t.f.b", lifetime = 1 : i32, name = "b", node_id = 14 : i64, semantic_type = !i}> {}
      }
      talos.sv.symbol.subroutine @o <{default_lifetime = 1 : i32, hierarchical_name = "t.o", name = "o", node_id = 15 : i64, semantic_type = !talos.subroutine<(!b, !i) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 16 : i64}> {
          talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "t.o.c", referenced_symbol = @r::@t::@b::@o::@c, semantic_type = !b}> {}
          talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !i}> {
              talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "t.o.y", referenced_symbol = @r::@t::@b::@o::@y, semantic_type = !i}> {}
              talos.sv.expression.integer_literal <{constant_value = "23", node_id = 21 : i64, semantic_type = !i}> {}
            }
          }
        }
        talos.sv.symbol.formal_argument @c <{direction = 0 : i32, hierarchical_name = "t.o.c", lifetime = 1 : i32, name = "c", node_id = 22 : i64, semantic_type = !b}> {}
        talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "t.o.y", lifetime = 1 : i32, name = "y", node_id = 23 : i64, semantic_type = !i}> {}
      }
      talos.sv.symbol.subroutine @p <{default_lifetime = 1 : i32, hierarchical_name = "t.p", name = "p", node_id = 24 : i64, semantic_type = !talos.subroutine<(!b, !i) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 25 : i64}> {
          talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "t.p.c", referenced_symbol = @r::@t::@b::@p::@c, semantic_type = !b}> {}
          talos.sv.statement.expression_statement <{node_id = 27 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !i}> {
              talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "t.p.y", referenced_symbol = @r::@t::@b::@p::@y, semantic_type = !i}> {}
              talos.sv.expression.integer_literal <{constant_value = "23", node_id = 30 : i64, semantic_type = !i}> {}
            }
          }
        }
        talos.sv.symbol.formal_argument @c <{direction = 0 : i32, hierarchical_name = "t.p.c", lifetime = 1 : i32, name = "c", node_id = 31 : i64, semantic_type = !b}> {}
        talos.sv.symbol.formal_argument @y <{direction = 1 : i32, hierarchical_name = "t.p.y", lifetime = 1 : i32, name = "y", node_id = 32 : i64, semantic_type = !i}> {}
      }
      talos.sv.symbol.subroutine @g <{hierarchical_name = "t.g", name = "g", node_id = 33 : i64, return_variable_symbol = @r::@t::@b::@g::@r, semantic_type = !talos.subroutine<() -> !i, false>, subroutine_kind = 0 : i32}> {
        talos.sv.statement.list <{node_id = 34 : i64}> {
          talos.sv.statement.variable_declaration <{node_id = 35 : i64, referenced_path = "t.g.y", referenced_symbol = @r::@t::@b::@g::@y}> {}
          talos.sv.statement.expression_statement <{node_id = 36 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "f", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 37 : i64, referenced_symbol = @r::@t::@b::@f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
              talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 38 : i64, semantic_type = !b}> {}
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "t.g.y", referenced_symbol = @r::@t::@b::@g::@y, semantic_type = !i}> {}
                talos.sv.expression.empty_argument <{node_id = 41 : i64, semantic_type = !i}> {}
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "p", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 43 : i64, referenced_symbol = @r::@t::@b::@p, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
              talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 44 : i64, semantic_type = !b}> {}
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 45 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "t.g.y", referenced_symbol = @r::@t::@b::@g::@y, semantic_type = !i}> {}
                talos.sv.expression.empty_argument <{node_id = 47 : i64, semantic_type = !i}> {}
              }
            }
          }
          talos.sv.statement.return <{node_id = 48 : i64}> {
            talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "t.g.y", referenced_symbol = @r::@t::@b::@g::@y, semantic_type = !i}> {}
          }
        }
        talos.sv.symbol.variable @r <{hierarchical_name = "t.g.g", is_compiler_generated, name = "g", node_id = 50 : i64, semantic_type = !i}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "t.g.y", name = "y", node_id = 51 : i64, semantic_type = !i}> {}
      }
      talos.sv.symbol.procedural_block @pb <{hierarchical_name = "t", node_id = 52 : i64, procedure_kind = 0 : i32}> {
        talos.sv.statement.list <{node_id = 53 : i64}> {
          talos.sv.statement.expression_statement <{node_id = 54 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 55 : i64, semantic_type = !b}> {
              talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "t.r", referenced_symbol = @r::@t::@b::@v, semantic_type = !b}> {}
              talos.sv.expression.hierarchical_value <{node_id = 57 : i64, referenced_path = "t.f.a", referenced_symbol = @r::@t::@b::@f::@a, semantic_type = !b}> {}
            }
          }
          talos.sv.statement.expression_statement <{node_id = 58 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "o", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 59 : i64, referenced_symbol = @r::@t::@b::@o, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
              talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 60 : i64, semantic_type = !b}> {}
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 61 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "t.u", referenced_symbol = @r::@t::@b::@u, semantic_type = !i}> {}
                talos.sv.expression.empty_argument <{node_id = 63 : i64, semantic_type = !i}> {}
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 64 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$strobe", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 65 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_symbol = @r::@t::@b}> {
              talos.sv.expression.string_literal <{constant_value = "%0d", node_id = 66 : i64, semantic_type = !s3}> {}
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "g", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 67 : i64, referenced_symbol = @r::@t::@b::@g, semantic_type = !i, subroutine_kind = 0 : i32}> {}
            }
          }
        }
      }
    }
  }
}
