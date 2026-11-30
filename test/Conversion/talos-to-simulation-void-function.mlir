// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.void_function <{
    definition_kind = 0 : i32,
    hierarchical_name = "void_function",
    name = "void_function",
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
    talos.sv.symbol.instance @s3.void_function <{
      hierarchical_name = "void_function",
      is_uninstantiated = false,
      name = "void_function",
      node_id = 3 : i64,
      referenced_path = "void_function",
      referenced_symbol = @s0.void_function
    }> {
      talos.sv.symbol.instance_body @s4.void_function <{
        hierarchical_name = "void_function",
        name = "void_function",
        node_id = 4 : i64
      }> {
        talos.sv.symbol.subroutine @s5.run <{
          hierarchical_name = "void_function.run",
          name = "run",
          node_id = 5 : i64,
          semantic_type = !talos.subroutine<() -> !talos.void, false>,
          subroutine_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
        }
        talos.sv.symbol.procedural_block @s6 <{
          hierarchical_name = "void_function",
          node_id = 6 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 7 : i64
          }> {
            talos.sv.expression.call <{
              argument_count = 0 : i64,
              callee_name = "run",
              constraint_restrictions = [],
              has_inline_constraints = false,
              has_iterator_expression = false,
              has_output_arguments = false,
              has_this_class = false,
              is_super_class = false,
              is_system_call = false,
              node_id = 8 : i64,
              referenced_path = "void_function.run",
              referenced_symbol = @s1.$root::@s3.void_function::@s4.void_function::@s5.run,
              semantic_type = !talos.void,
              subroutine_kind = 0 : i32
            }> {
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.void_function
// CHECK: simulation.return
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.call @unit_0(
// CHECK-SAME: -> ()
// CHECK-NOT: !talos.void
