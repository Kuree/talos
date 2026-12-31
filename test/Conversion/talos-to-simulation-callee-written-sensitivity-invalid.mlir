// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The call writes m[1] in NBA and reads m[2]. Only m[2] belongs to
// the implicit list (9.2.2.2.1, 11.5.3).
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[M2:.*]] = simulation.ref.subelement %arg1{{\[\[}}2]]
// CHECK-NEXT: simulation.suspend.change %[[M2]] to

!logic = !talos.integral<1, false, true, 0 : 0, logic>
!nibble = !talos.ranged_packed_array<3 : 0 x !logic>
!memory = !talos.ranged_unpacked_array<0 : 3 x !nibble>
!index = !talos.integral<32, true, false, 31 : 0, int>
!void = !talos.void

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.m <{hierarchical_name = "top.m", lifetime = 1 : i32, name = "m", node_id = 5 : i64, semantic_type = !memory}> {
        }
        talos.sv.symbol.subroutine @s9.h <{default_lifetime = 1 : i32, hierarchical_name = "top.h", name = "h", node_id = 9 : i64, semantic_type = !talos.subroutine<() -> !void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 11 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
              talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.m", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.m, semantic_type = !memory}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !index}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.element_select <{node_id = 15 : i64, semantic_type = !nibble}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.m", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.m, semantic_type = !memory}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !index}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s23 <{hierarchical_name = "top", node_id = 23 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "h", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 25 : i64, referenced_path = "top.h", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.h, semantic_type = !void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
            }
          }
        }
      }
    }
  }
}
