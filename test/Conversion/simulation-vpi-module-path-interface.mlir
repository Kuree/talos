// RUN: env TALOS_TEST_INPUT=%s %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.InterfaceModulePathOwner

// IEEE 1800-2023 30.4.3 and 37.39 detail 1. The input can have an edge without
// a data source. Use Simulation IR because the frontend rejects specify blocks
// in interfaces.
module {
  simulation.design @interface_path {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.scope.decl 2 parent 1 hierarchy "top.i" vpi_kind 601
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0
        hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @iface id 1 type 601 in 2 parent @top ordinal 0
        hierarchy "top.i" debug "i" <{
      backing = #simulation.vpi_backing<kind = scope, id = 2 : i64>
    }>
    simulation.vpi_object.anchor @path id 2 type 31 in 2 parent @iface ordinal 0
        hierarchy "" debug "" {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 34 : i32, value = 3 : i32>,
          #simulation.vpi_property<selector = 35 : i32, value = 3 : i32>,
          #simulation.vpi_property<selector = 37 : i32, value = 2 : i32>
        ]>}
    simulation.vpi_object.anchor @in id 3 type 43 in 2 parent @path ordinal 0
        hierarchy "" debug "" {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 20 : i32, value = 1 : i32>,
          #simulation.vpi_property<selector = 36 : i32, value = 13 : i32>
        ]>}
    simulation.vpi_object.anchor @out id 4 type 43 in 2 parent @path ordinal 1
        hierarchy "" debug "" {vpi_properties = #simulation.vpi_properties<[
          #simulation.vpi_property<selector = 20 : i32, value = 2 : i32>,
          #simulation.vpi_property<selector = 36 : i32, value = 0 : i32>
        ]>}
    simulation.storage.decl 0 in 2 : i1 design hierarchy "top.i.a"
    simulation.storage.decl 1 in 2 : i1 design hierarchy "top.i.y"
    simulation.vpi_relation.decl <kind = symbol, symbol = @path>
        selector 95 iterate ordinal 0 to <kind = symbol, symbol = @in>
    simulation.vpi_relation.decl <kind = symbol, symbol = @path>
        selector 96 iterate ordinal 0 to <kind = symbol, symbol = @out>
    simulation.vpi_relation.decl <kind = symbol, symbol = @in>
        selector 31 handle ordinal 0 to <kind = symbol, symbol = @path>
    simulation.vpi_relation.decl <kind = symbol, symbol = @out>
        selector 31 handle ordinal 0 to <kind = symbol, symbol = @path>
    simulation.vpi_relation.decl <kind = symbol, symbol = @in>
        selector 102 handle ordinal 0 to <kind = storage, id = 0 : i64>
    simulation.vpi_relation.decl <kind = symbol, symbol = @out>
        selector 102 handle ordinal 0 to <kind = storage, id = 1 : i64>
    simulation.code_unit.decl 1 in 1 initial hierarchy "top.initial"
    simulation.func @initial(%ctx: !simulation.context
        {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}
