// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 early-symbol-dce=false' | FileCheck %s

!logic = !talos.integral<1, false, true, 0 : 0, logic>
!net_array = !talos.ranged_unpacked_array<3 : 0 x !logic>

module {
  talos.sv.symbol.definition @top_def <{definition_kind = 0 : i32,
      hierarchical_name = "top", name = "top", node_id = 0 : i64
  }> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @unit <{
      hierarchical_name = "$unit", node_id = 2 : i64
    }> attributes {
      simulation.vpi_definition_name = "$unit"
    } {
      talos.sv.type.net_type @base_nt <{data_type = !logic,
          hierarchical_name = "base_nt", is_builtin = false,
          name = "base_nt", net_kind = 14 : i32, node_id = 3 : i64,
          semantic_type = !logic}> {}
      talos.sv.type.net_type @alias_nt <{
          aliased_nettype_path = "base_nt",
          aliased_nettype_symbol = @root::@unit::@base_nt,
          data_type = !logic, hierarchical_name = "alias_nt",
          is_builtin = false, name = "alias_nt", net_kind = 14 : i32,
          node_id = 4 : i64, semantic_type = !logic
      }> {}
    }
    talos.sv.symbol.instance @top_instance <{hierarchical_name = "top",
        is_uninstantiated = false, name = "top", node_id = 5 : i64,
        referenced_path = "top", referenced_symbol = @top_def
    }> {
      talos.sv.symbol.instance_body @top_body <{hierarchical_name = "top", name = "top", node_id = 6 : i64}> attributes {
        simulation.vpi_automatic = false,
        simulation.vpi_cell_instance = false,
        simulation.vpi_definition_name = "top",
        simulation.vpi_top = true,
        time_precision_fs = 1000000 : i64,
        time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32
      } {
        talos.sv.symbol.net @n <{hierarchical_name = "top.n",
            is_implicit = false, name = "n", net_kind = 14 : i32,
            nettype_path = "alias_nt",
            nettype_symbol = @root::@unit::@alias_nt, node_id = 7 : i64,
            semantic_type = !net_array}> {}
        talos.sv.symbol.net @alias_n <{hierarchical_name = "top.alias_n",
            is_implicit = false, name = "alias_n", net_kind = 14 : i32,
            nettype_path = "alias_nt",
            nettype_symbol = @root::@unit::@alias_nt, node_id = 8 : i64,
            semantic_type = !net_array}> {}
        talos.sv.symbol.net_alias @alias <{hierarchical_name = "top",
            node_id = 9 : i64}> {
          talos.sv.expression.named_value <{
            node_id = 10 : i64, referenced_path = "top.n",
            referenced_symbol = @root::@top_instance::@top_body::@n,
            semantic_type = !net_array
          }> attributes {is_signed = false} {}
          talos.sv.expression.named_value <{
            node_id = 11 : i64, referenced_path = "top.alias_n",
            referenced_symbol = @root::@top_instance::@top_body::@alias_n,
            semantic_type = !net_array
          }> attributes {is_signed = false} {}
        }
      }
    }
  }
}

// CHECK-DAG: simulation.vpi_nettype.decl @[[BASE:[^ ]+]] id 0 {{.*}} hierarchy "base_nt" debug "base_nt"
// CHECK-DAG: simulation.vpi_nettype.decl @[[ALIAS:[^ ]+]] id 1 {{.*}} hierarchy "alias_nt" debug "alias_nt" <{direct_alias = @[[BASE]]
// CHECK: simulation.net.decl 0 {{.*}} hierarchy "top.n" debug "n" <{{[{].*}}nettype = @[[ALIAS]]
// CHECK-SAME: simulation.user_defined_net
// CHECK-SAME: #simulation.vpi_property<selector = 22 : i32, value = 14 : i32>
// CHECK: simulation.vpi_net_identity.decl {{[0-9]+}} backed_by 0 {{.*}} hierarchy "top.alias_n" debug "alias_n"
// CHECK-SAME: nettype = @[[ALIAS]]
// CHECK-SAME: #simulation.vpi_property<selector = 22 : i32, value = 14 : i32>
