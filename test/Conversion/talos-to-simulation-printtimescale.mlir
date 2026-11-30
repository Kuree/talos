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
        talos.sv.symbol.procedural_block @s5 <{
          hierarchical_name = "top",
          node_id = 5 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000000 : i64,
          time_unit_fs = 1000000000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 6 : i64
          }> {
            talos.sv.expression.call <{
              argument_count = 0 : i64,
              callee_name = "$printtimescale",
              constraint_restrictions = [],
              has_inline_constraints = false,
              has_iterator_expression = false,
              has_output_arguments = false,
              has_this_class = false,
              is_super_class = false,
              is_system_call = true,
              node_id = 7 : i64,
              semantic_type = !talos.void,
              subroutine_kind = 1 : i32,
              system_scope_path = "top",
              system_scope_symbol = @s1.$root::@s3.top::@s4.top
            }> {
            }
          }
        }
        // Synthetic units without elaborated time attributes inherit the
        // scope scale and must not force the old 1ns fallback.
        talos.sv.symbol.procedural_block @s8 <{
          hierarchical_name = "top",
          node_id = 8 : i64,
          procedure_kind = 0 : i32
        }> {
          talos.sv.statement.empty <{node_id = 9 : i64}> {
          }
        }
        // A scope without code units still retains its elaborated time scale.
        talos.sv.symbol.instance_body @s10.empty <{
          hierarchical_name = "top.empty",
          name = "empty",
          node_id = 10 : i64
        }> attributes {
          time_precision_fs = 1000 : i64,
          time_unit_fs = 1000000 : i64
        } {
        }
      }
    }
  }
}

// CHECK: simulation.scope.decl 0
// CHECK-SAME: dpi_precision_femtoseconds = 1000
// CHECK-SAME: dpi_unit_femtoseconds = 1000
// CHECK: simulation.scope.decl 1
// CHECK-SAME: hierarchy "top"
// CHECK-SAME: dpi_precision_femtoseconds = 1000000000
// CHECK-SAME: dpi_unit_femtoseconds = 1000000000000
// CHECK: simulation.scope.decl 2 parent 1
// CHECK-SAME: hierarchy "top.empty"
// CHECK-SAME: dpi_precision_femtoseconds = 1000
// CHECK-SAME: dpi_unit_femtoseconds = 1000000
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[TEXT:.*]] = simulation.bytes.constant "Time scale of (top) is 1ms / 1us"
// CHECK: simulation.display {{.*}}(%[[TEXT]])
