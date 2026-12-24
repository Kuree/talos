// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.3: the task waits for a condition whose operand v only the
// function in the condition names. The task binds v, too, to watch it.
//
//   module top;
//     int v;
//     function bit f(int n);
//       return v > n;
//     endfunction
//     task automatic t(int n);
//       wait (f(n));
//     endtask
//     initial t(6);
//   endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[V:[0-9]+]] = simulation.context.storage %arg0[0] : !simulation.ref<i32>
// CHECK: %[[C:[0-9]+]] = simulation.observer.bind @{{.+}} values(%[[V]], %{{.+}}, %[[V]], %{{.+}}) captures 2
// CHECK: simulation.suspend.observe %[[C]],

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.subroutine @s6.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 6 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.f, semantic_type = !talos.subroutine<(!int) -> !bit, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 7 : i64}> {
            talos.sv.expression.binary_op <{node_id = 8 : i64, operator_kind = 14 : i32, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.f.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.n, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s7.n <{direction = 0 : i32, hierarchical_name = "top.f.n", lifetime = 1 : i32, name = "n", node_id = 11 : i64, semantic_type = !int}> {
          }
          talos.sv.symbol.variable @s8.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 12 : i64, semantic_type = !bit}> {
          }
        }
        talos.sv.symbol.subroutine @s9.t <{hierarchical_name = "top.t", name = "t", node_id = 13 : i64, semantic_type = !talos.subroutine<(!int) -> (), true>, subroutine_kind = 1 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 14 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 15 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f, semantic_type = !bit, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.t.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.t::@s10.n, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.empty <{node_id = 17 : i64}> {
            }
          }
          talos.sv.symbol.formal_argument @s10.n <{direction = 0 : i32, hierarchical_name = "top.t.n", name = "n", node_id = 18 : i64, semantic_type = !int}> {
          }
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 19 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "t", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 21 : i64, referenced_path = "top.t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.t, semantic_type = !talos.void, subroutine_kind = 1 : i32}> attributes {is_signed = false} {
              talos.sv.expression.integer_literal <{constant_value = "6", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}

