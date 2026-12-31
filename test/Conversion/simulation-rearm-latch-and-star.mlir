// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false}))' | FileCheck %s

// Two processes of a kind write a default and then the final value and wake
// each other. One of them gets a filter on its wait: it costs less than a
// second activation (IEEE 1800-2023 4.7, 9.2.2.3, 9.4.2.2).
// CHECK-LABEL: simulation.design @filters
// CHECK-NOT: simulation.suspend.delay
// CHECK-LABEL: simulation.func @latch1(
// CHECK: simulation.scheduler.cohort
// CHECK-LABEL: simulation.func @latch2(
// CHECK-NOT: simulation.scheduler.cohort
// CHECK-LABEL: simulation.func @star1(
// CHECK: simulation.scheduler.cohort
// CHECK-LABEL: simulation.func @star2(
// CHECK-NOT: simulation.scheduler.cohort
// CHECK-NOT: simulation.suspend.delay
// CHECK: {{^// -+$}}
!bit = !simulation.ref<i1>
!ref = !simulation.ref<i8>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @filters {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_latch hierarchy "t.latch1"
    simulation.code_unit.decl 2 in 0 always_latch hierarchy "t.latch2"
    simulation.code_unit.decl 3 in 0 always hierarchy "t.star1"
    simulation.code_unit.decl 4 in 0 always hierarchy "t.star2"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %0 = simulation.spawn @latch1(%ctx) : !simulation.context -> !simulation.process
      %1 = simulation.spawn @latch2(%ctx) : !simulation.context -> !simulation.process
      %2 = simulation.spawn @star1(%ctx) : !simulation.context -> !simulation.process
      %3 = simulation.spawn @star2(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @latch1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 6 : i32, code_unit_id = 1 : i64}> {
      %in = simulation.context.storage %ctx[0] : !ref
      %out = simulation.context.storage %ctx[1] : !ref
      %go = simulation.context.storage %ctx[4] : !bit
      %off = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %off to %out : i8, !ref
      %g = simulation.ref.load %go : !bit -> i1
      cf.cond_br %g, ^set, ^done
    ^set:
      %v = simulation.ref.load %in : !ref -> i8
      simulation.ref.store %v to %out : i8, !ref
      cf.br ^done
    ^done:
      simulation.suspend.any %in, %go edges [0, 0] to ^body : !ref, !bit
    }
    simulation.func @latch2(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 6 : i32, code_unit_id = 2 : i64}> {
      %in = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[0] : !ref
      %go = simulation.context.storage %ctx[5] : !bit
      %off = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %off to %out : i8, !ref
      %g = simulation.ref.load %go : !bit -> i1
      cf.cond_br %g, ^set, ^done
    ^set:
      %v = simulation.ref.load %in : !ref -> i8
      simulation.ref.store %v to %out : i8, !ref
      cf.br ^done
    ^done:
      simulation.suspend.any %in, %go edges [0, 0] to ^body : !ref, !bit
    }
    simulation.func @star1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %in = simulation.context.storage %ctx[2] : !ref
      %out = simulation.context.storage %ctx[3] : !ref
      %go = simulation.context.storage %ctx[4] : !bit
      %off = arith.constant 0 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %go edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !ref, !bit
    ^body:
      simulation.ref.store %off to %out : i8, !ref
      %g = simulation.ref.load %go : !bit -> i1
      cf.cond_br %g, ^set, ^done
    ^set:
      %v = simulation.ref.load %in : !ref -> i8
      simulation.ref.store %v to %out : i8, !ref
      cf.br ^done
    ^done:
      cf.br ^wait
    }
    simulation.func @star2(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %in = simulation.context.storage %ctx[3] : !ref
      %out = simulation.context.storage %ctx[2] : !ref
      %go = simulation.context.storage %ctx[5] : !bit
      %off = arith.constant 0 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %go edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !ref, !bit
    ^body:
      simulation.ref.store %off to %out : i8, !ref
      %g = simulation.ref.load %go : !bit -> i1
      cf.cond_br %g, ^set, ^done
    ^set:
      %v = simulation.ref.load %in : !ref -> i8
      simulation.ref.store %v to %out : i8, !ref
      cf.br ^done
    ^done:
      cf.br ^wait
    }
  }
}

// -----

// Only one of the two can write its second value, so they need nothing.
// CHECK-LABEL: simulation.design @exclusive
// CHECK-NOT: simulation.scheduler.cohort
// CHECK-NOT: simulation.suspend.delay
!bit = !simulation.ref<i1>
!ref = !simulation.ref<i8>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @exclusive {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %0 = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %1 = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %in = simulation.context.storage %ctx[0] : !ref
      %out = simulation.context.storage %ctx[1] : !ref
      %go = simulation.context.storage %ctx[2] : !bit
      %off = arith.constant 0 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %go edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !ref, !bit
    ^body:
      simulation.ref.store %off to %out : i8, !ref
      %g = simulation.ref.load %go : !bit -> i1
      cf.cond_br %g, ^set, ^done
    ^set:
      %on = arith.constant 1 : i8
      simulation.ref.store %on to %out : i8, !ref
      cf.br ^done
    ^done:
      cf.br ^wait
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %in = simulation.context.storage %ctx[1] : !ref
      %out = simulation.context.storage %ctx[0] : !ref
      %go = simulation.context.storage %ctx[2] : !bit
      %off = arith.constant 0 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %go edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !ref, !bit
    ^body:
      simulation.ref.store %off to %out : i8, !ref
      %g = simulation.ref.load %go : !bit -> i1
      %true = arith.constant true
      %n = arith.xori %g, %true : i1
      cf.cond_br %n, ^set, ^done
    ^set:
      %on = arith.constant 1 : i8
      simulation.ref.store %on to %out : i8, !ref
      cf.br ^done
    ^done:
      cf.br ^wait
    }
  }
}

// -----

// @a and @b wait for arrays that do not fit on the stack, so neither can wait
// late and the group of four gets no plan. @c and @d still get their own.
// CHECK-LABEL: simulation.design @rest
// CHECK-LABEL: simulation.func @a(
// CHECK-NOT: simulation.suspend.delay
// CHECK-LABEL: simulation.func @c(
// CHECK: simulation.suspend.delay
!arr = !simulation.unpacked_array<0 : 2048 x f64>
!aref = !simulation.ref<!arr>
!ref = !simulation.ref<f64>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @rest {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !arr design
    simulation.storage.decl 1 in 0 : !arr design
    simulation.storage.decl 2 in 0 : f64 design
    simulation.storage.decl 3 in 0 : f64 design
    simulation.code_unit.decl 1 in 0 always hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.b"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "t.c"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "t.d"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %0 = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %1 = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      %2 = simulation.spawn @c(%ctx) : !simulation.context -> !simulation.process
      %3 = simulation.spawn @d(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %in = simulation.context.storage %ctx[1] : !aref
      %out = simulation.context.storage %ctx[0] : !aref
      %cross = simulation.context.storage %ctx[2] : !ref
      %off = arith.constant 0.0 : f64
      %to = simulation.ref.subelement %out[[0]] : !aref -> !ref
      %from = simulation.ref.subelement %in[[0]] : !aref -> !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %cross edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !aref, !ref
    ^body:
      simulation.ref.store %off to %to : f64, !ref
      %v = simulation.ref.load %from : !ref -> f64
      simulation.ref.store %v to %to : f64, !ref
      cf.br ^wait
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %in = simulation.context.storage %ctx[0] : !aref
      %out = simulation.context.storage %ctx[1] : !aref
      %cross = simulation.context.storage %ctx[3] : !ref
      %off = arith.constant 0.0 : f64
      %to = simulation.ref.subelement %out[[0]] : !aref -> !ref
      %from = simulation.ref.subelement %in[[0]] : !aref -> !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.any %in, %cross edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !aref, !ref
    ^body:
      simulation.ref.store %off to %to : f64, !ref
      %v = simulation.ref.load %from : !ref -> f64
      simulation.ref.store %v to %to : f64, !ref
      cf.br ^wait
    }
    simulation.func @c(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %in = simulation.context.storage %ctx[3] : !ref
      %out = simulation.context.storage %ctx[2] : !ref
      %array = simulation.context.storage %ctx[0] : !aref
      %cross = simulation.ref.subelement %array[[0]] : !aref -> !ref
      %off = arith.constant 0.0 : f64
      cf.br ^body
    ^body:
      simulation.ref.store %off to %out : f64, !ref
      %v = simulation.ref.load %in : !ref -> f64
      simulation.ref.store %v to %out : f64, !ref
      simulation.suspend.any %in, %cross edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func @d(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %in = simulation.context.storage %ctx[2] : !ref
      %out = simulation.context.storage %ctx[3] : !ref
      %array = simulation.context.storage %ctx[1] : !aref
      %cross = simulation.ref.subelement %array[[0]] : !aref -> !ref
      %off = arith.constant 0.0 : f64
      cf.br ^body
    ^body:
      simulation.ref.store %off to %out : f64, !ref
      %v = simulation.ref.load %in : !ref -> f64
      simulation.ref.store %v to %out : f64, !ref
      simulation.suspend.any %in, %cross edges [0, 0] to ^body : !ref, !ref
    }
  }
}
