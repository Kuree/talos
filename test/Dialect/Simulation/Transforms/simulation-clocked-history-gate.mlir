// RUN: talos-opt %s --split-input-file --talos-sim-extract-periodic-clocks | FileCheck %s

// A gated history becomes a register of the clock loop: the wait keeps only
// the edge, and the block behind it reads the gate (IEEE 1800-2023 16.9.3).

// The block of the wait binds the gate.
// CHECK-LABEL: simulation.func private @history
// CHECK-SAME: %[[CLK:arg1]]: {{.*}} %[[A:arg2]]: {{.*}} %[[EN:arg3]]:
// CHECK: ^[[WAIT:bb[0-9]+]]:
// CHECK-NEXT: simulation.suspend.edge posedge %[[CLK]] to ^[[TICK:bb[0-9]+]]
// CHECK: ^[[TICK]]:
// CHECK-NEXT: %[[GATE:.+]] = simulation.ref.load %[[EN]]
// CHECK-NEXT: cf.cond_br %[[GATE]], ^[[UPDATE:bb[0-9]+]], ^[[WAIT]]
// CHECK: ^[[UPDATE]]:
// CHECK-NOT: simulation.assert.clocked_sample_update
// CHECK: simulation.nba.enqueue
// CHECK: cf.br ^[[WAIT]]

!bit = !simulation.ref<i1>
!ref = !simulation.ref<i32>
module {
  simulation.design @gated {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "history" <{internal}>
    simulation.code_unit.decl 4 in 0 always hierarchy "reader"
    simulation.code_unit.decl 5 in 0 observer hierarchy "edge" <{internal}>
    simulation.code_unit.decl 6 in 0 observer hierarchy "enable" <{internal}>
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %en = simulation.context.storage %ctx[3] : !bit
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %p1 = simulation.spawn @history(%ctx, %clk, %a, %en) : !simulation.context, !bit, !ref, !bit -> !simulation.process
      %p2 = simulation.spawn @reader(%ctx, %clk, %y) : !simulation.context, !bit, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @edge(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64}> {
      %v = simulation.ref.load %b : !bit -> i1
      simulation.return %v : i1
    }
    simulation.func private @enable(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 6 : i64}> {
      %v = simulation.ref.load %b : !bit -> i1
      simulation.return %v : i1
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %true = arith.constant true
      %old = simulation.ref.load %clk : !bit -> i1
      %next = arith.xori %old, %true : i1
      simulation.ref.store %next to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @history(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %en: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64, internal}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      %edge = simulation.observer.bind @edge values(%clk, %clk : !bit, !bit) captures 1 : !simulation.observer<i1>
      %now = simulation.call @edge(%ctx, %clk) : (!simulation.context, !bit) -> i1
      %gate = simulation.observer.bind @enable values(%en, %en : !bit, !bit) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %edge, %now, %gate conditions 1 edges [1] indices [0] to ^tick <{resume_region = 16 : i32}> : !simulation.observer<i1>, i1, !simulation.observer<i1>
    ^tick:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i32
      simulation.assert.clocked_sample_update %ctx from %v gate %true id 7 depth 1 : (!simulation.context, i32, i1) -> ()
      cf.br ^wait
    }
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %v = simulation.assert.clocked_sample_read %ctx id 7 depth 1 age 0 strictly_prior : (!simulation.context) -> i32
      simulation.nba.enqueue %v to %y : (i32, !ref) -> ()
      cf.br ^wait
    }
  }
}

// -----

// The block of the wait also makes the references of the clock and the gate.
// CHECK-LABEL: simulation.func private @history
// CHECK: ^[[WAIT:bb[0-9]+]]:
// CHECK-NEXT: %[[CLK:.+]] = simulation.context.storage %{{.+}}[0]
// CHECK-NEXT: %[[EN:.+]] = simulation.context.storage %{{.+}}[3]
// CHECK-NEXT: simulation.suspend.edge posedge %[[CLK]] to ^[[TICK:bb[0-9]+]]
// CHECK: ^[[TICK]]:
// CHECK-NEXT: %[[GATE:.+]] = simulation.ref.load %[[EN]]
// CHECK-NEXT: cf.cond_br %[[GATE]], ^[[UPDATE:bb[0-9]+]], ^[[WAIT]]
// CHECK-NOT: simulation.assert.clocked_sample_update

!bit = !simulation.ref<i1>
!ref = !simulation.ref<i32>
module {
  simulation.design @gated {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "history" <{internal}>
    simulation.code_unit.decl 4 in 0 always hierarchy "reader"
    simulation.code_unit.decl 5 in 0 observer hierarchy "edge" <{internal}>
    simulation.code_unit.decl 6 in 0 observer hierarchy "enable" <{internal}>
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %en = simulation.context.storage %ctx[3] : !bit
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %p1 = simulation.spawn @history(%ctx, %clk, %a, %en) : !simulation.context, !bit, !ref, !bit -> !simulation.process
      %p2 = simulation.spawn @reader(%ctx, %clk, %y) : !simulation.context, !bit, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @edge(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64}> {
      %v = simulation.ref.load %b : !bit -> i1
      simulation.return %v : i1
    }
    simulation.func private @enable(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 6 : i64}> {
      %v = simulation.ref.load %b : !bit -> i1
      simulation.return %v : i1
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %true = arith.constant true
      %old = simulation.ref.load %clk : !bit -> i1
      %next = arith.xori %old, %true : i1
      simulation.ref.store %next to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @history(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %en: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64, internal}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      %c = simulation.context.storage %ctx[0] : !bit
      %e = simulation.context.storage %ctx[3] : !bit
      %edge = simulation.observer.bind @edge values(%c, %c : !bit, !bit) captures 1 : !simulation.observer<i1>
      %now = simulation.call @edge(%ctx, %c) : (!simulation.context, !bit) -> i1
      %gate = simulation.observer.bind @enable values(%e, %e : !bit, !bit) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %edge, %now, %gate conditions 1 edges [1] indices [0] to ^tick <{resume_region = 16 : i32}> : !simulation.observer<i1>, i1, !simulation.observer<i1>
    ^tick:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i32
      simulation.assert.clocked_sample_update %ctx from %v gate %true id 7 depth 1 : (!simulation.context, i32, i1) -> ()
      cf.br ^wait
    }
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %v = simulation.assert.clocked_sample_read %ctx id 7 depth 1 age 0 strictly_prior : (!simulation.context) -> i32
      simulation.nba.enqueue %v to %y : (i32, !ref) -> ()
      cf.br ^wait
    }
  }
}

// -----

// The same with a gate that is one variable.
// CHECK-LABEL: simulation.func private @history
// CHECK: ^[[WAIT:bb[0-9]+]]:
// CHECK-NEXT: %[[CLK:.+]] = simulation.context.storage %{{.+}}[0]
// CHECK-NEXT: %[[EN:.+]] = simulation.context.storage %{{.+}}[3]
// CHECK-NEXT: simulation.suspend.edge posedge %[[CLK]] to ^[[TICK:bb[0-9]+]]
// CHECK: ^[[TICK]]:
// CHECK-NEXT: %[[GATE:.+]] = simulation.ref.load %[[EN]]
// CHECK-NEXT: cf.cond_br %[[GATE]], ^[[UPDATE:bb[0-9]+]], ^[[WAIT]]
// CHECK-NOT: simulation.assert.clocked_sample_update

!bit = !simulation.ref<i1>
!ref = !simulation.ref<i32>
module {
  simulation.design @gated {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "history" <{internal}>
    simulation.code_unit.decl 4 in 0 always hierarchy "reader"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %en = simulation.context.storage %ctx[3] : !bit
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %p1 = simulation.spawn @history(%ctx, %clk, %a, %en) : !simulation.context, !bit, !ref, !bit -> !simulation.process
      %p2 = simulation.spawn @reader(%ctx, %clk, %y) : !simulation.context, !bit, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %true = arith.constant true
      %old = simulation.ref.load %clk : !bit -> i1
      %next = arith.xori %old, %true : i1
      simulation.ref.store %next to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @history(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %en: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64, internal}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      %c = simulation.context.storage %ctx[0] : !bit
      %e = simulation.context.storage %ctx[3] : !bit
      simulation.suspend.edge_iff posedge %c iff %e to ^tick <{resume_region = 16 : i32}> : !bit, !bit
    ^tick:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i32
      simulation.assert.clocked_sample_update %ctx from %v gate %true id 7 depth 1 : (!simulation.context, i32, i1) -> ()
      cf.br ^wait
    }
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %v = simulation.assert.clocked_sample_read %ctx id 7 depth 1 age 0 strictly_prior : (!simulation.context) -> i32
      simulation.nba.enqueue %v to %y : (i32, !ref) -> ()
      cf.br ^wait
    }
  }
}
