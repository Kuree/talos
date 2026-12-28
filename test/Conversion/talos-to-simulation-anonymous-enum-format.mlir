// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Anonymous enum declarations do not necessarily have an
// talos.sv.type.enum_type operation.  The frontend still freezes the exact
// declaration inventory on enum method calls.  Formatted output must reuse
// that inventory even when the method follows the output in source order.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[EMPTY:.*]] = simulation.string.literal ""
// CHECK: %[[A:.*]] = simulation.string.literal "A"
// CHECK: cf.cond_br {{.*}}, ^[[REST:bb[0-9]+]](%[[A]] : !simulation.string), ^[[REST]](%[[EMPTY]] : !simulation.string)
// CHECK: %[[B:.*]] = simulation.string.literal "B"
// CHECK: cf.cond_br {{.*}}, ^[[REST:bb[0-9]+]](%[[B]] : !simulation.string), ^[[REST]]({{.*}} : !simulation.string)
// CHECK: simulation.display

module {
  talos.sv.symbol.definition @s0.top <{
    definition_kind = 0 : i32, hierarchical_name = "top", name = "top",
    node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {}
    talos.sv.symbol.instance @s3.top <{
      hierarchical_name = "top", is_uninstantiated = false, name = "top",
      node_id = 3 : i64, referenced_path = "top",
      referenced_symbol = @s0.top
    }> {
      talos.sv.symbol.instance_body @s4.top <{
        hierarchical_name = "top", name = "top", node_id = 4 : i64
      }> attributes {
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64
      } {
        talos.sv.symbol.variable @s5.value <{
          hierarchical_name = "top.value", lifetime = 1 : i32,
          name = "value", node_id = 5 : i64,
          semantic_type = !talos.enum<"top", !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>
        }> {}
        talos.sv.symbol.procedural_block @s6 <{
          hierarchical_name = "top", node_id = 6 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.block <{node_id = 7 : i64}> {
            talos.sv.statement.expression_statement <{
              node_id = 8 : i64
            }> {
              talos.sv.expression.call <{
                argument_count = 2 : i64, callee_name = "$display",
                constraint_restrictions = [],
                defaulted_arguments = array<i64: 0, 0>,
                has_inline_constraints = false,
                has_iterator_expression = false,
                has_output_arguments = false, has_this_class = false,
                is_super_class = false, is_system_call = true,
                node_id = 9 : i64, semantic_type = !talos.void,
                subroutine_kind = 1 : i32, system_library_cell = "work.top",
                system_scope_path = "top",
                system_scope_symbol = @s1.$root::@s3.top::@s4.top
              }> {
                talos.sv.expression.string_literal <{
                  constant_value = "%p",
                  node_id = 10 : i64,
                  semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>
                }> attributes {
                  folded_constant = "16'h2570"
                } {}
                talos.sv.expression.named_value <{
                  node_id = 11 : i64, referenced_path = "top.value",
                  referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.value,
                  semantic_type = !talos.enum<"top", !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>
                }> {}
              }
            }
            talos.sv.statement.expression_statement <{
              node_id = 12 : i64
            }> {
              talos.sv.expression.call <{
                argument_count = 1 : i64, callee_name = "next",
                constraint_restrictions = [],
                defaulted_arguments = array<i64: 0>,
                enum_method_names = ["A", "B"],
                enum_method_values = ["2'b01", "2'b10"],
                has_inline_constraints = false,
                has_iterator_expression = false,
                has_output_arguments = false, has_this_class = false,
                is_super_class = false, is_system_call = true,
                node_id = 13 : i64,
                semantic_type = !talos.enum<"top", !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>,
                subroutine_kind = 0 : i32
              }> {
                talos.sv.expression.named_value <{
                  node_id = 14 : i64, referenced_path = "top.value",
                  referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.value,
                  semantic_type = !talos.enum<"top", !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>
                }> {}
              }
            }
          }
        }
      }
    }
  }
}
