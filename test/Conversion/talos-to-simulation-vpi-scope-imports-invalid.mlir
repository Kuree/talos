// RUN: talos-opt --split-input-file -verify-diagnostics --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' %s -o /dev/null

// IEEE 1800-2023 37.12 detail 4: vpiImport iterates the declarations a scope
// imports. Only a scope can own imports, and each must be a package member.

module attributes {coverage.language_version = 2023 : i32} {
  slang.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  slang.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    slang.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      slang.symbol.package @s3.p <{hierarchical_name = "p", name = "p", node_id = 3 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_def_net_type = 1 : i32, simulation.vpi_definition_name = "p"} {
        // expected-error @below {{VPI imports require a lexical scope}}
        slang.symbol.parameter @s4.W <{constant_value = "3", hierarchical_name = "p::W", is_local_param, name = "W", node_id = 4 : i64, semantic_type = !slang.integral<32, true, false, 31 : 0, int>}> attributes {vpi_scope_imports = [@s1.$root::@s2::@s3.p::@s4.W]} {
          slang.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 5 : i64, semantic_type = !slang.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
          slang.sv.source.value_default <{node_id = 6 : i64}> {
            slang.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 8 : i64, semantic_type = !slang.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            }
          }
        }
      }
    }
    slang.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 9 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      slang.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 10 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        slang.symbol.wildcard_import @s7 <{hierarchical_name = "top", node_id = 11 : i64}> {
        }
        slang.symbol.variable @s8.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 12 : i64, semantic_type = !slang.packed_array<2 : 0 x !slang.integral<1, false, true, 0 : 0, logic>>}> {
        }
      }
    }
  }
}


// -----

module attributes {coverage.language_version = 2023 : i32} {
  slang.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  slang.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    slang.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      slang.symbol.package @s3.p <{hierarchical_name = "p", name = "p", node_id = 3 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_def_net_type = 1 : i32, simulation.vpi_definition_name = "p"} {
        slang.symbol.parameter @s4.W <{constant_value = "3", hierarchical_name = "p::W", is_local_param, name = "W", node_id = 4 : i64, semantic_type = !slang.integral<32, true, false, 31 : 0, int>}> {
          slang.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 5 : i64, semantic_type = !slang.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
          slang.sv.source.value_default <{node_id = 6 : i64}> {
            slang.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 8 : i64, semantic_type = !slang.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            }
          }
        }
      }
    }
    slang.symbol.instance @s5.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 9 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      // expected-error @below {{VPI import must reference a package declaration}}
      slang.symbol.instance_body @s6.top <{hierarchical_name = "top", name = "top", node_id = 10 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_imports = [@s1.$root::@s5.top::@s6.top::@s8.v], vpi_scope_kind = 32 : i32} {
        slang.symbol.wildcard_import @s7 <{hierarchical_name = "top", node_id = 11 : i64}> {
        }
        slang.symbol.variable @s8.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 12 : i64, semantic_type = !slang.packed_array<2 : 0 x !slang.integral<1, false, true, 0 : 0, logic>>}> {
        }
      }
    }
  }
}

