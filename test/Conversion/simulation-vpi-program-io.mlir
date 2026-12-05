// RUN: talos-opt %s '--lower-talos-to-sim=vpi=read opt-level=0' | FileCheck %s

!bit = !talos.integral<1, false, true, 0 : 0, logic>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @Top <{node_id = 1 : i64, definition_kind = 0 : i32, hierarchical_name = "Top", name = "Top"}> {}
  talos.sv.symbol.definition @Watch <{node_id = 2 : i64, definition_kind = 2 : i32, hierarchical_name = "Watch", name = "Watch"}> {}
  talos.sv.symbol.root @root <{node_id = 3 : i64, hierarchical_name = "$root", name = "$root"}> {
    talos.sv.symbol.instance @top <{node_id = 4 : i64, hierarchical_name = "top", name = "top", is_uninstantiated = false, referenced_path = "Top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @topBody <{node_id = 5 : i64, hierarchical_name = "top", name = "Top"}> {
        talos.sv.symbol.variable @clk <{node_id = 6 : i64, hierarchical_name = "top.clk", name = "clk", lifetime = 1 : i32, semantic_type = !bit}> {}
        talos.sv.symbol.instance @watch <{node_id = 7 : i64, hierarchical_name = "top.watch", name = "watch", is_uninstantiated = false, referenced_path = "Watch", referenced_symbol = @Watch}> {
          talos.sv.port.connection <{node_id = 8 : i64, actual_is_constant = false, direction = 0 : i32, formal_name = "clock", formal_ordinal = 0 : i64, formal_path = "top.watch.clock", formal_symbol = @root::@top::@topBody::@watch::@watchBody::@clock, formal_type = !bit, internal_path = "top.watch.clock", internal_symbol = @root::@top::@topBody::@watch::@watchBody::@internal, is_ansi = true, is_net = false, provenance = 0 : i32}> {} {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.clk", referenced_symbol = @root::@top::@topBody::@clk, semantic_type = !bit}> {}
          }
          talos.sv.symbol.instance_body @watchBody <{node_id = 10 : i64, hierarchical_name = "top.watch", name = "Watch"}> {
            talos.sv.symbol.port @clock <{node_id = 11 : i64, direction = 0 : i32, hierarchical_name = "top.watch.clock", name = "clock", semantic_type = !bit}> {}
            talos.sv.symbol.variable @internal <{node_id = 12 : i64, hierarchical_name = "top.watch.clock", name = "clock", lifetime = 1 : i32, semantic_type = !bit}> {}
          }
        }
      }
    }
  }
}

// CHECK: simulation.vpi_definition.decl @[[PROGRAM:[^ ]+]] type 602 name "Watch"
// CHECK: simulation.vpi_definition_member.decl @[[CLOCK:[^ ]+]] of @[[PROGRAM]] type 28 ordinal 0 name "clock" direction input
// CHECK: simulation.vpi_definition_member.bind {{.*}} @[[CLOCK]]
