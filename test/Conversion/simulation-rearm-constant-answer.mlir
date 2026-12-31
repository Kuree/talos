// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true}))' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-edit-attributes{op=builtin.module set={schedule.native_scheduler = 1 : i32}},simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true}))' | FileCheck %s --check-prefix=GENERIC

// With the runtime scheduler the exchange filter handles repeated pulses.
// Neither responder needs a suspension before returning to its event control.
// GENERIC: simulation.scheduler.cohort
// GENERIC-NOT: simulation.suspend.delay

// One answer is constant. The other uses a register written only by NBA.
// Both values stay the same until Active drains (IEEE 1800-2023 4.4.2, 4.7).
// Only @a gives way before it reads the answers.
// CHECK-LABEL: simulation.func @a(
// CHECK: simulation.suspend.delay
// CHECK-SAME: schedule.active_preemption
// CHECK-LABEL: simulation.func @writer(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.edge posedge
// CHECK-NOT: simulation.suspend.delay
// CHECK: }
// CHECK-LABEL: simulation.func @registered(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.edge_iff posedge
// CHECK: simulation.ref.load
// CHECK-NOT: simulation.suspend.delay
// CHECK: }
!ref = !simulation.ref<i1>
module attributes {schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @constant_answer {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.b"
    simulation.code_unit.decl 3 in 0 always hierarchy "top.writer"
    simulation.code_unit.decl 4 in 0 always hierarchy "top.registered"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      %c = simulation.spawn @writer(%ctx) : !simulation.context -> !simulation.process
      %d = simulation.spawn @registered(%ctx) : !simulation.context -> !simulation.process
      %out = simulation.context.storage %ctx[4] : !ref
      %v = simulation.ref.load %out : !ref -> i1
      %tag = simulation.context.storage %ctx[5] : !ref
      %one = arith.constant true
      simulation.nba.enqueue %one to %tag : (i1, !ref) -> ()
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      %g = simulation.context.storage %ctx[2] : !ref
      %s = simulation.context.storage %ctx[3] : !ref
      %out = simulation.context.storage %ctx[4] : !ref
      %off = arith.constant false
      %on = arith.constant true
      cf.br ^body
    ^body:
      %early = simulation.ref.load %g : !ref -> i1
      simulation.ref.store %off to %x : i1, !ref
      %start = simulation.ref.load %s : !ref -> i1
      cf.cond_br %start, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %x : i1, !ref
      cf.br ^join
    ^join:
      %feedback = simulation.ref.load %y : !ref -> i1
      %result = arith.xori %feedback, %early : i1
      simulation.ref.store %result to %out : i1, !ref
      simulation.suspend.any %s, %g, %y edges [0, 0, 0] to ^body : !ref, !ref, !ref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      %off = arith.constant false
      %on = arith.constant true
      cf.br ^body
    ^body:
      simulation.ref.store %off to %y : i1, !ref
      %v = simulation.ref.load %x : !ref -> i1
      cf.cond_br %v, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %y : i1, !ref
      cf.br ^join
    ^join:
      simulation.suspend.change %x to ^body : !ref
    }
    simulation.func @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %g = simulation.context.storage %ctx[2] : !ref
      %on = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %x to ^body {schedule.repeating_always_wait} : !ref
    ^body:
      simulation.ref.store %on to %g : i1, !ref
      cf.br ^wait
    }
    simulation.func @registered(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %s = simulation.context.storage %ctx[3] : !ref
      %tag = simulation.context.storage %ctx[5] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %x iff %tag to ^body {schedule.repeating_always_wait} : !ref, !ref
    ^body:
      %value = simulation.ref.load %tag : !ref -> i1
      simulation.ref.store %value to %s : i1, !ref
      cf.br ^wait
    }
  }
}
