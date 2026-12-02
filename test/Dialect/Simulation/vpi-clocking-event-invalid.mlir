// RUN: talos-opt %s --split-input-file --verify-diagnostics -o /dev/null

module {
  simulation.design @procedural_event {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @clocking id 1 type 650 in 1
        parent @top ordinal 0 hierarchy "top.clocking" debug "clocking"
    simulation.code_unit.decl 1 in 1 initial hierarchy "top.run"
    simulation.statement.decl 2 in 1 scope 1 type 13
    simulation.statement_site.decl 1 on 2 phase 0
    simulation.vpi_statement_relation.decl code_unit 1 type 24 selector 104 ordinal 0 modes 1 to 2
    // expected-error @+1 {{clocking block requires a declarative event control}}
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocking>
        selector 690 handle ordinal 0 to <kind = statement, id = 2 : i64>
  }
}

// -----

#bits = #simulation.vpi_type<kind = bit, isSigned = false, isFourState = false, range = [0, 0], children = [], childNames = []>
#array = #simulation.vpi_type<kind = unpacked_array, isSigned = false, isFourState = false, range = [1, 0], children = [#bits], childNames = []>
module {
  simulation.design @aggregate_event {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @clocking id 1 type 650 in 1
        parent @top ordinal 0 hierarchy "top.clocking" debug "clocking"
    simulation.storage.decl 0 in 1 : !simulation.unpacked_array<1 : 0 x i1> design
        hierarchy "top.items" <{vpi_type = #array}>
    // expected-error @+1 {{clocking event requires a singular condition}}
    simulation.vpi_expression.decl @event id 0 type 13 in 1
        owned_by <kind = symbol, symbol = @clocking> selector 690 handle ordinal 0 <{source_only}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocking>
        selector 690 handle ordinal 0 to <kind = symbol, symbol = @event>
    simulation.vpi_relation.decl <kind = symbol, symbol = @event>
        selector 71 handle ordinal 0 to <kind = storage, id = 0 : i64>
  }
}
