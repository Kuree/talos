// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures)' | FileCheck %s

// The generated body of a process that is given one element of an array, and a
// task that is given part of one, name that part themselves, as they do a whole
// variable: generated code has no other way to know which state it reads.
// CHECK-LABEL: simulation.func @root(
// CHECK: simulation.call @task(%{{[^,]*}}) :
// CHECK-LABEL: simulation.func private @body(
// CHECK-SAME: %{{[^,]*}}) <{
// CHECK: %[[ARRAY:.+]] = simulation.context.storage %{{.+}}[0]
// CHECK: %[[ELEMENT:.+]] = simulation.ref.subelement %[[ARRAY]][{{\[}}2]]
// CHECK: simulation.ref.load %[[ELEMENT]]
// CHECK-LABEL: simulation.func private @task(
// CHECK: %[[ARRAY:.+]] = simulation.context.storage %{{.+}}[0]
// CHECK: %[[ELEMENT:.+]] = simulation.ref.subelement %[[ARRAY]][{{\[}}2]]
// CHECK: %[[BITS:.+]] = simulation.ref.extract %[[ELEMENT]] from 4
// CHECK: simulation.ref.load %[[BITS]]

!c = !simulation.context
!a = !simulation.unpacked_array<0 : 3 x i32>
!r = !simulation.ref<i32>
!s = !simulation.ref<i8>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @test {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !a design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "test.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "test.process"
    simulation.code_unit.decl 3 in 0 function hierarchy "test.task"
    simulation.code_unit.decl 4 in 0 function hierarchy "test.body" <{internal}>
    simulation.func @root(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<!a>
      %r = simulation.ref.subelement %a[[2]] : !simulation.ref<!a> -> !r
      %s = simulation.ref.extract %r from 4 : !r -> !s
      %p = simulation.spawn @process(%ctx, %r) : !c, !r -> !simulation.process
      simulation.call @task(%ctx, %s) : (!c, !s) -> ()
      simulation.return
    }
    simulation.func private @process(%ctx: !c {simulation.capture_kind = 0 : i32}, %r: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64, simulation.descriptor_low = 64 : i64, simulation.descriptor_root_type = !a, simulation.descriptor_indices = array<i64: 2>, simulation.descriptor_aggregate_type = i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> attributes {schedule.eval.body = @body} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %r to ^run <{site = #schedule.continuation<id = 1>}> : !r
    ^run:
      %v = simulation.ref.load %r : !r -> i32
      simulation.ref.store %v to %r : i32, !r
      cf.br ^wait
    }
    simulation.func private @body(%ctx: !c {simulation.capture_kind = 0 : i32}, %r: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64, simulation.descriptor_low = 64 : i64, simulation.descriptor_root_type = !a, simulation.descriptor_indices = array<i64: 2>, simulation.descriptor_aggregate_type = i32}) <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> attributes {schedule.eval.borrowed_captures, schedule.eval.continuation = 1 : i32, schedule.eval.raw_captures, schedule.eval.source_owners = [#schedule.source_owner<codeUnit = 2 : i64, continuation = 1 : i32>]} {
      %v = simulation.ref.load %r : !r -> i32
      simulation.ref.store %v to %r : i32, !r
      simulation.return
    }
    simulation.func private @task(%ctx: !c {simulation.capture_kind = 0 : i32}, %s: !s {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64, simulation.descriptor_low = 68 : i64, simulation.descriptor_root_type = !a, simulation.descriptor_indices = array<i64: 2>, simulation.descriptor_aggregate_type = i32, simulation.descriptor_packed_low = 4 : i64}) <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %v = simulation.ref.load %s : !s -> i8
      simulation.ref.store %v to %s : i8, !s
      simulation.return
    }
  }
}
