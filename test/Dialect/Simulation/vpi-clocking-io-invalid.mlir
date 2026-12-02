// RUN: talos-opt %s --verify-diagnostics -o /dev/null

#input = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 1 : i32>]>
module {
  simulation.design @duplicate_io_names {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @clocking id 1 type 650 in 1
        parent @top ordinal 0 hierarchy "top.clocking" debug "clocking"
    simulation.vpi_object.anchor @first id 2 type 651 in 1
        parent @clocking ordinal 0 hierarchy "" debug "data" {vpi_properties = #input}
    // expected-error @+1 {{duplicates a clocking IO name in its owning block}}
    simulation.vpi_object.anchor @second id 3 type 651 in 1
        parent @clocking ordinal 1 hierarchy "" debug "data" {vpi_properties = #input}
  }
}
