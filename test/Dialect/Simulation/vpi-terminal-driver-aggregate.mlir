// RUN: talos-opt %s --split-input-file | FileCheck %s

// A primitive can drive a bit of a net that is an unpacked structure or union
// (IEEE 1800-2023 6.7.1). Bit 0 is x, bit 4 lies in both members of u and bit
// 12 in b alone.

!union = !simulation.unpacked_union<fields = [
    #simulation.field<name = "a", type = !simulation.logic<8>, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "b", type = !simulation.unpacked_array<0 : 1 x !simulation.logic<8>>, ordinal = 1, packedOffset = 0>
  ], isTagged = false>
!struct = !simulation.unpacked_struct<[
    #simulation.field<name = "x", type = !simulation.logic<1>, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "u", type = !union, ordinal = 1, packedOffset = 0>]>

// CHECK-LABEL: simulation.design @member
// CHECK: simulation.vpi_terminal_driver.bind @term low 0 bit 0
module {
  simulation.design @member {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.net.decl 0 in 1 : !struct design
    simulation.driver.decl 0 in 1 drives 0 : !struct design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_definition.decl @kind type 21 name "buf" primitive_type 7
    simulation.vpi_object.anchor @gate id 1 type 21 in 1 parent @top ordinal 0 hierarchy "top.g" debug "g" <{primitive_input_count = 0 : i64}>
    simulation.vpi_definition.bind @gate to @kind
    simulation.vpi_object.anchor @term id 2 type 46 in 1 parent @gate ordinal 0 hierarchy "" debug "" {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 2 : i32>]>}
    simulation.vpi_terminal_driver.bind @term low 0 bit 0
  }
}

// -----

!union = !simulation.unpacked_union<fields = [
    #simulation.field<name = "a", type = !simulation.logic<8>, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "b", type = !simulation.unpacked_array<0 : 1 x !simulation.logic<8>>, ordinal = 1, packedOffset = 0>
  ], isTagged = false>
!struct = !simulation.unpacked_struct<[
    #simulation.field<name = "x", type = !simulation.logic<1>, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "u", type = !union, ordinal = 1, packedOffset = 0>]>

// CHECK-LABEL: simulation.design @both
// CHECK: simulation.vpi_terminal_driver.bind @term low 0 bit 4
module {
  simulation.design @both {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.net.decl 0 in 1 : !struct design
    simulation.driver.decl 0 in 1 drives 0 : !struct design <{driven_low = 4 : i64, driven_width = 1 : i64}>
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_definition.decl @kind type 21 name "buf" primitive_type 7
    simulation.vpi_object.anchor @gate id 1 type 21 in 1 parent @top ordinal 0 hierarchy "top.g" debug "g" <{primitive_input_count = 0 : i64}>
    simulation.vpi_definition.bind @gate to @kind
    simulation.vpi_object.anchor @term id 2 type 46 in 1 parent @gate ordinal 0 hierarchy "" debug "" {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 2 : i32>]>}
    simulation.vpi_terminal_driver.bind @term low 0 bit 4
  }
}

// -----

!union = !simulation.unpacked_union<fields = [
    #simulation.field<name = "a", type = !simulation.logic<8>, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "b", type = !simulation.unpacked_array<0 : 1 x !simulation.logic<8>>, ordinal = 1, packedOffset = 0>
  ], isTagged = false>
!struct = !simulation.unpacked_struct<[
    #simulation.field<name = "x", type = !simulation.logic<1>, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "u", type = !union, ordinal = 1, packedOffset = 0>]>

// CHECK-LABEL: simulation.design @one
// CHECK: simulation.vpi_terminal_driver.bind @term low 0 bit 12
module {
  simulation.design @one {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.net.decl 0 in 1 : !struct design
    simulation.driver.decl 0 in 1 drives 0 : !struct design <{driven_low = 12 : i64, driven_width = 1 : i64}>
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_definition.decl @kind type 21 name "buf" primitive_type 7
    simulation.vpi_object.anchor @gate id 1 type 21 in 1 parent @top ordinal 0 hierarchy "top.g" debug "g" <{primitive_input_count = 0 : i64}>
    simulation.vpi_definition.bind @gate to @kind
    simulation.vpi_object.anchor @term id 2 type 46 in 1 parent @gate ordinal 0 hierarchy "" debug "" {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 2 : i32>]>}
    simulation.vpi_terminal_driver.bind @term low 0 bit 12
  }
}
