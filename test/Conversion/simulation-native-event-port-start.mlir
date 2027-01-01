// RUN: talos-opt %s --test-talos-simulation-to-native | FileCheck %s \
// RUN:   --implicit-check-not='@port.__talos_start' \
// RUN:   --implicit-check-not='@index.__talos_start' \
// RUN:   --implicit-check-not='@slice.__talos_start'

// The index and both ports must run in spawn order, even though only one
// port has a startup marker. A late update cannot redirect an existing
// wait to the selected event (IEEE 1800-2023 4.9.1, 4.9.6, 15.5.5.1).
// CHECK: @port.__talos_spawn_plan
// CHECK: @index.__talos_spawn_plan
// CHECK: @slice.__talos_spawn_plan

!ctx = !simulation.context
!int = !simulation.ref<i32>
!ref = !simulation.ref<!simulation.event>
!array = !simulation.unpacked_array<0 : 2 x !simulation.event>
!pair = !simulation.unpacked_array<0 : 1 x !simulation.event>
!src = !simulation.ref<!array>
!dst = !simulation.ref<!pair>
module attributes {llvm.data_layout = "e-p:64:64-i64:64",
                   schedule.native_scheduler = 3 : i32} {
  simulation.design @d attributes {schedule.computed_event_startup} {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.event design
    simulation.storage.decl 1 in 0 : !simulation.event design
    simulation.storage.decl 2 in 0 : !array design
    simulation.storage.decl 3 in 0 : !pair design
    simulation.storage.decl 4 in 0 : i32 design
    simulation.storage.decl 5 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 port_input hierarchy "port"
    simulation.code_unit.decl 3 in 0 port_input hierarchy "slice"
    simulation.code_unit.decl 4 in 0 initial hierarchy "waiter"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "index"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p = simulation.spawn @port(%ctx) : !ctx -> !simulation.process
      %i = simulation.spawn @index(%ctx) : !ctx -> !simulation.process
      %s = simulation.spawn @slice(%ctx) : !ctx -> !simulation.process
      %w = simulation.spawn @waiter(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @port(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 9 : i32, code_unit_id = 2 : i64}>
        attributes {schedule.computed_event_startup} {
      cf.br ^copy
    ^copy:
      %e = simulation.context.storage %ctx[0] : !ref
      %b = simulation.context.storage %ctx[1] : !ref
      %v = simulation.ref.load %e : !ref -> !simulation.event
      simulation.ref.store %v to %b : !simulation.event, !ref
      simulation.suspend.change %e to ^copy : !ref
    }
    simulation.func @index(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      cf.br ^assign
    ^assign:
      %i = simulation.context.storage %ctx[4] : !int
      %ix = simulation.context.storage %ctx[5] : !int
      %v = simulation.ref.load %i : !int -> i32
      %one = arith.constant 1 : i32
      %sum = arith.addi %v, %one : i32
      simulation.ref.store %sum to %ix : i32, !int
      simulation.suspend.change %i to ^assign : !int
    }
    simulation.func @slice(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 9 : i32, code_unit_id = 3 : i64}> {
      cf.br ^copy
    ^copy:
      %e = simulation.context.storage %ctx[2] : !src
      %b = simulation.context.storage %ctx[3] : !dst
      %ix = simulation.context.storage %ctx[5] : !int
      %index = simulation.ref.load %ix : !int -> i32
      %r1 = simulation.ref.array_element %e[%index] : (!src, i32) -> !ref
      %r2 = simulation.ref.subelement %e[[2]] : !src -> !ref
      %x = simulation.ref.load %r1 : !ref -> !simulation.event
      %y = simulation.ref.load %r2 : !ref -> !simulation.event
      %v = simulation.aggregate.construct %x, %y
          : (!simulation.event, !simulation.event) -> !pair
      simulation.ref.store %v to %b : !pair, !dst
      simulation.suspend.any %e, %ix edges [0, 0] to ^copy : !src, !int
    }
    simulation.func @waiter(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %b = simulation.context.storage %ctx[3] : !dst
      %r = simulation.ref.subelement %b[[0]] : !dst -> !ref
      %v = simulation.ref.load %r : !ref -> !simulation.event
      simulation.suspend.event %v to ^done
    ^done:
      simulation.return
    }
  }
}
