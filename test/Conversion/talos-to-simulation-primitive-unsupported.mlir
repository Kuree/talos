// RUN: not talos-opt %s '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s

module {
  talos.sv.symbol.root @s1.$root <{
    hierarchical_name = "\\$root ",
    name = "$root",
    node_id = 1 : i64
  }> {
    talos.sv.symbol.instance_body @s2.top <{
      hierarchical_name = "top",
      name = "top",
      node_id = 2 : i64
    }> {
      talos.sv.symbol.primitive_instance @s3 <{
        hierarchical_name = "top",
        node_id = 3 : i64,
        drive_strength0 = 1 : i32,
        drive_strength1 = 2 : i32,
        unsupported_delay = "5"
      }> attributes {
        primitive_name = "bufif0",
        time_precision_fs = 1000 : i64,
        time_unit_fs = 1000000 : i64
      } {
      }
    }
  }
}

// CHECK: error: primitive delays are not supported: 5
