// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.unsupported_real_dpi <{definition_kind = 0 : i32, hierarchical_name = "unsupported_real_dpi", name = "unsupported_real_dpi", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.unsupported_real_dpi <{hierarchical_name = "unsupported_real_dpi", is_uninstantiated = false, name = "unsupported_real_dpi", node_id = 3 : i64, referenced_path = "unsupported_real_dpi", referenced_symbol = @s0.unsupported_real_dpi}> {
      talos.sv.symbol.instance_body @s4.unsupported_real_dpi <{hierarchical_name = "unsupported_real_dpi", name = "unsupported_real_dpi", node_id = 4 : i64}> {
        talos.sv.symbol.subroutine @s5.pass_real <{dpi_c_identifier = "pass_real", hierarchical_name = "unsupported_real_dpi.pass_real", is_dpi_import, name = "pass_real", node_id = 5 : i64, semantic_type = !talos.subroutine<(!talos.real, !talos.shortreal) -> !talos.real, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {
          }
          talos.sv.symbol.formal_argument @s6.value <{direction = 0 : i32, hierarchical_name = "unsupported_real_dpi.pass_real.value", name = "value", node_id = 7 : i64, semantic_type = !talos.real}> {
          }
          talos.sv.symbol.formal_argument @s9.scale <{direction = 0 : i32, hierarchical_name = "unsupported_real_dpi.pass_real.scale", name = "scale", node_id = 15 : i64, semantic_type = !talos.shortreal}> {
          }
        }
        talos.sv.symbol.variable @s7.value <{hierarchical_name = "unsupported_real_dpi.value", lifetime = 1 : i32, name = "value", node_id = 8 : i64, semantic_type = !talos.real}> {
        }
        talos.sv.symbol.variable @s10.scale <{hierarchical_name = "unsupported_real_dpi.scale", lifetime = 1 : i32, name = "scale", node_id = 16 : i64, semantic_type = !talos.shortreal}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "unsupported_real_dpi", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.real}> {
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "unsupported_real_dpi.value", referenced_symbol = @s1.$root::@s3.unsupported_real_dpi::@s4.unsupported_real_dpi::@s7.value, semantic_type = !talos.real}> {
              }
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "pass_real", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 13 : i64, referenced_path = "unsupported_real_dpi.pass_real", referenced_symbol = @s1.$root::@s3.unsupported_real_dpi::@s4.unsupported_real_dpi::@s5.pass_real, semantic_type = !talos.real, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "unsupported_real_dpi.value", referenced_symbol = @s1.$root::@s3.unsupported_real_dpi::@s4.unsupported_real_dpi::@s7.value, semantic_type = !talos.real}> {
                }
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "unsupported_real_dpi.scale", referenced_symbol = @s1.$root::@s3.unsupported_real_dpi::@s4.unsupported_real_dpi::@s10.scale, semantic_type = !talos.shortreal}> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// IEEE 1800-2017 35.5.5 and Annex H.8 map real results and formals to the
// scalar DPI-C double ABI. The result is returned before any formal copy-outs.
// CHECK: simulation.code_unit.decl {{.*}} hierarchy "unsupported_real_dpi.pass_real"
// CHECK-SAME: #dpi.abi<kind = real, direction = input, width = 64, fourState = false, isSigned = false>
// CHECK-SAME: #dpi.abi<kind = shortreal, direction = input, width = 32, fourState = false, isSigned = false>
// CHECK-SAME: #dpi.abi<kind = real, direction = result, width = 64, fourState = false, isSigned = false>
// CHECK: simulation.dpi.call "pass_real"
// CHECK-SAME: ({{.*}}, {{.*}}) -> (f64, !runtime.status)
// CHECK-NOT: talos.sv.
