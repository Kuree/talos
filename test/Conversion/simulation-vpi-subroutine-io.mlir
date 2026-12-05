// RUN: talos-opt %s '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

!int = !talos.integral<32, true, false, 31 : 0, int>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @Top <{node_id = 1 : i64, definition_kind = 0 : i32, hierarchical_name = "Top", name = "Top"}> {}
  talos.sv.symbol.root @root <{node_id = 2 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.instance @top <{node_id = 3 : i64, hierarchical_name = "top", name = "top", is_uninstantiated = false, referenced_path = "Top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{node_id = 4 : i64, hierarchical_name = "top", name = "Top"}> {
        talos.sv.symbol.subroutine @work <{node_id = 5 : i64, hierarchical_name = "top.work", name = "work", semantic_type = !talos.subroutine<(!int, !int) -> (), true>, subroutine_kind = 1 : i32}> {
          talos.sv.statement.list <{node_id = 6 : i64}> {}
          talos.sv.symbol.formal_argument @value <{node_id = 7 : i64, direction = 0 : i32, hierarchical_name = "top.work.value", name = "value", semantic_type = !int}> {}
          talos.sv.symbol.formal_argument @target <{node_id = 8 : i64, direction = 3 : i32, hierarchical_name = "top.work.target", name = "target", semantic_type = !int}> {}
        }
      }
    }
  }
}

// CHECK: simulation.vpi_object.anchor @[[TASK:[^ ]+]] {{.*}} type 59 {{.*}} hierarchy "top.work"
// CHECK: simulation.vpi_local.decl @[[LOCAL:[^ ]+]] {{.*}} "top.work.value"
// CHECK: simulation.vpi_object.anchor @[[VALUE:[^ ]+]] {{.*}} type 28 {{.*}} parent @[[TASK]] {{.*}} debug "value"
// CHECK-SAME: simulation.vpi_io_direction = 1 : i32
// CHECK: simulation.vpi_relation.decl {{.*}}@[[VALUE]]{{.*}} selector 102 handle {{.*}}@[[LOCAL]]
// CHECK: simulation.vpi_object.anchor @[[TARGET:[^ ]+]] {{.*}} type 28 {{.*}} parent @[[TASK]] {{.*}} debug "target"
// CHECK-SAME: simulation.vpi_io_direction = 6 : i32
// CHECK: simulation.vpi_object.anchor @[[REF:[^ ]+]] {{.*}} type 608 {{.*}} parent @[[TARGET]] {{.*}} hierarchy "top.work.target"
// CHECK: simulation.vpi_relation.decl {{.*}}@[[TARGET]]{{.*}} selector 102 handle {{.*}}@[[REF]]
