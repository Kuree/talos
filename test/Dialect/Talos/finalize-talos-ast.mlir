// RUN: talos-opt --finalize-talos-ast %s | FileCheck %s

module {
  talos.sv.symbol.definition @required_parameter <{
    definition_kind = 0 : i32, hierarchical_name = "required_parameter",
    name = "required_parameter", node_id = 0 : i64
  }> {
  }
  talos.sv.symbol.root @root <{
    hierarchical_name = "$root", name = "$root", node_id = 1 : i64
  }> {
    talos.sv.symbol.instance @invalid_instance <{
      hierarchical_name = "$unit", is_uninstantiated = true,
      node_id = 2 : i64, referenced_path = "required_parameter",
      referenced_symbol = @required_parameter
    }> {
      talos.sv.symbol.instance_body @invalid_body <{
        hierarchical_name = "$unit", name = "required_parameter",
        node_id = 3 : i64
      }> {
        talos.sv.symbol.parameter @width <{
          constant_value = "<unset>", hierarchical_name = ".WIDTH",
          name = "WIDTH", node_id = 4 : i64,
          semantic_type = !talos.error<false>
        }> {
        }
      }
    }
    talos.sv.symbol.instance @live_instance <{
      hierarchical_name = "top", is_from_bind = true, is_uninstantiated = false,
      node_id = 5 : i64, referenced_path = "required_parameter",
      referenced_symbol = @required_parameter, selected_cell = "work.top"
    }> {
      talos.sv.symbol.generate_block @active_generate <{
        node_id = 6 : i64
      }> attributes {
        is_uninstantiated = false
      } {
        talos.sv.symbol.variable @active_marker <{
          lifetime = 0 : i32, node_id = 7 : i64, rand_mode = 0 : i32,
          semantic_type = !talos.integral<1, false, false, 0 : 0, bit>
        }> {
        }
      }
      talos.sv.symbol.generate_block @inactive_generate <{
        node_id = 8 : i64
      }> attributes {
        is_uninstantiated = true
      } {
        talos.sv.symbol.variable @inactive_marker <{
          lifetime = 0 : i32, node_id = 9 : i64, rand_mode = 0 : i32,
          semantic_type = !talos.error<false>
        }> {
        }
      }
    }
  }
}

// CHECK: talos.sv.symbol.definition @required_parameter
// CHECK: talos.sv.symbol.root @root
// CHECK-NOT: @invalid_instance
// CHECK: talos.sv.symbol.instance @live_instance
// CHECK-NOT: is_from_bind
// CHECK-NOT: selected_cell
// CHECK: talos.sv.symbol.generate_block @active_generate
// CHECK: talos.sv.symbol.variable @active_marker
// CHECK-NOT: @inactive_generate
// CHECK-NOT: @inactive_marker
// CHECK-NOT: !talos.error
