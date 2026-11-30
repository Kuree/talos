// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.top <{
    definition_kind = 0 : i32,
    hierarchical_name = "top",
    name = "top",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ",
    name = "$root",
    node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit",
      node_id = 2 : i64
    }> {
    }
    talos.sv.symbol.instance @s3.top <{
      hierarchical_name = "top",
      is_uninstantiated = false,
      name = "top",
      node_id = 3 : i64,
      referenced_path = "top",
      referenced_symbol = @s0.top
    }> {
      talos.sv.symbol.instance_body @s4.top <{
        hierarchical_name = "top",
        name = "top",
        node_id = 4 : i64
      }> {
        talos.sv.symbol.parameter @s5.unbounded <{
          constant_value = "$",
          hierarchical_name = "top.unbounded",
          name = "unbounded",
          node_id = 5 : i64,
          semantic_type = !talos.integral<32, true, false, 31 : 0, int>
        }> {
          talos.sv.expression.conversion <{
            node_id = 6 : i64,
            semantic_type = !talos.integral<32, true, false, 31 : 0, int>
          }> {
            talos.sv.expression.unbounded_literal <{
              node_id = 7 : i64,
              semantic_type = !talos.unbounded
            }> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s6 <{
          hierarchical_name = "top",
          node_id = 8 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 9 : i64
          }> {
            talos.sv.expression.call <{
              argument_count = 1 : i64,
              callee_name = "$display",
              constraint_restrictions = [],
              has_inline_constraints = false,
              has_iterator_expression = false,
              has_output_arguments = false,
              has_this_class = false,
              is_super_class = false,
              is_system_call = true,
              node_id = 10 : i64,
              semantic_type = !talos.void,
              subroutine_kind = 1 : i32
            }> {
              talos.sv.expression.call <{
                argument_count = 1 : i64,
                callee_name = "$isunbounded",
                constraint_restrictions = [],
                has_inline_constraints = false,
                has_iterator_expression = false,
                has_output_arguments = false,
                has_this_class = false,
                is_super_class = false,
                is_system_call = true,
                node_id = 11 : i64,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>,
                subroutine_kind = 0 : i32
              }> {
                talos.sv.expression.integer_literal <{
                  constant_value = "1",
                  node_id = 12 : i64,
                  semantic_type = !talos.integral<32, true, false, 31 : 0, int>
                }> {
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{
            node_id = 13 : i64
          }> {
            talos.sv.expression.call <{
              argument_count = 1 : i64,
              callee_name = "$display",
              constraint_restrictions = [],
              has_inline_constraints = false,
              has_iterator_expression = false,
              has_output_arguments = false,
              has_this_class = false,
              is_super_class = false,
              is_system_call = true,
              node_id = 14 : i64,
              semantic_type = !talos.void,
              subroutine_kind = 1 : i32
            }> {
              talos.sv.expression.call <{
                argument_count = 1 : i64,
                callee_name = "$isunbounded",
                constraint_restrictions = [],
                has_inline_constraints = false,
                has_iterator_expression = false,
                has_output_arguments = false,
                has_this_class = false,
                is_super_class = false,
                is_system_call = true,
                node_id = 15 : i64,
                semantic_type = !talos.integral<1, false, false, 0 : 0, bit>,
                subroutine_kind = 0 : i32
              }> {
                talos.sv.expression.named_value <{
                  node_id = 16 : i64,
                  referenced_path = "top.unbounded",
                  referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.unbounded,
                  semantic_type = !talos.unbounded
                }> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-DAG: %[[FALSE:.*]] = arith.constant false
// CHECK-DAG: %[[TRUE:.*]] = arith.constant true
// CHECK: simulation.display {{.*}}(%[[FALSE]])
// CHECK: simulation.display {{.*}}(%[[TRUE]])
// CHECK-NOT: !talos.unbounded
