// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph))' | FileCheck %s

// A graph rebuild numbers continuation sites after the new graph's fragments.
// Eval bodies, their exits that rearm the wait, and source owners that name a
// site by number follow it to its new number. A name whose wait is gone, on an actor with several others,
// names no continuation (-1) or is dropped, so it can never name another wait
// of its actor.

// CHECK-LABEL: simulation.func private @one(
// CHECK: simulation.suspend.change {{.*}} <{site = #schedule.continuation<id = [[ONE:[0-9]+]]>}>
// CHECK-LABEL: simulation.func private @two(
// CHECK: simulation.suspend.change {{.*}} to ^[[SECOND:bb[0-9]+]] <{site = #schedule.continuation<id = {{[0-9]+}}>}>
// CHECK: ^[[SECOND]]:
// CHECK-NEXT: simulation.suspend.change {{.*}} <{site = #schedule.continuation<id = [[SECOND_SITE:[0-9]+]]>}>
// CHECK-LABEL: simulation.func private @one_body(
// CHECK-SAME: schedule.eval.continuation = [[ONE]] : i32
// CHECK-SAME: schedule.eval.source_owners = [#schedule.source_owner<codeUnit = 1 : i64, continuation = [[ONE]] : i32>]
// CHECK: simulation.context.storage {{.*}}schedule.eval.source_owner = #schedule.source_owner<codeUnit = 1 : i64, continuation = [[ONE]] : i32>
// CHECK: simulation.return {schedule.eval.rearm_continuation = [[ONE]] : i32}
// CHECK-LABEL: simulation.func private @two_body(
// CHECK-SAME: schedule.eval.continuation = -1 : i32
// CHECK-SAME: schedule.eval.source_owners = [#schedule.source_owner<codeUnit = 2 : i64, continuation = [[SECOND_SITE]] : i32>]

module {
  simulation.design @renumber {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 always hierarchy "top.one"
    simulation.code_unit.decl 2 in 0 always hierarchy "top.two"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.one_body"
    simulation.code_unit.decl 4 in 0 function hierarchy "top.two_body"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %one = simulation.spawn @one(%ctx) : !simulation.context -> !simulation.process
      %two = simulation.spawn @two(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @one(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> attributes {schedule.eval.body = @one_body} {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %out = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      cf.br ^loop
    ^loop:
      %value = simulation.ref.load %in : !simulation.ref<i1> -> i1
      simulation.ref.store %value to %out : i1, !simulation.ref<i1>
      simulation.suspend.change %in to ^loop <{site = #schedule.continuation<id = 42>}> : !simulation.ref<i1>
    }

    simulation.func private @two(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> attributes {schedule.eval.body = @two_body} {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      cf.br ^first
    ^first:
      simulation.suspend.change %in to ^second <{site = #schedule.continuation<id = 50>}> : !simulation.ref<i1>
    ^second:
      simulation.suspend.change %in to ^first <{site = #schedule.continuation<id = 51>}> : !simulation.ref<i1>
    }

    simulation.func private @one_body(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> attributes {schedule.eval.continuation = 42 : i32, schedule.eval.source_owners = [#schedule.source_owner<codeUnit = 1 : i64, continuation = 42 : i32>]} {
      %in = simulation.context.storage %ctx[0] {schedule.eval.source_owner = #schedule.source_owner<codeUnit = 1 : i64, continuation = 42 : i32>} : !simulation.ref<i1>
      simulation.return {schedule.eval.rearm_continuation = 42 : i32}
    }

    simulation.func private @two_body(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> attributes {schedule.eval.continuation = 99 : i32, schedule.eval.source_owners = [#schedule.source_owner<codeUnit = 2 : i64, continuation = 51 : i32>, #schedule.source_owner<codeUnit = 2 : i64, continuation = 99 : i32>]} {
      simulation.return
    }
  }
}
