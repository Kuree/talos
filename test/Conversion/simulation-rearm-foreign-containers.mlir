// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false}))' | FileCheck %s

// Two processes write a default and then the final value, so they can wake
// each other for ever (IEEE 1800-2023 4.7, 9.4.2). A memory that neither
// writes is never copied to prevent that.

// The process that does not read the memory waits late.
// CHECK-LABEL: simulation.design @one_reader
// CHECK: simulation.func @first
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.func @second
// CHECK: simulation.suspend.delay
!mem = !simulation.queue<i8, 0>
!mref = !simulation.ref<!mem>
!ref = !simulation.ref<f64>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @one_reader {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !mem design
    simulation.storage.decl 1 in 0 : f64 design
    simulation.storage.decl 2 in 0 : f64 design
    simulation.code_unit.decl 1 in 0 always hierarchy "t.first"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %mem = simulation.context.storage %ctx[0] : !mref
      %in = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[2] : !ref
      %none = arith.constant 0.0 : f64
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %mem edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !ref, !mref
    ^body:
      simulation.ref.store %none to %out : f64, !ref
      %i = simulation.ref.load %in : !ref -> f64
      %q = simulation.ref.load %mem : !mref -> !mem
      %index = arith.fptosi %i : f64 to i64
      %byte = simulation.container.read %q, %index : (!mem, i64) -> i8
      %value = arith.sitofp %byte : i8 to f64
      simulation.ref.store %value to %out : f64, !ref
      cf.br ^wait
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %in = simulation.context.storage %ctx[2] : !ref
      %out = simulation.context.storage %ctx[1] : !ref
      %none = arith.constant 0.0 : f64
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in edges [0] to ^body {schedule.top_level_wildcard_wait} : !ref
    ^body:
      simulation.ref.store %none to %out : f64, !ref
      %i = simulation.ref.load %in : !ref -> f64
      %value = arith.addf %i, %i : f64
      simulation.ref.store %value to %out : f64, !ref
      cf.br ^wait
    }
  }
}

// -----

// Both read it: nothing changes.
// CHECK-LABEL: simulation.design @two_readers
// CHECK-NOT: simulation.container.clone
// CHECK-NOT: simulation.suspend.delay
!mem = !simulation.queue<i8, 0>
!mref = !simulation.ref<!mem>
!ref = !simulation.ref<i8>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @two_readers {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !mem design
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
      %mem = simulation.context.storage %ctx[0] : !mref
      %in = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[2] : !ref
      %none = arith.constant 0 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %mem edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !ref, !mref
    ^body:
      simulation.ref.store %none to %out : i8, !ref
      %i = simulation.ref.load %in : !ref -> i8
      %q = simulation.ref.load %mem : !mref -> !mem
      %index = arith.extui %i : i8 to i64
      %value = simulation.container.read %q, %index : (!mem, i64) -> i8
      simulation.ref.store %value to %out : i8, !ref
      cf.br ^wait
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %mem = simulation.context.storage %ctx[0] : !mref
      %in = simulation.context.storage %ctx[2] : !ref
      %out = simulation.context.storage %ctx[1] : !ref
      %none = arith.constant 0 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %mem edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !ref, !mref
    ^body:
      simulation.ref.store %none to %out : i8, !ref
      %i = simulation.ref.load %in : !ref -> i8
      %q = simulation.ref.load %mem : !mref -> !mem
      %index = arith.extui %i : i8 to i64
      %value = simulation.container.read %q, %index : (!mem, i64) -> i8
      simulation.ref.store %value to %out : i8, !ref
      cf.br ^wait
    }
  }
}
