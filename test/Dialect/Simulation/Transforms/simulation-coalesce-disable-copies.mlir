// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-coalesce-continuous-drivers{vpi=off}))' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-coalesce-continuous-drivers{vpi=full}))' | FileCheck %s --check-prefix=FULL

// Both assignments copy ~q[1], even though q contains unequal bits.
// Neither an AND nor its short-circuit form can pulse (11.4.9, 16.12).
// CHECK: simulation.spawn @lo.coalesced(
// CHECK-NOT: simulation.spawn @hi(
// FULL: simulation.spawn @lo(
// FULL: simulation.spawn @hi(
!ctx = !simulation.context
!src = !simulation.ref<i4>
!pair = !simulation.ref<i2>
!bit = !simulation.ref<i1>
simulation.design @copies {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i4 design
  simulation.storage.decl 1 in 0 : i2 design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "lo"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "hi"
  simulation.code_unit.decl 4 in 0 fork hierarchy "cancel"
  simulation.code_unit.decl 5 in 0 observer hierarchy "both"
  simulation.code_unit.decl 6 in 0 observer hierarchy "mask"
  simulation.func @root(%c: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %q = simulation.context.storage %c[0] : !src
    %x = simulation.context.storage %c[1] : !pair
    %two = arith.constant 2 : i4
    simulation.ref.store %two to %q : i4, !src
    %a = simulation.spawn @lo(%c, %q, %x) : !ctx, !src, !pair -> !simulation.process
    %b = simulation.spawn @hi(%c, %q, %x) : !ctx, !src, !pair -> !simulation.process
    %d = simulation.spawn @cancel(%c, %x) : !ctx, !pair -> !simulation.process
    simulation.return
  }
  simulation.func private @lo(%c: !ctx {simulation.capture_kind = 0 : i32}, %q: !src {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !pair {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
    cf.br ^body
  ^body:
    %r = simulation.ref.extract %q from 1 : !src -> !bit
    %v = simulation.ref.load %r : !bit -> i1
    %one = arith.constant true
    %n = arith.xori %v, %one : i1
    %t = simulation.ref.extract %x from 0 : !pair -> !bit
    simulation.ref.store %n to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %q to ^body : !src
  }
  simulation.func private @hi(%c: !ctx {simulation.capture_kind = 0 : i32}, %q: !src {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !pair {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %q : !src -> i4
    %amt = arith.constant 1 : i4
    %s = arith.shrui %v, %amt : i4
    %b = arith.trunci %s : i4 to i1
    %one = arith.constant true
    %n = arith.xori %b, %one : i1
    %t = simulation.ref.extract %x from 1 : !pair -> !bit
    simulation.ref.store %n to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %q to ^body : !src
  }
  simulation.func private @cancel(%c: !ctx {simulation.capture_kind = 0 : i32}, %x: !pair {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}> attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
    %f = arith.constant false
    cf.br ^first
  ^first:
    %a = simulation.observer.bind @both values(%x, %x : !pair, !pair) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %a, %f conditions 0 edges [1] indices [-1] to ^second {schedule.concurrent_cancel_level_true} : !simulation.observer<i1>, i1
  ^second:
    %b = simulation.observer.bind @mask values(%x, %x : !pair, !pair) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %b, %f conditions 0 edges [1] indices [-1] to ^first {schedule.concurrent_cancel_level_true} : !simulation.observer<i1>, i1
  }
  simulation.func private @both(%c: !ctx {simulation.capture_kind = 0 : i32}, %x: !pair {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64, home_region = 2 : i32}> attributes {schedule.concurrent_cancel_observer, schedule.detached_controls, schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.observer_result = 2 : i32} {
    %v = simulation.ref.load %x : !pair -> i2
    %ones = arith.constant -1 : i2
    %r = arith.cmpi eq, %v, %ones : i2
    simulation.return %r : i1
  }
  simulation.func private @mask(%c: !ctx {simulation.capture_kind = 0 : i32}, %x: !pair {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 6 : i64, home_region = 2 : i32}> attributes {schedule.concurrent_cancel_observer, schedule.detached_controls, schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.observer_result = 2 : i32} {
    %a = simulation.ref.extract %x from 0 : !pair -> !bit
    %v = simulation.ref.load %a : !bit -> i1
    %f = arith.constant false
    cf.cond_br %v, ^right, ^exit(%f : i1)
  ^right:
    %b = simulation.ref.extract %x from 1 : !pair -> !bit
    %w = simulation.ref.load %b : !bit -> i1
    cf.br ^exit(%w : i1)
  ^exit(%r: i1):
    simulation.return %r : i1
  }
}
