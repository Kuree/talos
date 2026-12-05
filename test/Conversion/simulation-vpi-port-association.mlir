// RUN: talos-opt %s '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

!bit = !talos.integral<1, false, true, 0 : 0, logic>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @Top <{node_id = 1 : i64, definition_kind = 0 : i32, hierarchical_name = "Top", name = "Top"}> {}
  talos.sv.symbol.definition @Child <{node_id = 2 : i64, definition_kind = 0 : i32, hierarchical_name = "Child", name = "Child"}> {}
  talos.sv.symbol.root @root <{node_id = 3 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.instance @top <{node_id = 4 : i64, hierarchical_name = "top", name = "top", is_uninstantiated = false, referenced_path = "Top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{node_id = 5 : i64, hierarchical_name = "top", name = "Top"}> {
        talos.sv.symbol.variable @source <{node_id = 6 : i64, hierarchical_name = "top.source", name = "source", lifetime = 1 : i32, semantic_type = !bit}> {}
        talos.sv.symbol.instance @child <{node_id = 7 : i64, hierarchical_name = "top.child", name = "child", is_uninstantiated = false, referenced_path = "Child", referenced_symbol = @Child}> {
          talos.sv.port.connection <{node_id = 8 : i64, actual_is_constant = false, direction = 0 : i32, formal_name = "outside", formal_ordinal = 0 : i64, formal_path = "top.child.outside", formal_symbol = @root::@top::@body::@child::@body::@outside, formal_type = !bit, internal_path = "top.child.inside", internal_symbol = @root::@top::@body::@child::@body::@inside, is_ansi = false, is_net = false, provenance = 1 : i32}> {} {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.source", referenced_symbol = @root::@top::@body::@source, semantic_type = !bit}> {}
          }
          talos.sv.symbol.instance_body @body <{node_id = 10 : i64, hierarchical_name = "top.child", name = "Child"}> {
            talos.sv.symbol.port @outside <{node_id = 11 : i64, direction = 0 : i32, hierarchical_name = "top.child.outside", name = "outside", semantic_type = !bit}> {}
            talos.sv.symbol.variable @inside <{node_id = 12 : i64, hierarchical_name = "top.child.inside", name = "inside", lifetime = 1 : i32, semantic_type = !bit}> {}
          }
        }
      }
    }
  }
}

// CHECK: simulation.port.decl {{.*}} net = false {{.*}} hierarchy "top.child.outside"
// CHECK-SAME: vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 19 : i32, value = false>, #simulation.vpi_property<selector = 21 : i32, value = true>]>
