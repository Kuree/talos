// RUN: talos-opt %s --elaborate-upf --verify-diagnostics --verify-each
// IEEE 1801-2018 8.3.4 (upf.txt:13961-13970) requires the proper HDL type.
module {
  // expected-error@+1 {{implemented supply must bind to a compatible HDL variable}}
  upf.supply @p names ["/top/rail"] writable = true <{hdl_object = "top.rail"}>
  simulation.design @invalid {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.rail"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}
