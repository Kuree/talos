// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-prune-own-update-waits))' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1: a wait leaves out what the process alone writes,
// and it ignores own updates only as long as one can reach what is left.
!ref = !simulation.ref<i8>
!array = !simulation.unpacked_array<0 : 3 x i8>
!queue = !simulation.queue<i8, 0>
!net = !simulation.net<i8>
module {
  simulation.design @users {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design <{observability = 2 : i32}>
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : !array design
    simulation.storage.decl 4 in 0 : i8 design
    simulation.net.decl 0 in 0 : i8 design
    simulation.driver.decl 0 in 0 drives 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "rest"
    simulation.code_unit.decl 3 in 0 always_latch hierarchy "ends"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "kept"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "drives"
    simulation.code_unit.decl 6 in 0 always hierarchy "other"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "calls"
    simulation.code_unit.decl 8 in 0 function hierarchy "shared"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @rest(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @ends(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @kept(%ctx) : !simulation.context -> !simulation.process
      %p3 = simulation.spawn @drives(%ctx) : !simulation.context -> !simulation.process
      %p4 = simulation.spawn @other(%ctx) : !simulation.context -> !simulation.process
      %p5 = simulation.spawn @calls(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    // What is left keeps its edge, and the wait all else that it carries. That
    // an application may write %x too changes nothing (9.2.2.2.1 b).
    // CHECK-LABEL: simulation.func private @rest(
    // CHECK: %[[Y:.*]] = simulation.context.storage %arg0[0]
    // CHECK: %[[N:.*]] = simulation.context.net
    // CHECK: simulation.suspend.any %[[Y]], %[[N]], %[[Y]] edges [4, 0] to ^bb1 <{resume_region = 2 : i32, site = #schedule.continuation<id = 7>}> {schedule.procedural_event_wait} :
    simulation.func private @rest(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %y = simulation.context.storage %ctx[0] : !ref
      %x = simulation.context.storage %ctx[1] : !ref
      %n = simulation.context.net %ctx[0] : !net
      cf.br ^body(%y : !ref)
    ^body(%same: !ref):
      %one = arith.constant 1 : i8
      simulation.nba.enqueue %one to %x : (i8, !ref) -> ()
      simulation.suspend.any %x, %y, %n, %y edges [4, 4, 0] to ^body <{resume_region = 2 : i32, site = #schedule.continuation<id = 7>}> {schedule.own_updates_ignored_wait, schedule.procedural_event_wait} : !ref, !ref, !net, !ref
    }
    // A process with nothing left to wait for ends.
    // CHECK-LABEL: simulation.func private @ends(
    // CHECK: simulation.nba.enqueue
    // CHECK-NEXT: simulation.return
    simulation.func private @ends(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 6 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.context.storage %ctx[2] : !ref
      cf.br ^body
    ^body:
      %one = arith.constant 1 : i8
      simulation.nba.enqueue %one to %x : (i8, !ref) -> ()
      simulation.suspend.change %x to ^body {schedule.own_updates_ignored_wait} : !ref
    }
    // An element that an index selects, one of which @other writes; the contents
    // of an object.
    // CHECK-LABEL: simulation.func private @kept(
    // CHECK: simulation.suspend.any %{{.*}}, %{{.*}} edges [0, 0] to ^bb1 {schedule.own_updates_ignored_wait} :
    simulation.func private @kept(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %one = arith.constant 1 : i8
      %array = simulation.context.storage %ctx[3] : !simulation.ref<!array>
      %element = simulation.ref.array_element %array[%one] : (!simulation.ref<!array>, i8) -> !ref
      %queue = simulation.managed.null : !queue
      %contents = simulation.managed.watch container_size %queue : !queue
      cf.br ^body
    ^body:
      simulation.nba.enqueue %one to %element : (i8, !ref) -> ()
      simulation.suspend.any %element, %contents edges [0, 0] to ^body {schedule.own_updates_ignored_wait} : !ref, !simulation.managed_watch
    }
    // A net that the process itself drives.
    // CHECK-LABEL: simulation.func private @drives(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 {schedule.own_updates_ignored_wait} : !simulation.net<i8>
    simulation.func private @drives(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      %one = arith.constant 1 : i8
      %n = simulation.context.net %ctx[0] : !net
      %driver = simulation.context.driver %ctx[0] : !simulation.driver<i8>
      cf.br ^body
    ^body:
      simulation.nba.enqueue %one to %driver : (i8, !simulation.driver<i8>) -> ()
      simulation.suspend.change %n to ^body {schedule.own_updates_ignored_wait} : !net
    }
    // A variable that only a function writes, which @other calls too.
    // CHECK-LABEL: simulation.func private @calls(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 {schedule.own_updates_ignored_wait} : !simulation.ref<i8>
    simulation.func private @calls(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> {
      %x = simulation.context.storage %ctx[4] : !ref
      cf.br ^body
    ^body:
      simulation.call @shared(%ctx) : (!simulation.context) -> ()
      simulation.suspend.change %x to ^body {schedule.own_updates_ignored_wait} : !ref
    }
    simulation.func private @shared(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 8 : i64}> {
      %one = arith.constant 1 : i8
      %x = simulation.context.storage %ctx[4] : !ref
      simulation.nba.enqueue %one to %x : (i8, !ref) -> ()
      simulation.return
    }
    simulation.func private @other(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      %one = arith.constant 1 : i8
      %array = simulation.context.storage %ctx[3] : !simulation.ref<!array>
      %element = simulation.ref.subelement %array[[3]] : !simulation.ref<!array> -> !ref
      simulation.nba.enqueue %one to %element : (i8, !ref) -> ()
      simulation.call @shared(%ctx) : (!simulation.context) -> ()
      simulation.return
    }
  }
}
