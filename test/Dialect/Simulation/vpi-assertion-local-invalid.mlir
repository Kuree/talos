// RUN: talos-opt %s --verify-diagnostics -o /dev/null

#invalid = #simulation.vpi_type<kind = untyped, isSigned = false, isFourState = false, range = [], children = [], childNames = []>

module {
  simulation.design @assertion_locals {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" {vpi_kind = 32 : i32}
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{
      backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>
    }>
    simulation.vpi_object.anchor @s id 1 type 661 in 1 parent @top ordinal 0 hierarchy "top.s" debug "s"
    // expected-error @+1 {{assertion local requires its exact declared type}}
    simulation.vpi_object.anchor @local id 2 type 48 in 1 parent @s ordinal 0 hierarchy "" debug "value" <{vpi_type = #invalid}>
  }
}
