// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels))' | FileCheck %s

// `reader` first waits for `@(posedge clk iff (en != k))` with an automatic
// `k`, so a block that only pins the captures of the wait follows it. That
// block is no compute fragment, and the fragments after it still name their
// own blocks: `reader` reads `q` at a later edge of `clk`, before the NBA
// region updates it (IEEE 1800-2023 4.4.2.4, 10.4.2). Only after the reader
// returns (9.2.1) may the kernel store q directly. No process reads r at
// an edge of clk, so r needs no guard.
// CHECK-LABEL: simulation.func private @reader(
// CHECK: simulation.display
// CHECK-NEXT: %[[COUNTER:.*]] = simulation.context.storage %arg0[[[ID:[0-9]+]]]
// CHECK-NEXT: %[[OLD:.*]] = simulation.ref.load %[[COUNTER]]
// CHECK-NEXT: %[[ONE:.*]] = arith.constant 1 : i32
// CHECK-NEXT: %[[SUM:.*]] = arith.addi %[[OLD]], %[[ONE]]
// CHECK-NEXT: simulation.ref.store %[[SUM]] to %[[COUNTER]]
// CHECK-NEXT: simulation.return
// CHECK-LABEL: simulation.func private @__talos_clocked_0_1_0(
// CHECK-SAME: %[[Q:[^:,]*]]: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}
// CHECK-SAME: %[[R:[^:,]*]]: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}
// CHECK: simulation.suspend.edge posedge
// CHECK: %[[REF:.*]] = simulation.context.storage %arg0[[[ID]]]
// CHECK-NEXT: %[[RETURNED:.*]] = simulation.ref.load %[[REF]]
// CHECK-NEXT: %[[ALL:.*]] = arith.constant 1 : i32
// CHECK-NEXT: %[[DONE:.*]] = arith.cmpi eq, %[[RETURNED]], %[[ALL]]
// CHECK-NOT: to %[[Q]] {schedule.eval.nba_equivalent_store}
// CHECK: cf.cond_br %[[DONE]], ^[[DIRECT:bb[0-9]+]], ^[[QUEUE:bb[0-9]+]]
// CHECK-NEXT: ^[[QUEUE]]:
// CHECK-NEXT: simulation.nba.enqueue %[[NEW:.*]] to %[[Q]] {{.*}}schedule.pre_arming_nba
// CHECK-NEXT: cf.br ^[[NEXT:bb[0-9]+]]
// CHECK-NEXT: ^[[DIRECT]]:
// CHECK-NEXT: simulation.ref.store %[[NEW]] to %[[Q]] {schedule.eval.nba_equivalent_store}
// CHECK-NEXT: cf.br ^[[NEXT]]
// CHECK: simulation.ref.store %{{.*}} to %[[R]] {schedule.eval.nba_equivalent_store}

!ctx = !simulation.context
!bit = !simulation.ref<i1>
!int = !simulation.ref<i32>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 1 : i32
} {
  simulation.design @bridge {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "count"
    simulation.code_unit.decl 4 in 0 always hierarchy "other"
    simulation.code_unit.decl 5 in 0 initial hierarchy "reader"
    simulation.code_unit.decl 6 in 0 observer hierarchy "edge"
    simulation.code_unit.decl 7 in 0 observer hierarchy "guard"
    simulation.code_unit.decl 8 in 0 always hierarchy "toggle"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %en = simulation.context.storage %ctx[1] : !bit
      %q = simulation.context.storage %ctx[2] : !int
      %r = simulation.context.storage %ctx[3] : !int
      %p0 = simulation.spawn @clock(%ctx, %clk) : !ctx, !bit -> !simulation.process
      %p1 = simulation.spawn @count(%ctx, %clk, %q) : !ctx, !bit, !int -> !simulation.process
      %p2 = simulation.spawn @other(%ctx, %clk, %r) : !ctx, !bit, !int -> !simulation.process
      %p3 = simulation.spawn @reader(%ctx, %clk, %en, %q) : !ctx, !bit, !bit, !int -> !simulation.process
      %p4 = simulation.spawn @toggle(%ctx, %clk, %en) : !ctx, !bit, !bit -> !simulation.process
      simulation.return
    }
    simulation.func private @toggle(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %en: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 8 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %old = simulation.ref.load %en : !bit -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.nba.enqueue %new to %en : (i1, !bit) -> ()
      cf.br ^wait
    }
    simulation.func private @clock(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %half = simulation.time.constant 5
      simulation.suspend.delay %half to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @count(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %q: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %old = simulation.ref.load %q : !int -> i32
      %one = arith.constant 1 : i32
      %new = arith.addi %old, %one : i32
      simulation.nba.enqueue %new to %q : (i32, !int) -> ()
      cf.br ^wait
    }
    simulation.func private @other(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %r: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %old = simulation.ref.load %r : !int -> i32
      %three = arith.constant 3 : i32
      %new = arith.addi %old, %three : i32
      simulation.nba.enqueue %new to %r : (i32, !int) -> ()
      cf.br ^wait
    }
    simulation.func private @reader(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %en: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %q: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %false = arith.constant false
      %k = simulation.ref.alloc %false : i1 -> !bit
      %now = simulation.ref.load %clk : !bit -> i1
      %edge = simulation.observer.bind @edge values(%clk, %clk : !bit, !bit) captures 1 : !simulation.observer<i1>
      %guard = simulation.observer.bind @guard values(%en, %k, %en, %k : !bit, !bit, !bit, !bit) captures 2 : !simulation.observer<i1>
      simulation.suspend.observe %edge, %now, %guard, %k conditions 1 edges [1] indices [0] to ^pinned : !simulation.observer<i1>, i1, !simulation.observer<i1>, !bit
    ^pinned(%held: !bit):
      cf.br ^later {schedule.observer_capture_bridge}
    ^later:
      simulation.suspend.change %en to ^again {schedule.procedural_event_wait} : !bit
    ^again:
      simulation.suspend.edge posedge %clk to ^sample {schedule.procedural_event_wait} : !bit
    ^sample:
      %value = simulation.ref.load %q : !int -> i32
      %fd = arith.constant 1 : i32
      %format = simulation.bytes.constant "%0d"
      simulation.display %ctx to %fd(%format, %value) newline = true radix = <decimal> flags = [0, 1] : !simulation.bytes, i32
      simulation.return
    }
    simulation.func private @edge(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 6 : i64}> {
      %value = simulation.ref.load %clk : !bit -> i1
      simulation.return %value : i1
    }
    simulation.func private @guard(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %en: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %k: !bit {simulation.capture_kind = 2 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 7 : i64}> {
      %a = simulation.ref.load %en : !bit -> i1
      %b = simulation.ref.load %k : !bit -> i1
      %differs = arith.xori %a, %b : i1
      simulation.return %differs : i1
    }
  }
}
