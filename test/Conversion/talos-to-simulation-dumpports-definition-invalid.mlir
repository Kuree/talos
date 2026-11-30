// RUN: not talos-opt %s '--lower-talos-to-sim=opt-level=0' 2>&1 \
// RUN:   | FileCheck %s

module {
  talos.sv.symbol.definition @s0.leaf <{
    definition_kind = 0 : i32, hierarchical_name = "leaf", name = "leaf",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.definition @s1.top <{
    definition_kind = 0 : i32, hierarchical_name = "top", name = "top",
    node_id = 1 : i64
  }> {
  }
  talos.sv.symbol.root @s2.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64
  }> {
    talos.sv.symbol.instance @s3.top <{
      hierarchical_name = "top", is_uninstantiated = false, name = "top",
      node_id = 3 : i64, referenced_path = "top",
      referenced_symbol = @s1.top
    }> {
      talos.sv.symbol.instance_body @s4.top <{
        hierarchical_name = "top", name = "top", node_id = 4 : i64
      }> {
        talos.sv.symbol.procedural_block @s5 <{
          hierarchical_name = "top", node_id = 5 : i64,
          procedure_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 6 : i64
          }> {
            talos.sv.expression.call <{
              argument_count = 1 : i64, callee_name = "$dumpports",
              constraint_restrictions = [], has_inline_constraints = false,
              has_iterator_expression = false,
              has_output_arguments = false, has_this_class = false,
              is_super_class = false, is_system_call = true,
              node_id = 7 : i64, semantic_type = !talos.void,
              subroutine_kind = 1 : i32, system_scope_path = "top"
            }> {
              talos.sv.expression.arbitrary_symbol <{
                node_id = 8 : i64, referenced_path = "leaf",
                referenced_symbol = @s0.leaf,
                semantic_type = !talos.void
              }> {
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: error: $dumpports selection must name a module instance
