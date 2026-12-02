// RUN: talos-opt %s --split-input-file --verify-diagnostics -o /dev/null

#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>

module {
  simulation.design @matches {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" {vpi_kind = 32 : i32}
    simulation.storage.decl 0 in 1 : i32 design hierarchy "top.shared" <{vpi_type = #int}>
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @seq id 1 type 661 in 1 parent @top ordinal 0 hierarchy "top.seq" debug "seq"
    simulation.vpi_expression.decl @subject id 0 type 612 in 1
        owned_by <kind = symbol, symbol = @seq> selector 102 handle ordinal 0
        <{source_only, matched_subject = #simulation.vpi_ref<kind = storage, id = 0 : i64>}>
    // expected-error @+1 {{match assignment LHS must name an assertion local}}
    simulation.vpi_expression.decl @item id 1 type 3 in 1
        owned_by <kind = symbol, symbol = @subject> selector 741 iterate ordinal 0
        <{op_type = 63 : i32, source_only}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq>
        selector 102 handle ordinal 0 to <kind = symbol, symbol = @subject>
    simulation.vpi_relation.decl <kind = symbol, symbol = @subject>
        selector 741 iterate ordinal 0 to <kind = symbol, symbol = @item>
    simulation.vpi_relation.decl <kind = symbol, symbol = @item>
        selector 77 handle ordinal 0 to <kind = storage, id = 0 : i64>
  }
}

// -----

#int = #simulation.vpi_type<kind = int, isSigned = true, isFourState = false, range = [31, 0], children = [], childNames = []>

module {
  simulation.design @foreign_scope {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" {vpi_kind = 32 : i32}
    simulation.storage.decl 0 in 1 : i32 design hierarchy "top.shared" <{vpi_type = #int}>
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @seq id 1 type 661 in 1 parent @top ordinal 0 hierarchy "top.seq" debug "seq"
    simulation.vpi_object.anchor @foreign id 2 type 661 in 1 parent @top ordinal 1 hierarchy "top.foreign" debug "foreign"
    simulation.vpi_object.anchor @variable id 3 type 612 in 1 parent @foreign ordinal 0 hierarchy "" debug "local" <{vpi_type = #int}>
    simulation.vpi_expression.decl @subject id 0 type 612 in 1
        owned_by <kind = symbol, symbol = @seq> selector 102 handle ordinal 0
        <{source_only, matched_subject = #simulation.vpi_ref<kind = storage, id = 0 : i64>}>
    // expected-error @+1 {{match assignment LHS belongs to a different assertion declaration}}
    simulation.vpi_expression.decl @item id 1 type 3 in 1
        owned_by <kind = symbol, symbol = @subject> selector 741 iterate ordinal 0
        <{op_type = 63 : i32, source_only}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @seq>
        selector 102 handle ordinal 0 to <kind = symbol, symbol = @subject>
    simulation.vpi_relation.decl <kind = symbol, symbol = @subject>
        selector 741 iterate ordinal 0 to <kind = symbol, symbol = @item>
    simulation.vpi_relation.decl <kind = symbol, symbol = @item>
        selector 77 handle ordinal 0 to <kind = symbol, symbol = @variable>
  }
}
