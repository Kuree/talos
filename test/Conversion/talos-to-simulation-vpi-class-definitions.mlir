// RUN: talos-opt %s '--lower-talos-to-sim=vpi=read' | FileCheck %s

module {
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 0 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 1 : i64}> {
      talos.sv.type.class_type @base <{bitstream_width = 0 : i64,
          declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [],
          has_base_constructor_call = false, has_cycles = false, hierarchical_name = "Base",
          implemented_interfaces = [], is_abstract = true, is_final = false,
          is_interface = false, is_uninstantiated = false, name = "Base",
          node_id = 2 : i64, semantic_type = !talos.class_handle<@root::@cu::@base>}> {}
    }
  }
}

// CHECK-DAG: simulation.vpi_object.anchor @[[UNIT:[^ ]+]] {{.*}}hierarchy "$unit"
// CHECK-DAG: simulation.vpi_object.anchor @[[BASE:[^ ]+]] {{.*}}type 652 {{.*}}parent @[[UNIT]] {{.*}}hierarchy "Base"{{.*}}selector = 635 : i32, value = true
// CHECK-DAG: simulation.vpi_typespec.decl @{{[^ ]+}} {{.*}}owner @[[BASE]] hierarchy "Base"{{.*}}origin = 3 : i32
