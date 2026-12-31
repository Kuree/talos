// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-coalesce-continuous-drivers{vpi=off}))' -o %t 2> %t.log
// RUN: FileCheck %s < %t && FileCheck %s --check-prefix=COUNT < %t.log

!bit = !simulation.ref<i1>
!pair = !simulation.packed_array<1 : 0 x i1>
!ref = !simulation.ref<!pair>

// `assign x[0] = w; assign x[1] = w;` with `disable iff (x[0] != x[1])`: one of
// the two assignments updates x first, and then the condition is true (IEEE
// 1800-2023 16.12: "at anytime" during the attempt). The two stay separate.
// CHECK-LABEL: simulation.design @reads_both
// CHECK: simulation.spawn @bit0(
// CHECK: simulation.spawn @bit1(
// COUNT: talos coalesce-drivers: candidates=2 merged=0 runs=0
module attributes {native.debug_timing} {
 simulation.design @reads_both {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i1 design
  simulation.storage.decl 1 in 0 : !pair design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "bit0"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "bit1"
  simulation.code_unit.decl 4 in 0 fork hierarchy "cancel"
  simulation.code_unit.decl 5 in 0 observer hierarchy "condition"
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %w = simulation.context.storage %ctx[0] : !bit
    %x = simulation.context.storage %ctx[1] : !ref
    %p0 = simulation.spawn @bit0(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p1 = simulation.spawn @bit1(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p2 = simulation.spawn @cancel(%ctx, %x) : !simulation.context, !ref -> !simulation.process
    simulation.return
  }
  simulation.func private @bit0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[1]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @bit1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[0]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @cancel(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}> attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
    %false = arith.constant false
    cf.br ^wait
  ^wait:
    %o = simulation.observer.bind @condition values(%x, %x : !ref, !ref) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %o, %false conditions 0 edges [1] indices [-1] to ^wait {schedule.concurrent_cancel_level_true} : !simulation.observer<i1>, i1
  }
  simulation.func private @condition(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64, home_region = 2 : i32}> attributes {schedule.concurrent_cancel_observer, schedule.detached_controls, schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.observer_result = 2 : i32} {
    %v0 = simulation.ref.subelement %x[[1]] : !ref -> !bit
    %b0 = simulation.ref.load %v0 : !bit -> i1
    %v1 = simulation.ref.subelement %x[[0]] : !ref -> !bit
    %b1 = simulation.ref.load %v1 : !bit -> i1
    %r = arith.xori %b0, %b1 : i1
    simulation.return %r : i1
  }
 }
}

// -----

!bit = !simulation.ref<i1>
!pair = !simulation.packed_array<1 : 0 x i1>
!ref = !simulation.ref<!pair>

// A condition that reads the bit of one assignment only cannot see whether the
// other one has run.
// CHECK-LABEL: simulation.design @reads_one
// CHECK: simulation.spawn @bit0.coalesced(
// CHECK-NOT: simulation.spawn @bit1(
// COUNT: talos coalesce-drivers: candidates=2 merged=2 runs=1
module attributes {native.debug_timing} {
 simulation.design @reads_one {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i1 design
  simulation.storage.decl 1 in 0 : !pair design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "bit0"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "bit1"
  simulation.code_unit.decl 4 in 0 fork hierarchy "cancel"
  simulation.code_unit.decl 5 in 0 observer hierarchy "condition"
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %w = simulation.context.storage %ctx[0] : !bit
    %x = simulation.context.storage %ctx[1] : !ref
    %p0 = simulation.spawn @bit0(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p1 = simulation.spawn @bit1(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p2 = simulation.spawn @cancel(%ctx, %x) : !simulation.context, !ref -> !simulation.process
    simulation.return
  }
  simulation.func private @bit0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[1]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @bit1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[0]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @cancel(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}> attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
    %false = arith.constant false
    cf.br ^wait
  ^wait:
    %o = simulation.observer.bind @condition values(%x, %x : !ref, !ref) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %o, %false conditions 0 edges [1] indices [-1] to ^wait {schedule.concurrent_cancel_level_true} : !simulation.observer<i1>, i1
  }
  simulation.func private @condition(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64, home_region = 2 : i32}> attributes {schedule.concurrent_cancel_observer, schedule.detached_controls, schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.observer_result = 2 : i32} {
    // A private value argument exposes only the bit read from the copy.
    %all = simulation.ref.load %x : !ref -> !pair
    %copy = simulation.ref.alloc %all : !pair -> !ref
    %v0 = simulation.ref.subelement %copy[[1]] : !ref -> !bit
    %b0 = simulation.ref.load %v0 : !bit -> i1
    %true = arith.constant true
    %r = arith.xori %b0, %true : i1
    simulation.return %r : i1
  }
 }
}

// -----

!bit = !simulation.ref<i1>
!pair = !simulation.packed_array<1 : 0 x i1>
!ref = !simulation.ref<!pair>

// The same through a load of the whole variable (11.5.1): only the bits that
// the condition uses count.
// CHECK-LABEL: simulation.design @reads_part
// CHECK: simulation.spawn @bit0.coalesced(
// CHECK-NOT: simulation.spawn @bit1(
// COUNT: talos coalesce-drivers: candidates=2 merged=2 runs=1
module attributes {native.debug_timing} {
 simulation.design @reads_part {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i1 design
  simulation.storage.decl 1 in 0 : !pair design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "bit0"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "bit1"
  simulation.code_unit.decl 4 in 0 fork hierarchy "cancel"
  simulation.code_unit.decl 5 in 0 observer hierarchy "condition"
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %w = simulation.context.storage %ctx[0] : !bit
    %x = simulation.context.storage %ctx[1] : !ref
    %p0 = simulation.spawn @bit0(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p1 = simulation.spawn @bit1(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p2 = simulation.spawn @cancel(%ctx, %x) : !simulation.context, !ref -> !simulation.process
    simulation.return
  }
  simulation.func private @bit0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[1]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @bit1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[0]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @cancel(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}> attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
    %false = arith.constant false
    cf.br ^wait
  ^wait:
    %o = simulation.observer.bind @condition values(%x, %x : !ref, !ref) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %o, %false conditions 0 edges [1] indices [-1] to ^wait {schedule.concurrent_cancel_level_true} : !simulation.observer<i1>, i1
  }
  simulation.func private @condition(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64, home_region = 2 : i32}> attributes {schedule.concurrent_cancel_observer, schedule.detached_controls, schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.observer_result = 2 : i32} {
    %all = simulation.ref.load %x : !ref -> !pair
    %flat = simulation.packed.flatten %all : (!pair) -> i2
    %one = arith.constant 1 : i2
    %high = arith.shrsi %flat, %one : i2
    %r = arith.trunci %high : i2 to i1
    simulation.return %r : i1
  }
 }
}

// -----

!bit = !simulation.ref<i1>
!pair = !simulation.packed_array<1 : 0 x i1>
!ref = !simulation.ref<!pair>

// A nonzero test is an OR. Every 1 already occurs at an endpoint, so a
// mixture cannot cancel an attempt that survives both endpoints (16.12).
// CHECK-LABEL: simulation.design @reads_whole
// CHECK: simulation.spawn @bit0.coalesced(
// CHECK-NOT: simulation.spawn @bit1(
// COUNT: talos coalesce-drivers: candidates=2 merged=2 runs=1
module attributes {native.debug_timing} {
 simulation.design @reads_whole {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i1 design
  simulation.storage.decl 1 in 0 : !pair design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "bit0"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "bit1"
  simulation.code_unit.decl 4 in 0 fork hierarchy "cancel"
  simulation.code_unit.decl 5 in 0 observer hierarchy "condition"
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %w = simulation.context.storage %ctx[0] : !bit
    %x = simulation.context.storage %ctx[1] : !ref
    %p0 = simulation.spawn @bit0(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p1 = simulation.spawn @bit1(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p2 = simulation.spawn @cancel(%ctx, %x) : !simulation.context, !ref -> !simulation.process
    simulation.return
  }
  simulation.func private @bit0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[1]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @bit1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[0]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @cancel(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}> attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
    %false = arith.constant false
    cf.br ^wait
  ^wait:
    %o = simulation.observer.bind @condition values(%x, %x : !ref, !ref) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %o, %false conditions 0 edges [1] indices [-1] to ^wait {schedule.concurrent_cancel_level_true} : !simulation.observer<i1>, i1
  }
  simulation.func private @condition(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64, home_region = 2 : i32}> attributes {schedule.concurrent_cancel_observer, schedule.detached_controls, schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.observer_result = 2 : i32} {
    %all = simulation.ref.load %x : !ref -> !pair
    %flat = simulation.packed.flatten %all : (!pair) -> i2
    %zero = arith.constant 0 : i2
    %r = arith.cmpi ne, %flat, %zero : i2
    simulation.return %r : i1
  }
 }
}

// -----

!bit = !simulation.ref<i1>
!pair = !simulation.packed_array<1 : 0 x i1>
!ref = !simulation.ref<!pair>

// One bit with a variable index belongs to one of the assignments.
// CHECK-LABEL: simulation.design @reads_indexed
// CHECK: simulation.spawn @bit0.coalesced(
// CHECK-NOT: simulation.spawn @bit1(
// COUNT: talos coalesce-drivers: candidates=2 merged=2 runs=1
module attributes {native.debug_timing} {
 simulation.design @reads_indexed {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i1 design
  simulation.storage.decl 1 in 0 : !pair design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "bit0"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "bit1"
  simulation.code_unit.decl 4 in 0 fork hierarchy "cancel"
  simulation.code_unit.decl 5 in 0 observer hierarchy "condition"
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %w = simulation.context.storage %ctx[0] : !bit
    %x = simulation.context.storage %ctx[1] : !ref
    %p0 = simulation.spawn @bit0(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p1 = simulation.spawn @bit1(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p2 = simulation.spawn @cancel(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    simulation.return
  }
  simulation.func private @bit0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[1]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @bit1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[0]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @cancel(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}> attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
    %false = arith.constant false
    cf.br ^wait
  ^wait:
    %o = simulation.observer.bind @condition values(%w, %x, %w, %x : !bit, !ref, !bit, !ref) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %o, %false conditions 0 edges [1] indices [-1] to ^wait {schedule.concurrent_cancel_level_true} : !simulation.observer<i1>, i1
  }
  simulation.func private @condition(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64, home_region = 2 : i32}> attributes {schedule.concurrent_cancel_observer, schedule.detached_controls, schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.observer_result = 2 : i32} {
    %i = simulation.ref.load %w : !bit -> i1
    // One dynamic part select in an inlined function (11.5.1, 13.5.1).
    %all = simulation.ref.load %x : !ref -> !pair
    %flat = simulation.packed.flatten %all : (!pair) -> i2
    %index = arith.extui %i : i1 to i3
    %r = simulation.bits.dyn_extract %flat from %index : (i2, i3) -> i1
    %quit = simulation.termination.requested %ctx
    cf.cond_br %quit, ^stop, ^done
  ^stop:
    %false = arith.constant false
    simulation.return %false : i1
  ^done:
    simulation.return %r : i1
  }
 }
}

// -----

!bit = !simulation.ref<i1>
!pair = !simulation.packed_array<1 : 0 x i1>
!ref = !simulation.ref<!pair>

// Two such bits can belong to different assignments.
// CHECK-LABEL: simulation.design @reads_indexed_twice
// CHECK: simulation.spawn @bit0(
// CHECK: simulation.spawn @bit1(
// COUNT: talos coalesce-drivers: candidates=2 merged=0 runs=0
module attributes {native.debug_timing} {
 simulation.design @reads_indexed_twice {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i1 design
  simulation.storage.decl 1 in 0 : !pair design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "bit0"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "bit1"
  simulation.code_unit.decl 4 in 0 fork hierarchy "cancel"
  simulation.code_unit.decl 5 in 0 observer hierarchy "condition"
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %w = simulation.context.storage %ctx[0] : !bit
    %x = simulation.context.storage %ctx[1] : !ref
    %p0 = simulation.spawn @bit0(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p1 = simulation.spawn @bit1(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p2 = simulation.spawn @cancel(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    simulation.return
  }
  simulation.func private @bit0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[1]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @bit1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[0]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @cancel(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}> attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
    %false = arith.constant false
    cf.br ^wait
  ^wait:
    %o = simulation.observer.bind @condition values(%w, %x, %w, %x : !bit, !ref, !bit, !ref) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %o, %false conditions 0 edges [1] indices [-1] to ^wait {schedule.concurrent_cancel_level_true} : !simulation.observer<i1>, i1
  }
  simulation.func private @condition(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64, home_region = 2 : i32}> attributes {schedule.concurrent_cancel_observer, schedule.detached_controls, schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.observer_result = 2 : i32} {
    %i = simulation.ref.load %w : !bit -> i1
    // A second use of the very same load defeats the one-bit proof.
    %all = simulation.ref.load %x : !ref -> !pair
    %flat = simulation.packed.flatten %all : (!pair) -> i2
    %index = arith.extui %i : i1 to i3
    %b0 = simulation.bits.dyn_extract %flat from %index : (i2, i3) -> i1
    %b1 = arith.trunci %flat : i2 to i1
    %r = arith.xori %b0, %b1 : i1
    simulation.return %r : i1
  }
 }
}

// -----

!bit = !simulation.ref<i1>
!pair = !simulation.packed_array<1 : 0 x i1>
!ref = !simulation.ref<!pair>

// A sampled value does not change within the time step (16.5.1).
// CHECK-LABEL: simulation.design @reads_sampled
// CHECK: simulation.spawn @bit0.coalesced(
// CHECK-NOT: simulation.spawn @bit1(
// COUNT: talos coalesce-drivers: candidates=2 merged=2 runs=1
module attributes {native.debug_timing} {
 simulation.design @reads_sampled {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i1 design
  simulation.storage.decl 1 in 0 : !pair design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "bit0"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "bit1"
  simulation.code_unit.decl 4 in 0 fork hierarchy "cancel"
  simulation.code_unit.decl 5 in 0 observer hierarchy "condition"
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %w = simulation.context.storage %ctx[0] : !bit
    %x = simulation.context.storage %ctx[1] : !ref
    %p0 = simulation.spawn @bit0(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p1 = simulation.spawn @bit1(%ctx, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
    %p2 = simulation.spawn @cancel(%ctx, %x) : !simulation.context, !ref -> !simulation.process
    simulation.return
  }
  simulation.func private @bit0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[1]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @bit1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %w : !bit -> i1
    %t = simulation.ref.subelement %x[[0]] : !ref -> !bit
    simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
    simulation.suspend.change %w to ^body : !bit
  }
  simulation.func private @cancel(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}> attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
    %false = arith.constant false
    cf.br ^wait
  ^wait:
    %o = simulation.observer.bind @condition values(%x, %x : !ref, !ref) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %o, %false conditions 0 edges [1] indices [-1] to ^wait {schedule.concurrent_cancel_level_true} : !simulation.observer<i1>, i1
  }
  simulation.func private @condition(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64, home_region = 2 : i32}> attributes {schedule.concurrent_cancel_observer, schedule.detached_controls, schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.observer_result = 2 : i32} {
    %all = simulation.assert.sampled_read %ctx from %x : (!simulation.context, !ref) -> !pair
    %flat = simulation.packed.flatten %all : (!pair) -> i2
    %zero = arith.constant 0 : i2
    %r = arith.cmpi ne, %flat, %zero : i2
    simulation.return %r : i1
  }
 }
}
