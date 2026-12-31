// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-coalesce-continuous-drivers{vpi=off}))' -o %t 2> %t.log
// RUN: FileCheck %s < %t && FileCheck %s --check-prefix=COUNT < %t.log

!bit = !simulation.ref<i1>
!pair = !simulation.packed_array<1 : 0 x i1>
!ref = !simulation.ref<!pair>

// `assign x[0] = w; assign x[1] = w;` with `disable iff (x[0] != x[1])`: one
// assignment updates x first, making the condition true (IEEE 1800-2023 16.12:
// "at anytime" during the attempt). The two stay separate.
// CHECK-LABEL: simulation.design @reads_both
// CHECK: simulation.spawn @bit0(
// CHECK: simulation.spawn @bit1(
// COUNT: talos coalesce-drivers: candidates=2 merged=0 runs=0
module attributes {native.debug_timing} {
  simulation.design @reads_both {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !pair design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "u"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "u"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "u"
    simulation.code_unit.decl 4 in 0 fork hierarchy "u"
    simulation.code_unit.decl 5 in 0 observer hierarchy "u"
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %w = simulation.context.storage %c[0] : !bit
      %x = simulation.context.storage %c[1] : !ref
      %0 = simulation.spawn @bit0(%c, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
      %1 = simulation.spawn @bit1(%c, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
      %2 = simulation.spawn @cancel(%c, %x) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @bit0(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^b
    ^b:
      %v = simulation.ref.load %w : !bit -> i1
      %t = simulation.ref.subelement %x[[1]] : !ref -> !bit
      simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
      simulation.suspend.change %w to ^b : !bit
    }
    simulation.func private @bit1(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^b
    ^b:
      %v = simulation.ref.load %w : !bit -> i1
      %t = simulation.ref.subelement %x[[0]] : !ref -> !bit
      simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
      simulation.suspend.change %w to ^b : !bit
    }
    simulation.func private @cancel(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64, internal}> attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
      %f = arith.constant false
      cf.br ^w
    ^w:
      %o = simulation.observer.bind @cond values(%x, %x : !ref, !ref) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %o, %f conditions 0 edges [1] indices [-1] to ^w {} : !simulation.observer<i1>, i1
    }
    simulation.func private @cond(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64}> {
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

// Two uses of the same load defeat the one-bit dynamic-index proof.
// CHECK-LABEL: simulation.design @reads_indexed_twice
// CHECK: simulation.spawn @bit0(
// CHECK: simulation.spawn @bit1(
// COUNT: talos coalesce-drivers: candidates=2 merged=0 runs=0
module attributes {native.debug_timing} {
  simulation.design @reads_indexed_twice {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !pair design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "u"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "u"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "u"
    simulation.code_unit.decl 4 in 0 fork hierarchy "u"
    simulation.code_unit.decl 5 in 0 observer hierarchy "u"
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %w = simulation.context.storage %c[0] : !bit
      %x = simulation.context.storage %c[1] : !ref
      %0 = simulation.spawn @bit0(%c, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
      %1 = simulation.spawn @bit1(%c, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
      %2 = simulation.spawn @cancel(%c, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @bit0(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^b
    ^b:
      %v = simulation.ref.load %w : !bit -> i1
      %t = simulation.ref.subelement %x[[1]] : !ref -> !bit
      simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
      simulation.suspend.change %w to ^b : !bit
    }
    simulation.func private @bit1(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^b
    ^b:
      %v = simulation.ref.load %w : !bit -> i1
      %t = simulation.ref.subelement %x[[0]] : !ref -> !bit
      simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
      simulation.suspend.change %w to ^b : !bit
    }
    simulation.func private @cancel(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64, internal}> attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
      %f = arith.constant false
      cf.br ^w
    ^w:
      %o = simulation.observer.bind @cond values(%w, %x, %w, %x : !bit, !ref, !bit, !ref) captures 2 : !simulation.observer<i1>
      simulation.suspend.observe %o, %f conditions 0 edges [1] indices [-1] to ^w {} : !simulation.observer<i1>, i1
    }
    simulation.func private @cond(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64}> {
      %i = simulation.ref.load %w : !bit -> i1
      %all = simulation.ref.load %x : !ref -> !pair
      %flat = simulation.packed.flatten %all : (!pair) -> i2
      %idx = arith.extui %i : i1 to i3
      %b0 = simulation.bits.dyn_extract %flat from %idx : (i2, i3) -> i1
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

// Safe disable conditions allow coalescing: (1) private copy reading one bit,
// (2) whole load using one bit (11.5.1), (3) nonzero OR under level-true cancel
// (16.12), (4) single dynamic bit extract with termination check (11.5.1,
// 13.5.1), and (5) sampled value from the Preponed region (16.5.1).
// CHECK-LABEL: simulation.design @reads_ok
// CHECK: simulation.spawn @bit0.coalesced(
// CHECK-NOT: simulation.spawn @bit1(
// COUNT: talos coalesce-drivers: candidates=2 merged=2 runs=1
module attributes {native.debug_timing} {
  simulation.design @reads_ok {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !pair design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "u"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "u"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "u"
    simulation.code_unit.decl 4 in 0 fork hierarchy "u"
    simulation.code_unit.decl 5 in 0 observer hierarchy "u"
    simulation.code_unit.decl 6 in 0 observer hierarchy "u"
    simulation.code_unit.decl 7 in 0 observer hierarchy "u"
    simulation.code_unit.decl 8 in 0 observer hierarchy "u"
    simulation.code_unit.decl 9 in 0 observer hierarchy "u"
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %w = simulation.context.storage %c[0] : !bit
      %x = simulation.context.storage %c[1] : !ref
      %0 = simulation.spawn @bit0(%c, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
      %1 = simulation.spawn @bit1(%c, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
      %2 = simulation.spawn @cancel(%c, %w, %x) : !simulation.context, !bit, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @bit0(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^b
    ^b:
      %v = simulation.ref.load %w : !bit -> i1
      %t = simulation.ref.subelement %x[[1]] : !ref -> !bit
      simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
      simulation.suspend.change %w to ^b : !bit
    }
    simulation.func private @bit1(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^b
    ^b:
      %v = simulation.ref.load %w : !bit -> i1
      %t = simulation.ref.subelement %x[[0]] : !ref -> !bit
      simulation.ref.store %v to %t {simulation.continuous_store} : i1, !bit
      simulation.suspend.change %w to ^b : !bit
    }
    simulation.func private @cancel(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64, internal}> attributes {schedule.concurrent_cancel, schedule.detached_controls, schedule.priority_signal_resume} {
      %f = arith.constant false
      cf.br ^w0
    ^w0:
      %o0 = simulation.observer.bind @cond_one values(%x, %x : !ref, !ref) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %o0, %f conditions 0 edges [1] indices [-1] to ^w1 {} : !simulation.observer<i1>, i1
    ^w1:
      %o1 = simulation.observer.bind @cond_part values(%x, %x : !ref, !ref) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %o1, %f conditions 0 edges [1] indices [-1] to ^w2 {} : !simulation.observer<i1>, i1
    ^w2:
      %o2 = simulation.observer.bind @cond_whole values(%x, %x : !ref, !ref) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %o2, %f conditions 0 edges [1] indices [-1] to ^w3 {schedule.concurrent_cancel_level_true} : !simulation.observer<i1>, i1
    ^w3:
      %o3 = simulation.observer.bind @cond_indexed values(%w, %x, %w, %x : !bit, !ref, !bit, !ref) captures 2 : !simulation.observer<i1>
      simulation.suspend.observe %o3, %f conditions 0 edges [1] indices [-1] to ^w4 {} : !simulation.observer<i1>, i1
    ^w4:
      %o4 = simulation.observer.bind @cond_sampled values(%x, %x : !ref, !ref) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %o4, %f conditions 0 edges [1] indices [-1] to ^w0 {} : !simulation.observer<i1>, i1
    }
    simulation.func private @cond_one(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64}> {
      %all = simulation.ref.load %x : !ref -> !pair
      %copy = simulation.ref.alloc %all : !pair -> !ref
      %v0 = simulation.ref.subelement %copy[[1]] : !ref -> !bit
      %b0 = simulation.ref.load %v0 : !bit -> i1
      %t = arith.constant true
      %r = arith.xori %b0, %t : i1
      simulation.return %r : i1
    }
    simulation.func private @cond_part(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 6 : i64}> {
      %all = simulation.ref.load %x : !ref -> !pair
      %flat = simulation.packed.flatten %all : (!pair) -> i2
      %one = arith.constant 1 : i2
      %hi = arith.shrsi %flat, %one : i2
      %r = arith.trunci %hi : i2 to i1
      simulation.return %r : i1
    }
    simulation.func private @cond_whole(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 7 : i64}> {
      %all = simulation.ref.load %x : !ref -> !pair
      %flat = simulation.packed.flatten %all : (!pair) -> i2
      %z = arith.constant 0 : i2
      %r = arith.cmpi ne, %flat, %z : i2
      simulation.return %r : i1
    }
    simulation.func private @cond_indexed(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %w: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 8 : i64}> {
      %i = simulation.ref.load %w : !bit -> i1
      %all = simulation.ref.load %x : !ref -> !pair
      %flat = simulation.packed.flatten %all : (!pair) -> i2
      %idx = arith.extui %i : i1 to i3
      %r = simulation.bits.dyn_extract %flat from %idx : (i2, i3) -> i1
      %q = simulation.termination.requested %c
      cf.cond_br %q, ^stop, ^done
    ^stop:
      %f = arith.constant false
      simulation.return %f : i1
    ^done:
      simulation.return %r : i1
    }
    simulation.func private @cond_sampled(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %x: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 9 : i64}> {
      %all = simulation.assert.sampled_read %c from %x : (!simulation.context, !ref) -> !pair
      %flat = simulation.packed.flatten %all : (!pair) -> i2
      %z = arith.constant 0 : i2
      %r = arith.cmpi ne, %flat, %z : i2
      simulation.return %r : i1
    }
  }
}
