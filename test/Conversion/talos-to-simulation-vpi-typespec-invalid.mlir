// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' --verify-diagnostics -o /dev/null

module {
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 0 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{
        hierarchical_name = "$unit", node_id = 1 : i64}> {
      // expected-error @+1 {{VPI typedef is missing a hierarchy or debug name}}
      talos.sv.type.type_alias @bad_t <{
          hierarchical_name = "", name = "bad_t", node_id = 2 : i64,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
      }> {}
    }
  }
}

// -----

module {
  talos.sv.symbol.definition @wrapper_def <{definition_kind = 0 : i32,
      hierarchical_name = "wrapper", name = "wrapper", node_id = 0 : i64
  }> {}
  talos.sv.symbol.definition @iface_def <{definition_kind = 1 : i32,
      hierarchical_name = "iface", name = "iface", node_id = 1 : i64
  }> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ",
      name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @left_wrapper <{hierarchical_name = "left",
        is_uninstantiated = false, name = "left", node_id = 3 : i64,
        referenced_path = "wrapper", referenced_symbol = @wrapper_def
    }> {
      talos.sv.symbol.instance_body @same_body <{hierarchical_name = "left",
          name = "wrapper", node_id = 4 : i64}> {
        talos.sv.symbol.instance @same_iface <{
            hierarchical_name = "left.iface", is_uninstantiated = false,
            is_virtual_interface_type_instance = true, name = "iface",
            node_id = 5 : i64, referenced_path = "iface",
            referenced_symbol = @iface_def}> {}
      }
    }
    talos.sv.symbol.instance @right_wrapper <{hierarchical_name = "right",
        is_uninstantiated = false, name = "right", node_id = 6 : i64,
        referenced_path = "wrapper", referenced_symbol = @wrapper_def
    }> {
      talos.sv.symbol.instance_body @same_body <{hierarchical_name = "right",
          name = "wrapper", node_id = 7 : i64}> {
        // expected-error @+1 {{VPI interface identity collides with another semantic instance @root::@same_body::@same_iface}}
        talos.sv.symbol.instance @same_iface <{
            hierarchical_name = "right.iface", is_uninstantiated = false,
            is_virtual_interface_type_instance = true, name = "iface",
            node_id = 8 : i64, referenced_path = "iface",
            referenced_symbol = @iface_def}> {}
      }
    }
  }
}
