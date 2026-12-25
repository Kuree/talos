// RUN: talos-opt %s --split-input-file --verify-diagnostics

// The name of an interface member is its path in the interface, in which an
// escaped identifier has its backslash and the space that ends it (IEEE
// 1800-2023 5.6.1, 23.6). The declaration of a subroutine has the bare name.

#bus = #simulation.vpi_type<kind = virtual_interface, isSigned = false, isFourState = false, name = "bus", symbol = @bus, modport = "", range = [], children = [], childNames = []>
module {
  simulation.design @names {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.scope.decl 2 parent 1 hierarchy "top.bus" vpi_kind 601
    simulation.vpi_object.anchor @owner id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_typespec.decl @bus id 0 in 1 owner @owner hierarchy "bus" debug "bus" <{origin = 1 : i32, target_type = #bus}>
    simulation.code_unit.decl 1 in 2 function hierarchy "top.bus.f" debug "f"
    simulation.code_unit.decl 2 in 2 function hierarchy "top.bus.g[0].f" debug "f"
    simulation.code_unit.decl 3 in 2 function hierarchy "top.bus.\\read.b " debug "read.b"
    simulation.code_unit.decl 4 in 2 function hierarchy "top.bus.g[0].\\a\\b " debug "a\\b"
    simulation.vpi_interface_member.decl @f of @bus name "f" function signature () -> i32 directions []
    simulation.vpi_interface_member.decl @gf of @bus name "g[0].f" function signature () -> i32 directions []
    simulation.vpi_interface_member.decl @read of @bus name "\\read.b " function signature () -> i32 directions []
    simulation.vpi_interface_member.decl @slash of @bus name "g[0].\\a\\b " function signature () -> i32 directions []
    simulation.vpi_interface_instance.bind 2 to @bus
    simulation.vpi_callable.decl 1 signature () -> i32 directions [] member @f
    simulation.vpi_callable.decl 2 signature () -> i32 directions [] member @gf
    simulation.vpi_callable.decl 3 signature () -> i32 directions [] member @read
    simulation.vpi_callable.decl 4 signature () -> i32 directions [] member @slash
  }
}

// -----

// The function b is not the member \read.b .

#bus = #simulation.vpi_type<kind = virtual_interface, isSigned = false, isFourState = false, name = "bus", symbol = @bus, modport = "", range = [], children = [], childNames = []>
module {
  simulation.design @other_name {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.scope.decl 2 parent 1 hierarchy "top.bus" vpi_kind 601
    simulation.vpi_object.anchor @owner id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_typespec.decl @bus id 0 in 1 owner @owner hierarchy "bus" debug "bus" <{origin = 1 : i32, target_type = #bus}>
    simulation.code_unit.decl 1 in 2 function hierarchy "top.bus.b" debug "b"
    simulation.vpi_interface_member.decl @read of @bus name "\\read.b " function signature () -> i32 directions []
    simulation.vpi_interface_instance.bind 2 to @bus
    // expected-error @below {{declaration must preserve the exact source member name}}
    simulation.vpi_callable.decl 1 signature () -> i32 directions [] member @read
  }
}
