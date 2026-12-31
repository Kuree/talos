// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false}))' | FileCheck %s

// Two processes write a default and then the final value into one element of a
// fixed array and wait for the whole array of the other, so they can wake each
// other for ever (IEEE 1800-2023 4.7, 9.4.2). The first one gets a filter: it
// passes over a wake-up if its array is as at the last ones.

// CHECK-LABEL: simulation.design @two_state
// CHECK: simulation.storage.decl [[#COPY:]] in 0 : !simulation.unpacked_array<0 : 3 x i8> {{.*}}schedule.exchange_state
// CHECK: simulation.func @first
// CHECK: %[[NOW:.*]] = simulation.ref.load {{.*}} -> !simulation.unpacked_array<0 : 3 x i8>
// CHECK: %[[REF:.*]] = simulation.context.storage %{{.*}}[[[#COPY]]]
// CHECK: %[[BEFORE:.*]] = simulation.ref.load %[[REF]]
// CHECK: simulation.array.compare case_eq %[[NOW]], %[[BEFORE]]
// CHECK: simulation.scheduler.cohort
// CHECK: simulation.func @second
// CHECK-NOT: simulation.suspend.delay
!arr = !simulation.unpacked_array<0 : 3 x i8>
!aref = !simulation.ref<!arr>
!elem = i8
!ref = !simulation.ref<!elem>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @two_state {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !arr design
    simulation.storage.decl 1 in 0 : !arr design
    simulation.code_unit.decl 1 in 0 always hierarchy "t.first"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %in = simulation.context.storage %ctx[0] : !aref
      %out = simulation.context.storage %ctx[1] : !aref
      %to = simulation.ref.subelement %out[[2]] : !aref -> !ref
      %from = simulation.ref.subelement %in[[2]] : !aref -> !ref
      %none = arith.constant 0 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in edges [0] to ^body {schedule.top_level_wildcard_wait} : !aref
    ^body:
      simulation.ref.store %none to %to : !elem, !ref
      %value = simulation.ref.load %from : !ref -> !elem
      simulation.ref.store %value to %to : !elem, !ref
      cf.br ^wait
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %in = simulation.context.storage %ctx[1] : !aref
      %out = simulation.context.storage %ctx[0] : !aref
      %to = simulation.ref.subelement %out[[2]] : !aref -> !ref
      %from = simulation.ref.subelement %in[[2]] : !aref -> !ref
      %none = arith.constant 0 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in edges [0] to ^body {schedule.top_level_wildcard_wait} : !aref
    ^body:
      simulation.ref.store %none to %to : !elem, !ref
      %value = simulation.ref.load %from : !ref -> !elem
      simulation.ref.store %value to %to : !elem, !ref
      cf.br ^wait
    }
  }
}

// -----

// Here each process also reads the array that it writes, which a filter does
// not allow. The first one waits late: it runs again only if its arrays are not
// as before the pause.
// CHECK-LABEL: simulation.design @four_state
// CHECK: simulation.func @first
// CHECK: %[[BEFORE:.*]] = simulation.ref.load {{.*}} -> !simulation.unpacked_array<0 : 1 x !simulation.unpacked_array<0 : 1 x !simulation.logic<70>>>
// CHECK: simulation.suspend.delay
// CHECK: %[[NOW:.*]] = simulation.ref.load {{.*}} -> !simulation.unpacked_array<0 : 1 x !simulation.unpacked_array<0 : 1 x !simulation.logic<70>>>
// CHECK-NEXT: simulation.array.compare case_eq %[[NOW]], %[[BEFORE]]
// CHECK: simulation.func @second
// CHECK-NOT: simulation.suspend.delay
!arr = !simulation.unpacked_array<0 : 1 x !simulation.unpacked_array<0 : 1 x !simulation.logic<70>>>
!aref = !simulation.ref<!arr>
!elem = !simulation.logic<70>
!ref = !simulation.ref<!elem>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @four_state {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !arr design
    simulation.storage.decl 1 in 0 : !arr design
    simulation.code_unit.decl 1 in 0 always hierarchy "t.first"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %in = simulation.context.storage %ctx[0] : !aref
      %out = simulation.context.storage %ctx[1] : !aref
      %to = simulation.ref.subelement %out[[1, 0]] : !aref -> !ref
      %from = simulation.ref.subelement %in[[1, 0]] : !aref -> !ref
      %none = simulation.logic.constant 0 : i70, 0 : i70 : !simulation.logic<70>
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %out edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !aref, !aref
    ^body:
      simulation.ref.store %none to %to : !elem, !ref
      %value = simulation.ref.load %from : !ref -> !elem
      simulation.ref.store %value to %to : !elem, !ref
      cf.br ^wait
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %in = simulation.context.storage %ctx[1] : !aref
      %out = simulation.context.storage %ctx[0] : !aref
      %to = simulation.ref.subelement %out[[1, 0]] : !aref -> !ref
      %from = simulation.ref.subelement %in[[1, 0]] : !aref -> !ref
      %none = simulation.logic.constant 0 : i70, 0 : i70 : !simulation.logic<70>
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %out edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !aref, !aref
    ^body:
      simulation.ref.store %none to %to : !elem, !ref
      %value = simulation.ref.load %from : !ref -> !elem
      simulation.ref.store %value to %to : !elem, !ref
      cf.br ^wait
    }
  }
}

// -----

// Both wait for a large array that neither writes. A late wait would copy it in
// every run for an exchange that may never happen. A filter compares it only
// once in a while.
// CHECK-LABEL: simulation.design @large_input
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.scheduler.cohort
// CHECK-NOT: simulation.suspend.delay
!aref = !simulation.ref<!simulation.unpacked_array<0 : 64 x i8>>
!ref = !simulation.ref<i8>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @large_input {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.unpacked_array<0 : 64 x i8> design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 always hierarchy "t.first"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %mem = simulation.context.storage %ctx[0] : !aref
      %in = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[2] : !ref
      %none = arith.constant 0 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %mem edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !ref, !aref
    ^body:
      simulation.ref.store %none to %out : i8, !ref
      %value = simulation.ref.load %in : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      cf.br ^wait
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %mem = simulation.context.storage %ctx[0] : !aref
      %in = simulation.context.storage %ctx[2] : !ref
      %out = simulation.context.storage %ctx[1] : !ref
      %none = arith.constant 0 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %mem edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !ref, !aref
    ^body:
      simulation.ref.store %none to %out : i8, !ref
      %value = simulation.ref.load %in : !ref -> i8
      simulation.ref.store %value to %out : i8, !ref
      cf.br ^wait
    }
  }
}
