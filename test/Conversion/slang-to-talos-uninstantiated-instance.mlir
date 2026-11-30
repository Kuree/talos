// RUN: talos-opt --convert-slang-to-talos %s | FileCheck %s

module {
  slang.symbol.definition @required_parameter <{
    definition_kind = 0 : i32, hierarchical_name = "required_parameter",
    name = "required_parameter", node_id = 0 : i64
  }> {
  }
  slang.symbol.root @root <{
    hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64
  }> {
    slang.symbol.instance @invalid_instance <{
      hierarchical_name = "$unit", is_uninstantiated = true,
      node_id = 2 : i64, referenced_path = "required_parameter",
      referenced_symbol = @required_parameter
    }> {
      slang.symbol.instance_body @invalid_body <{
        hierarchical_name = "$unit", name = "required_parameter",
        node_id = 3 : i64
      }> {
        slang.symbol.parameter @width <{
          constant_value = "<unset>", hierarchical_name = ".WIDTH",
          name = "WIDTH", node_id = 4 : i64,
          semantic_type = !slang.error<false>
        }> {
        }
      }
    }
  }
}

// CHECK: talos.sv.symbol.definition
// CHECK: talos.sv.symbol.root
// CHECK-NOT: talos.sv.symbol.instance
