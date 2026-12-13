// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// The process that calls forward passes v to a ref formal, one call deeper.
// The implicit wait of always_comb and always_latch needs to know (IEEE
// 1800-2023 9.2.2.2.1, 13.5.2). A const ref formal cannot write its actual.

!int = !talos.integral<32, true, false, 31 : 0, int>

module {
  talos.sv.symbol.definition @mod <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @inst <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @mod}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @update <{hierarchical_name = "top.update", name = "update", node_id = 8 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.empty <{node_id = 6 : i64}> {}
          talos.sv.symbol.formal_argument @r <{direction = 3 : i32, hierarchical_name = "top.update.r", name = "r", node_id = 7 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @look <{hierarchical_name = "top.look", name = "look", node_id = 11 : i64, semantic_type = !talos.subroutine<(!int) -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.empty <{node_id = 9 : i64}> {}
          talos.sv.symbol.formal_argument @r <{direction = 3 : i32, hierarchical_name = "top.look.r", is_const, name = "r", node_id = 10 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @forward <{default_lifetime = 1 : i32, hierarchical_name = "top.forward", name = "forward", node_id = 15 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "update", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 13 : i64, referenced_path = "top.update", referenced_symbol = @root::@inst::@body::@update, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.v", referenced_symbol = @root::@inst::@body::@v, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.procedural_block @a <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "forward", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 17 : i64, referenced_path = "top.forward", referenced_symbol = @root::@inst::@body::@forward, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @b <{hierarchical_name = "top", node_id = 19 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "look", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 21 : i64, referenced_path = "top.look", referenced_symbol = @root::@inst::@body::@look, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.v", referenced_symbol = @root::@inst::@body::@v, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.procedural_block @c <{hierarchical_name = "top", node_id = 23 : i64, procedure_kind = 4 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "update", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 25 : i64, referenced_path = "top.update", referenced_symbol = @root::@inst::@body::@update, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.v", referenced_symbol = @root::@inst::@body::@v, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.procedural_block @d <{hierarchical_name = "top", node_id = 27 : i64, procedure_kind = 2 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "update", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 29 : i64, referenced_path = "top.update", referenced_symbol = @root::@inst::@body::@update, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.v", referenced_symbol = @root::@inst::@body::@v, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
        }
      }
    }
  }
}

// always_comb forward();
// CHECK: simulation.func private @{{.*}}entry_kind = 4 : i32{{.*}}simulation.passes_writable_reference
// CHECK: callee_name = "forward"
// always_comb look(v);
// CHECK-NOT: simulation.passes_writable_reference
// CHECK: callee_name = "look"
// always_latch update(v);
// CHECK: simulation.func private @{{.*}}entry_kind = 6 : i32{{.*}}simulation.passes_writable_reference
// CHECK: callee_name = "update"
// always update(v); has no implicit wait.
// CHECK-NOT: simulation.passes_writable_reference
// CHECK: callee_name = "update"
