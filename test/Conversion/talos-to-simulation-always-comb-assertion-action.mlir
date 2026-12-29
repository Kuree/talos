// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// module top; bit a; int x;
//   function automatic void check(bit v); assert #0 (v) else $display("%0d", x); endfunction
//   always_comb check(a);
// endmodule
// IEEE 1800-2023 9.2.2.2.1: what only the action of an assertion reads is not
// in the sensitivity list, also where a function has the assertion.

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[A:arg1]]: !simulation.ref<i1>
// CHECK: simulation.call @unit_0(
// CHECK: simulation.suspend.change %[[A]] to

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        talos.sv.symbol.variable @s6.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 6 : i64, semantic_type = !int}> {}
        talos.sv.symbol.subroutine @s7.check <{hierarchical_name = "top.check", name = "check", node_id = 7 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = true, has_pass_action = false, is_deferred = true, is_final = false, node_id = 8 : i64}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.check.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.check::@s8.v, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {}
            talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 11 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.check", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s7.check}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "%0d", node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {}
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.x, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s8.v <{direction = 0 : i32, hierarchical_name = "top.check.v", name = "v", node_id = 14 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "check", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 17 : i64, referenced_path = "top.check", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.check, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {}
            }
          }
        }
      }
    }
  }
}
