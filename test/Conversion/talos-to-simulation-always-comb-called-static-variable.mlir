// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// function void f(); static bit s; ... endfunction
// always_comb begin y = f.s; f(); end
//
// The block does not wait for a variable that is declared in a function that it
// calls (IEEE 1800-2023 9.2.2.2.1 a).

// CHECK: entry_kind = 4 : i32
// CHECK-NOT: simulation.suspend

!bit = !talos.integral<1, false, false, 0 : 0, bit>
module {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @top <{name = "top", node_id = 3 : i64}> {
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, node_id = 4 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.subroutine @f <{name = "f", node_id = 5 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> {
          talos.sv.symbol.variable @s <{node_id = 6 : i64, semantic_type = !bit}> {}
        }
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 3 : i32}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.y", referenced_symbol = @r::@t::@top::@y, semantic_type = !bit}> {}
            talos.sv.expression.hierarchical_value <{node_id = 10 : i64, referenced_path = "top.f.s", referenced_symbol = @r::@t::@top::@f::@s, semantic_type = !bit}> {}
          }
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 11 : i64, referenced_symbol = @r::@t::@top::@f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {}
        }
      }
    }
  }
}
