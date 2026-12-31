// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false},talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// @a exchanges default values with @b and with @c. A filter on the waits of
// @b and @c ends both exchanges, since each cycle has one of them: none of the
// three suspends once more (IEEE 1800-2023 4.7, 9.4.2).
// CHECK-LABEL: simulation.design @two_partners
// CHECK-NOT: simulation.suspend.delay
// CHECK-LABEL: simulation.func @a(
// CHECK-NOT: simulation.scheduler.cohort
// CHECK: schedule.exchange_countdown
// CHECK-LABEL: simulation.func @b(
// CHECK: simulation.scheduler.cohort
// CHECK-LABEL: simulation.func @c(
// CHECK: simulation.scheduler.cohort
// CHECK-NOT: simulation.suspend.delay
// CHECK: {{^// -+$}}

!bit = !simulation.ref<i1>
!ref = !simulation.ref<i8>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @two_partners {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i8 design
    simulation.storage.decl 5 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.b"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "top.c"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      %c = simulation.spawn @c(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      %z = simulation.context.storage %ctx[2] : !ref
      %s = simulation.context.storage %ctx[3] : !bit
      %out = simulation.context.storage %ctx[4] : !ref
      %base = simulation.context.storage %ctx[5] : !ref
      %on = arith.constant 5 : i8
      cf.br ^body
    ^body:
      %off = simulation.ref.load %base : !ref -> i8
      simulation.ref.store %off to %x : i8, !ref
      %start = simulation.ref.load %s : !bit -> i1
      cf.cond_br %start, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %x : i8, !ref
      cf.br ^join
    ^join:
      %first = simulation.ref.load %y : !ref -> i8
      %second = simulation.ref.load %z : !ref -> i8
      %result = arith.xori %first, %second : i8
      simulation.ref.store %result to %out : i8, !ref
      simulation.suspend.any %s, %y, %z, %base edges [0, 0, 0, 0] to ^body : !bit, !ref, !ref, !ref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      %base = simulation.context.storage %ctx[5] : !ref
      %on = arith.constant 5 : i8
      cf.br ^body
    ^body:
      %off = simulation.ref.load %base : !ref -> i8
      simulation.ref.store %off to %y : i8, !ref
      %w = simulation.ref.load %x : !ref -> i8
      %v = arith.cmpi eq, %w, %on : i8
      cf.cond_br %v, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %y : i8, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %x, %base edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func @c(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %base = simulation.context.storage %ctx[5] : !ref
      %on = arith.constant 5 : i8
      cf.br ^body
    ^body:
      %off = simulation.ref.load %base : !ref -> i8
      simulation.ref.store %off to %y : i8, !ref
      %w = simulation.ref.load %x : !ref -> i8
      %v = arith.cmpi eq, %w, %on : i8
      cf.cond_br %v, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %y : i8, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %x, %base edges [0, 0] to ^body : !ref, !ref
    }
  }
}

// -----

// @a wakes @b, @b wakes @c and @c wakes @a. No two of them exchange values, so
// one or more have to wait late.
// CHECK-LABEL: simulation.design @ring
// CHECK-NOT: schedule.exchange_countdown
// CHECK: simulation.suspend.delay {{.*}}schedule.active_preemption_rearm
// CHECK-NOT: schedule.exchange_countdown
// CHECK: {{^// -+$}}
!bit = !simulation.ref<i1>
!ref = !simulation.ref<i8>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @ring {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i8 design
    simulation.storage.decl 5 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.b"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "top.c"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      %c = simulation.spawn @c(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      %z = simulation.context.storage %ctx[2] : !ref
      %s = simulation.context.storage %ctx[3] : !bit
      %out = simulation.context.storage %ctx[4] : !ref
      %base = simulation.context.storage %ctx[5] : !ref
      %on = arith.constant 5 : i8
      cf.br ^body
    ^body:
      %off = simulation.ref.load %base : !ref -> i8
      simulation.ref.store %off to %x : i8, !ref
      %start = simulation.ref.load %s : !bit -> i1
      cf.cond_br %start, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %x : i8, !ref
      cf.br ^join
    ^join:
      %result = simulation.ref.load %z : !ref -> i8
      simulation.ref.store %result to %out : i8, !ref
      simulation.suspend.any %s, %z, %base edges [0, 0, 0] to ^body : !bit, !ref, !ref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      %base = simulation.context.storage %ctx[5] : !ref
      %on = arith.constant 5 : i8
      cf.br ^body
    ^body:
      %off = simulation.ref.load %base : !ref -> i8
      simulation.ref.store %off to %y : i8, !ref
      %w = simulation.ref.load %x : !ref -> i8
      %v = arith.cmpi eq, %w, %on : i8
      cf.cond_br %v, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %y : i8, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %x, %base edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func @c(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %base = simulation.context.storage %ctx[5] : !ref
      %on = arith.constant 5 : i8
      cf.br ^body
    ^body:
      %off = simulation.ref.load %base : !ref -> i8
      simulation.ref.store %off to %y : i8, !ref
      %w = simulation.ref.load %x : !ref -> i8
      %v = arith.cmpi eq, %w, %on : i8
      cf.cond_br %v, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %y : i8, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %x, %base edges [0, 0] to ^body : !ref, !ref
    }
  }
}

// -----

// The two values of the single bit y are computed, so whether they differ is
// not known. The exchange still needs a filter.
// CHECK-LABEL: simulation.design @computed_bit
// CHECK: simulation.scheduler.cohort
!bit = !simulation.ref<i1>
!ref = !simulation.ref<i8>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @computed_bit {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !bit
      %en = simulation.context.storage %ctx[2] : !bit
      %base = simulation.context.storage %ctx[3] : !ref
      %out = simulation.context.storage %ctx[4] : !bit
      %on = arith.constant 5 : i8
      cf.br ^body
    ^body:
      %off = simulation.ref.load %base : !ref -> i8
      simulation.ref.store %off to %x : i8, !ref
      %start = simulation.ref.load %en : !bit -> i1
      cf.cond_br %start, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %x : i8, !ref
      cf.br ^join
    ^join:
      %feedback = simulation.ref.load %y : !bit -> i1
      simulation.ref.store %feedback to %out : i1, !bit
      simulation.suspend.any %base, %en, %y edges [0, 0, 0] to ^body : !ref, !bit, !bit
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !bit
      %en = simulation.context.storage %ctx[2] : !bit
      %base = simulation.context.storage %ctx[3] : !ref
      %out = simulation.context.storage %ctx[5] : !ref
      %three = arith.constant 3 : i8
      cf.br ^body
    ^body:
      %value = simulation.ref.load %base : !ref -> i8
      %product = arith.muli %value, %value : i8
      %off = arith.trunci %product : i8 to i1
      simulation.ref.store %off to %y : i1, !bit
      %start = simulation.ref.load %en : !bit -> i1
      cf.cond_br %start, ^pulse, ^join
    ^pulse:
      %sum = arith.addi %value, %three : i8
      %on = arith.trunci %sum : i8 to i1
      simulation.ref.store %on to %y : i1, !bit
      cf.br ^join
    ^join:
      %feedback = simulation.ref.load %x : !ref -> i8
      simulation.ref.store %feedback to %out : i8, !ref
      simulation.suspend.any %x, %en, %base edges [0, 0, 0] to ^body : !ref, !bit, !ref
    }
  }
}
