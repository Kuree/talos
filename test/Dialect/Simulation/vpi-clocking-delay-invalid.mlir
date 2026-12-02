// RUN: talos-opt %s --verify-diagnostics -o /dev/null

#bits = #simulation.vpi_type<kind = logic, isSigned = false, isFourState = true, range = [3, 0], children = [], childNames = []>
module {
  simulation.design @unknown_delay {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @clocking id 1 type 650 in 1
        parent @top ordinal 0 hierarchy "top.clocking" debug "clocking"
    // expected-error @+1 {{clocking delay requires a nonnegative constant expression}}
    simulation.vpi_expression.decl @delay id 1 type 11 in 1
        owned_by <kind = symbol, symbol = @clocking> selector 706 handle ordinal 0 <{source_only}>
    simulation.vpi_expression.decl @sum id 2 type 39 in 1
        owned_by <kind = symbol, symbol = @delay> selector 72 handle ordinal 0 : !simulation.logic<4>
        <{op_type = 24 : i32, vpi_type = #bits}>
    simulation.vpi_expression.decl @unknown id 3 type 7 in 1
        owned_by <kind = symbol, symbol = @sum> selector 97 iterate ordinal 0 : !simulation.logic<4>
        <{vpi_type = #bits, immutable_value = #simulation.frozen_constant<value = [0 : i4, 1 : i4], isSigned = false> : !simulation.logic<4>}>
    simulation.vpi_expression.decl @zero id 4 type 7 in 1
        owned_by <kind = symbol, symbol = @sum> selector 97 iterate ordinal 1 : !simulation.logic<4>
        <{vpi_type = #bits, immutable_value = #simulation.frozen_constant<value = [0 : i4, 0 : i4], isSigned = false> : !simulation.logic<4>}>
    simulation.vpi_relation.decl <kind = symbol, symbol = @clocking>
        selector 706 handle ordinal 0 to <kind = symbol, symbol = @delay>
    simulation.vpi_relation.decl <kind = symbol, symbol = @delay>
        selector 72 handle ordinal 0 to <kind = symbol, symbol = @sum>
    simulation.vpi_relation.decl <kind = symbol, symbol = @sum>
        selector 97 iterate ordinal 0 to <kind = symbol, symbol = @unknown>
    simulation.vpi_relation.decl <kind = symbol, symbol = @sum>
        selector 97 iterate ordinal 1 to <kind = symbol, symbol = @zero>
  }
}
