// RUN: talos-opt %s --split-input-file --test-talos-simulation-to-native \
// RUN:   | FileCheck %s --implicit-check-not='.__talos_start'

// Even an unrelated class handle keeps the index in root order. The other
// cases copy an aggregate with an event and a virtual interface through
// ports. A later assignment cannot redirect a wait (4.7, 4.9.1, 15.5.5.1).

// CHECK: @index.__talos_spawn_plan
// CHECK: @copy.__talos_spawn_plan
!ctx = !simulation.context
!int = !simulation.ref<i32>
!handle = !simulation.unpacked_struct<[
    #simulation.field<name = "ev", type = !simulation.event, ordinal = 0,
                      packedOffset = 0>]>
!ref = !simulation.ref<!handle>
!array = !simulation.unpacked_array<0 : 1 x !handle>
!src = !simulation.ref<!array>
module attributes {llvm.data_layout = "e-p:64:64-i64:64",
                   schedule.native_scheduler = 3 : i32} {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !array design
    simulation.storage.decl 1 in 0 : !handle design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "index"
    simulation.code_unit.decl 3 in 0 port_output hierarchy "copy"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %i = simulation.spawn @index(%ctx) : !ctx -> !simulation.process
      %c = simulation.spawn @copy(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @index(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^assign
    ^assign:
      %i = simulation.context.storage %ctx[2] : !int
      %ix = simulation.context.storage %ctx[3] : !int
      %v = simulation.ref.load %i : !int -> i32
      %one = arith.constant 1 : i32
      %sum = arith.addi %v, %one : i32
      simulation.ref.store %sum to %ix : i32, !int
      simulation.suspend.change %i to ^assign : !int
    }
    simulation.func @copy(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 10 : i32, code_unit_id = 3 : i64}> {
      cf.br ^assign
    ^assign:
      %from = simulation.context.storage %ctx[0] : !src
      %to = simulation.context.storage %ctx[1] : !ref
      %ix = simulation.context.storage %ctx[3] : !int
      %i = simulation.ref.load %ix : !int -> i32
      %r = simulation.ref.array_element %from[%i] : (!src, i32) -> !ref
      %v = simulation.ref.load %r : !ref -> !handle
      simulation.ref.store %v to %to : !handle, !ref
      simulation.suspend.any %from, %ix edges [0, 0] to ^assign : !src, !int
    }
  }
}

// -----

// CHECK: @index.__talos_spawn_plan
!ctx = !simulation.context
!int = !simulation.ref<i32>
module attributes {llvm.data_layout = "e-p:64:64-i64:64",
                   schedule.native_scheduler = 3 : i32} {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.class.decl @cell id 1 <{
      is_abstract = false, is_final = false, is_interface = false}>
    simulation.storage.decl 0 in 0 : !simulation.class_handle<@cell> design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 port_input hierarchy "index"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %i = simulation.spawn @index(%ctx) : !ctx -> !simulation.process
      %ix = simulation.context.storage %ctx[2] : !int
      %v = simulation.ref.load %ix : !int -> i32
      simulation.return
    }
    simulation.func @index(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 9 : i32, code_unit_id = 2 : i64}> {
      cf.br ^assign
    ^assign:
      %i = simulation.context.storage %ctx[1] : !int
      %ix = simulation.context.storage %ctx[2] : !int
      %v = simulation.ref.load %i : !int -> i32
      %one = arith.constant 1 : i32
      %sum = arith.addi %v, %one : i32
      simulation.ref.store %sum to %ix : i32, !int
      simulation.suspend.change %i to ^assign : !int
    }
  }
}

// -----

// CHECK: @index.__talos_spawn_plan
// CHECK: @copy.__talos_spawn_plan
!ctx = !simulation.context
!int = !simulation.ref<i32>
!handle = !simulation.virtual_interface<"@bus", "">
!ref = !simulation.ref<!handle>
!array = !simulation.unpacked_array<0 : 1 x !handle>
!src = !simulation.ref<!array>
module attributes {llvm.data_layout = "e-p:64:64-i64:64",
                   schedule.native_scheduler = 3 : i32} {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !array design
    simulation.storage.decl 1 in 0 : !handle design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "index"
    simulation.code_unit.decl 3 in 0 port_input hierarchy "copy"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %i = simulation.spawn @index(%ctx) : !ctx -> !simulation.process
      %c = simulation.spawn @copy(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @index(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^assign
    ^assign:
      %i = simulation.context.storage %ctx[2] : !int
      %ix = simulation.context.storage %ctx[3] : !int
      %v = simulation.ref.load %i : !int -> i32
      %one = arith.constant 1 : i32
      %sum = arith.addi %v, %one : i32
      simulation.ref.store %sum to %ix : i32, !int
      simulation.suspend.change %i to ^assign : !int
    }
    simulation.func @copy(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 9 : i32, code_unit_id = 3 : i64}> {
      cf.br ^assign
    ^assign:
      %from = simulation.context.storage %ctx[0] : !src
      %to = simulation.context.storage %ctx[1] : !ref
      %ix = simulation.context.storage %ctx[3] : !int
      %i = simulation.ref.load %ix : !int -> i32
      %r = simulation.ref.array_element %from[%i] : (!src, i32) -> !ref
      %v = simulation.ref.load %r : !ref -> !handle
      simulation.ref.store %v to %to : !handle, !ref
      simulation.suspend.any %from, %ix edges [0, 0] to ^assign : !src, !int
    }
  }
}
