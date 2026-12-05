// RUN: talos-opt %s '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

!view = !talos.virtual_interface<@root::@top::@topBody::@link, "rx">
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @Top <{node_id = 1 : i64, definition_kind = 0 : i32, hierarchical_name = "Top", name = "Top"}> {}
  talos.sv.symbol.definition @Link <{node_id = 2 : i64, definition_kind = 1 : i32, hierarchical_name = "Link", name = "Link"}> {}
  talos.sv.symbol.root @root <{node_id = 3 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.instance @top <{node_id = 4 : i64, hierarchical_name = "top", name = "top", is_uninstantiated = false, referenced_path = "Top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @topBody <{node_id = 5 : i64, hierarchical_name = "top", name = "Top"}> {
        talos.sv.symbol.instance @link <{node_id = 6 : i64, hierarchical_name = "top.link", name = "link", is_uninstantiated = false, referenced_path = "Link", referenced_symbol = @Link}> {
          talos.sv.symbol.instance_body @linkBody <{node_id = 7 : i64, hierarchical_name = "top.link", name = "Link"}> attributes {virtual_interface_identity = @root::@top::@topBody::@link} {
            talos.sv.symbol.modport @rx <{node_id = 8 : i64, hierarchical_name = "top.link.rx", name = "rx"}> {}
          }
        }
        talos.sv.symbol.variable @receiver <{node_id = 9 : i64, hierarchical_name = "top.receiver", name = "receiver", lifetime = 1 : i32, semantic_type = !view}> {
          talos.sv.expression.arbitrary_symbol <{node_id = 10 : i64, referenced_path = "top.link", referenced_symbol = @root::@top::@topBody::@link, semantic_type = !view}> {}
        }
      }
    }
  }
}

// CHECK: simulation.vpi_typespec.decl @[[LINK:[^ ]+]] {{.*}}vpi_property<selector = 9 : i32, value = "Link">
// CHECK: simulation.vpi_typespec.decl @[[VIEW:[^ ]+]] {{.*}}vpi_property<selector = 9 : i32, value = "rx">
// CHECK: simulation.vpi_relation.decl {{.*}}@[[VIEW]]{{.*}} selector 81 handle {{.*}}@[[LINK]]
