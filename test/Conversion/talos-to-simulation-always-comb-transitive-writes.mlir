// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 9.2.2.2.1 excludes a variable written by a called function
// from the caller's always_comb sensitivity set. The helper deliberately also
// reads the written variable; only source may wake the process.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[HELPER_SOURCE:.*]] = simulation.context.storage %arg0[0]
// CHECK: %[[HELPER_SCRATCH:.*]] = simulation.context.storage %arg0[1]
// CHECK: %[[VALUE:.*]] = simulation.ref.load %[[HELPER_SOURCE]]
// CHECK: simulation.ref.store %[[VALUE]] to %[[HELPER_SCRATCH]]
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[SOURCE:[a-zA-Z0-9_]+]]: !simulation.ref<!simulation.logic<1>>
// CHECK-SAME: ) <{
// CHECK: simulation.call @unit_0
// CHECK: simulation.suspend.change %[[SOURCE]]

module {
  talos.sv.symbol.definition @s0.top <{
    definition_kind = 0 : i32, hierarchical_name = "top", name = "top",
    node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.compilation_unit @s2 <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> {
    }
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
        talos.sv.symbol.variable @s5.source <{
          hierarchical_name = "top.source", lifetime = 1 : i32,
          name = "source", node_id = 5 : i64,
          semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
        }> {
        }
        talos.sv.symbol.variable @s6.scratch <{
          hierarchical_name = "top.scratch", lifetime = 1 : i32,
          name = "scratch", node_id = 6 : i64,
          semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
        }> {
        }
        talos.sv.symbol.subroutine @s7.update <{
          hierarchical_name = "top.update", name = "update",
          node_id = 7 : i64,
          semantic_type = !talos.subroutine<() -> !talos.void, false>,
          subroutine_kind = 0 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 8 : i64
          }> {
            talos.sv.expression.named_value <{
              node_id = 9 : i64,
              referenced_path = "top.scratch",
              referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.scratch,
              semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
            }> attributes {
              is_signed = false
            } {
            }
          }
          talos.sv.statement.expression_statement <{
            node_id = 10 : i64
          }> {
            talos.sv.expression.assignment <{
              assignment_kind = 0 : i32,
              node_id = 11 : i64,
              semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
            }> attributes {
              is_signed = false
            } {
              talos.sv.expression.named_value <{
                node_id = 12 : i64,
                referenced_path = "top.scratch",
                referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.scratch,
                semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
              }> attributes {
                is_signed = false
              } {
              }
              talos.sv.expression.named_value <{
                node_id = 13 : i64,
                referenced_path = "top.source",
                referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.source,
                semantic_type = !talos.integral<1, false, true, 0 : 0, logic>
              }> attributes {
                is_signed = false
              } {
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s8 <{
          hierarchical_name = "top", node_id = 14 : i64,
          procedure_kind = 3 : i32
        }> attributes {
          time_precision_fs = 1000000 : i64,
          time_unit_fs = 1000000 : i64
        } {
          talos.sv.statement.expression_statement <{
            node_id = 15 : i64
          }> {
            talos.sv.expression.call <{
              argument_count = 0 : i64, callee_name = "update",
              constraint_restrictions = [], has_inline_constraints = false,
              has_iterator_expression = false,
              has_output_arguments = false, has_this_class = false,
              is_super_class = false, is_system_call = false,
              node_id = 16 : i64, referenced_path = "top.update",
              referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.update,
              semantic_type = !talos.void, subroutine_kind = 0 : i32
            }> {
            }
          }
        }
      }
    }
  }
}
