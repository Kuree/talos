// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-simplify-bodies{vpi=off}))' | FileCheck %s

// IEEE 1800-2023 4.3, 16.5.1: the only reader of copy 3 writes nothing and is
// erased. Then nothing reads the copy: its update goes too. The copy 4 stays,
// and with it the process and the notice of a new step.
// CHECK-LABEL: simulation.design @partly
// CHECK: simulation.time_step.notify
// CHECK: simulation.spawn @publish
// CHECK-NOT: simulation.spawn @idle
// CHECK: simulation.spawn @reader
// CHECK-LABEL: simulation.func private @publish
// CHECK-NOT: simulation.ref.store %{{.+}} to %arg3
// CHECK: simulation.ref.store %{{.+}} to %arg4
!bit = !simulation.ref<i1>
!ref = !simulation.ref<i8>
module {
  simulation.design @partly {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.storage.decl 4 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "publish"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "idle"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "reader"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %step = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %c3 = simulation.context.storage %ctx[3] : !ref
      %c4 = simulation.context.storage %ctx[4] : !ref
      %zero = arith.constant 0 : i8
      simulation.ref.store %zero to %c3 : i8, !ref
      simulation.time_step.notify %step : !bit
      %p0 = simulation.spawn @publish(%ctx, %step, %a, %c3, %c4) : !simulation.context, !bit, !ref, !ref, !ref -> !simulation.process
      %p1 = simulation.spawn @idle(%ctx, %c3) : !simulation.context, !ref -> !simulation.process
      %p2 = simulation.spawn @reader(%ctx, %c4) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @publish(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %step: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %c3: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %c4: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> attributes {simulation.clocking_edge_sampler} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %step to ^copy : !bit
    ^copy:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i8
      simulation.ref.store %v to %c3 : i8, !ref
      simulation.ref.store %v to %c4 : i8, !ref
      cf.br ^wait
    }
    simulation.func private @idle(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %c to ^wait : !ref
    }
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      %v = simulation.ref.load %c : !ref -> i8
      %fd = arith.constant 1 : i32
      simulation.display %ctx to %fd(%v) newline = true radix = <decimal> flags = [0] : i8
      simulation.suspend.change %c to ^wait : !ref
    }
  }
}

// -----

// Without any reader nothing remains to do when a time step begins.
// CHECK-LABEL: simulation.design @unread
// CHECK-NOT: simulation.time_step.notify
// CHECK-NOT: simulation.spawn
// CHECK-NOT: simulation.func private @publish
!bit = !simulation.ref<i1>
!ref = !simulation.ref<i8>
module {
  simulation.design @unread {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "publish"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %step = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %c = simulation.context.storage %ctx[2] : !ref
      simulation.time_step.notify %step : !bit
      %p0 = simulation.spawn @publish(%ctx, %step, %a, %c) : !simulation.context, !bit, !ref, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @publish(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %step: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> attributes {simulation.clocking_edge_sampler} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %step to ^copy : !bit
    ^copy:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i8
      simulation.ref.store %v to %c : i8, !ref
      cf.br ^wait
    }
  }
}
