// RUN: timeout 600 talos-opt %s '--lower-talos-to-sim=vpi=full opt-level=0' -o %t
// RUN: FileCheck %s < %t

// CHECK: simulation.vpi_definition_member.decl @[[REAL:[^ ]+]] of @{{[^ ]+}} type 41 ordinal 0 name "R"
// CHECK: simulation.vpi_definition_member.decl @[[SHORT:[^ ]+]] of @{{[^ ]+}} type 41 ordinal 1 name "S"
// CHECK: simulation.vpi_definition_member.decl @[[TIME:[^ ]+]] of @{{[^ ]+}} type 41 ordinal 2 name "T"
// CHECK: simulation.vpi_definition_member.specialize @[[SPEC:[^ ]+]] member @[[REAL]] type <kind = real
// CHECK-SAME: 1.500000e+00 : f64
// CHECK: simulation.vpi_definition_member.specialize @[[SPEC]] member @[[SHORT]] type <kind = shortreal
// CHECK-SAME: 2.250000e+00 : f32
// CHECK: simulation.vpi_definition_member.specialize @[[SPEC]] member @[[TIME]] type <kind = realtime
// CHECK-SAME: 3.750000e+00 : f64

module {
  talos.sv.symbol.definition @top_def <{node_id = 1 : i64, definition_kind = 0 : i32, hierarchical_name = "top", name = "top"}> {}
  talos.sv.symbol.root @root <{node_id = 2 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.instance @top <{node_id = 3 : i64, hierarchical_name = "top", is_uninstantiated = false, name = "top", referenced_path = "top", referenced_symbol = @top_def}> {
      talos.sv.symbol.instance_body @body <{node_id = 4 : i64, hierarchical_name = "top", name = "top"}> {
        talos.sv.symbol.parameter @R <{node_id = 5 : i64, hierarchical_name = "top.R", name = "R", constant_value = "1.5", semantic_type = !talos.real}> {}
        talos.sv.symbol.parameter @S <{node_id = 6 : i64, hierarchical_name = "top.S", name = "S", constant_value = "2.25", semantic_type = !talos.shortreal}> {}
        talos.sv.symbol.parameter @T <{node_id = 7 : i64, hierarchical_name = "top.T", name = "T", constant_value = "3.75", semantic_type = !talos.realtime}> {}
      }
    }
  }
}
