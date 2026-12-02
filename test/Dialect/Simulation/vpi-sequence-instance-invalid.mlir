// RUN: talos-opt %s --split-input-file --verify-diagnostics -o /dev/null

module {
  simulation.design @seq {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" {vpi_kind = 32 : i32}
    simulation.storage.decl 0 in 1 : i32 design hierarchy "top.data"
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @callee id 1 type 661 in 1 parent @top ordinal 0 hierarchy "top.callee" debug "callee"
    simulation.vpi_object.anchor @formal id 2 type 679 in 1 parent @callee ordinal 0 hierarchy "" debug "formal"
    simulation.vpi_object.anchor @caller id 3 type 661 in 1 parent @top ordinal 1 hierarchy "top.caller" debug "caller"
    // expected-error @+1 {{sequence argument declaration requires exact type metadata}}
    simulation.vpi_expression.decl @call id 0 type 664 in 1 owned_by <kind = symbol, symbol = @caller> selector 102 handle ordinal 0 <{source_only}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @caller>
        selector 102 handle ordinal 0 to <kind = symbol, symbol = @call>
    simulation.vpi_relation.decl <kind = symbol, symbol = @call>
        selector 661 handle ordinal 0 to <kind = symbol, symbol = @callee>
    simulation.vpi_relation.decl <kind = symbol, symbol = @call>
        selector 89 iterate ordinal 0 to <kind = storage, id = 0 : i64>
  }
}

// -----

module {
  simulation.design @seq {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" {vpi_kind = 32 : i32}
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @pulse id 1 type 34 in 1 parent @top ordinal 0 hierarchy "top.pulse" debug "pulse"
    simulation.vpi_object.anchor @caller id 2 type 661 in 1 parent @top ordinal 1 hierarchy "top.caller" debug "caller"
    // expected-error @+1 {{named event requires an event operand slot}}
    simulation.vpi_expression.decl @negation id 0 type 39 in 1 owned_by <kind = symbol, symbol = @caller> selector 102 handle ordinal 0 <{op_type = 3 : i32, source_only}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @caller>
        selector 102 handle ordinal 0 to <kind = symbol, symbol = @negation>
    simulation.vpi_relation.decl <kind = symbol, symbol = @negation>
        selector 97 iterate ordinal 0 to <kind = symbol, symbol = @pulse>
  }
}
