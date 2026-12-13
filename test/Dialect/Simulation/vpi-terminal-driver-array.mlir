// RUN: talos-opt %s | FileCheck %s
// CHECK: simulation.vpi_terminal_driver.bind @term low 0 high 1 bit 13
!array = !simulation.unpacked_array<0 : 1 x !simulation.unpacked_array<5 : 4 x !simulation.logic<4>>>

module {
  simulation.design @conditional {
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.net.decl 0 in 1 : !array design
    simulation.driver.decl 0 in 1 drives 0 : !array design <{driven_low = 13 : i64, driven_width = 1 : i64, strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_group = 5 : i64, simulation.strength_bank = 0 : i32}
    simulation.driver.decl 1 in 1 drives 0 : !array design <{driven_low = 13 : i64, driven_width = 1 : i64, strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_group = 5 : i64, simulation.strength_bank = 1 : i32}
    simulation.vpi_object.anchor @top id 0 type 32 in 1 ordinal 0 hierarchy "top" debug "top" <{backing = #simulation.vpi_backing<kind = scope, id = 1 : i64>}>
    simulation.vpi_definition.decl @kind type 21 name "bufif1" primitive_type 10
    simulation.vpi_object.anchor @gate id 1 type 21 in 1 parent @top ordinal 0 hierarchy "top.g" debug "g" <{primitive_input_count = 2 : i64}>
    simulation.vpi_definition.bind @gate to @kind
    simulation.vpi_object.anchor @term id 2 type 46 in 1 parent @gate ordinal 0 hierarchy "" debug "" {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 2 : i32>]>}
    simulation.vpi_object.anchor @data id 3 type 46 in 1 parent @gate ordinal 1 hierarchy "" debug "" {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 1 : i32>]>}
    simulation.vpi_object.anchor @enable id 4 type 46 in 1 parent @gate ordinal 2 hierarchy "" debug "" {vpi_properties = #simulation.vpi_properties<[#simulation.vpi_property<selector = 20 : i32, value = 1 : i32>]>}
    simulation.vpi_terminal_driver.bind @term low 0 high 1 bit 13
  }
}
