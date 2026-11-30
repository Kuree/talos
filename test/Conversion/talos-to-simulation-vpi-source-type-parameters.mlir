// RUN: talos-opt %s '--lower-talos-to-sim=vpi=read' -o %t.mlir
// RUN: FileCheck %s < %t.mlir
// RUN: env TALOS_TEST_INPUT=%t.mlir %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.SourceTypeParameters

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 0 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 1 : i64}> {
      // The lexical declaration exists without any concrete specialization.
      talos.sv.symbol.generic_class_def @g <{hierarchical_name = "G", name = "G", node_id = 2 : i64,
          is_interface = false, specialization_count = 0 : i64}> {
        talos.sv.source.type_parameter @t <{hierarchical_name = "G::T", name = "T", node_id = 3 : i64}> {
          talos.sv.source.type_default <{node_id = 4 : i64,
              semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.source.type_parameter @u <{hierarchical_name = "G::U", name = "U", node_id = 5 : i64}> {
          talos.sv.source.type_reference_default <{node_id = 6 : i64, parameter = @t}> {}
        }
        talos.sv.source.type_parameter @v <{hierarchical_name = "G::V", name = "V", node_id = 7 : i64}> {}
        talos.sv.source.type_parameter @w <{hierarchical_name = "G::W", name = "W", node_id = 8 : i64, is_local_param}> {
          talos.sv.source.unsupported_default <{node_id = 9 : i64, syntax = "T[3:0]", reason = "dependent packed dimension"}> {}
        }
      }
    }
  }
}

// CHECK-DAG: simulation.vpi_object.anchor @[[G:[^ ]+]] {{.*}}type 652 {{.*}}hierarchy "G"
// CHECK-DAG: simulation.vpi_object.anchor @[[T:[^ ]+]] {{.*}}type 609 {{.*}}parent @[[G]] ordinal 0 hierarchy "G::T"{{.*}}unresolved_type_parameter
// CHECK-DAG: simulation.vpi_object.anchor @[[U:[^ ]+]] {{.*}}type 609 {{.*}}parent @[[G]] ordinal 1 hierarchy "G::U"{{.*}}unresolved_type_parameter
// CHECK-DAG: simulation.vpi_object.anchor @[[V:[^ ]+]] {{.*}}type 609 {{.*}}parent @[[G]] ordinal 2 hierarchy "G::V"{{.*}}unresolved_type_parameter
// CHECK-DAG: simulation.vpi_object.anchor @[[W:[^ ]+]] {{.*}}type 609 {{.*}}parent @[[G]] ordinal 3 hierarchy "G::W"{{.*}}unavailable_default = "T[3:0]", unresolved_type_parameter
// CHECK-DAG: simulation.vpi_typespec.decl @[[DEFAULT:[^ ]+]] {{.*}}owner @[[T]] hierarchy "" debug ""{{.*}}origin = 5 : i32{{.*}}kind = int
// CHECK-DAG: simulation.vpi_relation.decl <kind = symbol, symbol = @[[T]]> selector 102 handle ordinal 0 to <kind = symbol, symbol = @[[DEFAULT]]>
// CHECK-DAG: simulation.vpi_relation.decl <kind = symbol, symbol = @[[U]]> selector 102 handle ordinal 0 to <kind = symbol, symbol = @[[T]]>
