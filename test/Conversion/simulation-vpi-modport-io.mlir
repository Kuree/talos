// RUN: talos-opt %s '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

!bit = !talos.integral<1, false, false, 0 : 0, logic>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @Link <{node_id = 1 : i64, definition_kind = 1 : i32, hierarchical_name = "Link", name = "Link"}> {}
  talos.sv.symbol.root @root <{node_id = 2 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.instance @link <{node_id = 3 : i64, hierarchical_name = "link", name = "link", is_uninstantiated = false, referenced_path = "Link", referenced_symbol = @Link}> {
      talos.sv.symbol.instance_body @body <{node_id = 4 : i64, hierarchical_name = "link", name = "Link"}> {
        talos.sv.symbol.variable @valid <{node_id = 5 : i64, hierarchical_name = "link.valid", name = "valid", lifetime = 1 : i32, semantic_type = !bit}> {}
        talos.sv.symbol.modport @tx <{node_id = 6 : i64, hierarchical_name = "link.tx", name = "tx"}> {
          talos.sv.symbol.modport_port @txValid <{node_id = 7 : i64, hierarchical_name = "link.tx.valid", name = "valid", semantic_type = !bit}> attributes {direction = 1 : i32} {
            talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "link.valid", referenced_symbol = @root::@link::@body::@valid, semantic_type = !bit}> {}
          }
        }
        talos.sv.symbol.modport @rx <{node_id = 9 : i64, hierarchical_name = "link.rx", name = "rx"}> {
          talos.sv.symbol.modport_port @rxValid <{node_id = 10 : i64, hierarchical_name = "link.rx.valid", name = "valid", semantic_type = !bit}> attributes {direction = 0 : i32} {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "link.valid", referenced_symbol = @root::@link::@body::@valid, semantic_type = !bit}> {}
          }
        }
      }
    }
  }
}

// CHECK: simulation.vpi_object.anchor @[[TX:[^ ]+]] {{.*}} type 606 {{.*}} hierarchy "link.tx"
// CHECK: simulation.vpi_object.anchor @[[TX_IO:[^ ]+]] {{.*}} type 28 {{.*}} parent @[[TX]] {{.*}} hierarchy "" debug "valid"
// CHECK-SAME: vpi_type = #simulation.vpi_type<kind = logic,
// CHECK-SAME: simulation.vpi_io_direction = 2 : i32
// CHECK: simulation.vpi_object.anchor @[[RX:[^ ]+]] {{.*}} type 606 {{.*}} hierarchy "link.rx"
// CHECK: simulation.vpi_object.anchor @[[RX_IO:[^ ]+]] {{.*}} type 28 {{.*}} parent @[[RX]] {{.*}} hierarchy "" debug "valid"
// CHECK-SAME: vpi_type = #simulation.vpi_type<kind = logic,
// CHECK-SAME: simulation.vpi_io_direction = 1 : i32
// CHECK: simulation.vpi_relation.decl {{.*}}@[[TX_IO]]{{.*}} selector 102 handle {{.*}}storage
// CHECK: simulation.vpi_relation.decl {{.*}}@[[RX_IO]]{{.*}} selector 102 handle {{.*}}storage
