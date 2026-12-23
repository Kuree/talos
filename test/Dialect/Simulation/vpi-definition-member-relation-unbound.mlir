// RUN: talos-opt %s | FileCheck %s

// A ref obj for an element or a member of an aggregate has a port, but no
// actual object to be bound to (IEEE 1800-2023 37.15).
// CHECK-NOT: vpi_definition_member.bind
// CHECK: simulation.vpi_definition_member.relation scope 1 member @a selector 44 iterate ordinal 0 to <kind = port, id = 0 : i64>
module {
  simulation.design @ref_relation_without_binding {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.vpi_definition.decl @cell type 32 name "cell"
    simulation.vpi_definition_member.decl @a of @cell type 28 ordinal 0
        name "a" direction ref
    simulation.vpi_definition_specialization.decl @spec of @cell
    simulation.vpi_definition_member.specialize @spec member @a type
        #simulation.vpi_type<kind = bit, isSigned = false,
          isFourState = false, range = [0, 0], children = [], childNames = []>
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
        definition @cell specialization @spec
    simulation.storage.decl 0 in 1 : i1 design hierarchy "top.a"
    simulation.port.decl 0 in 1 source 0 net = false at 0 : i1 inout
        ordinal 0 hierarchy "top.a" debug "a"
    simulation.vpi_definition_member.relation scope 1 member @a
        selector 44 iterate ordinal 0 to <kind = port, id = 0 : i64>
  }
}

