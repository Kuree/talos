// RUN: talos-opt %s --talos-sim-extract-periodic-clocks | FileCheck %s

// A process that nothing outside decides, and that from some assignment on
// only alternates one bit with fixed times, is a clock, whatever statements it
// consists of (IEEE 1800-2023 9.4.1, 10.4.1). It keeps everything up to that
// assignment and then waits for as long as the level lasts.
!ctx = !simulation.context
!bit = !simulation.ref<i1>
!logic = !simulation.ref<!simulation.logic<1>>
!process = !simulation.process

simulation.design @waves {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 initial hierarchy "unequal"
  simulation.code_unit.decl 3 in 0 always hierarchy "intra"
  simulation.code_unit.decl 4 in 0 initial hierarchy "counted"
  simulation.code_unit.decl 5 in 0 initial hierarchy "reset"
  simulation.code_unit.decl 6 in 0 initial hierarchy "three_edges"
  simulation.code_unit.decl 7 in 0 initial hierarchy "unknown_level"
  simulation.code_unit.decl 8 in 0 initial hierarchy "second_look"
  simulation.storage.decl 0 in 0 : i1 design
  simulation.storage.decl 1 in 0 : !simulation.logic<1> design
  simulation.storage.decl 2 in 0 : !simulation.logic<1> design
  simulation.storage.decl 3 in 0 : i1 design
  simulation.storage.decl 4 in 0 : i1 design
  simulation.storage.decl 5 in 0 : i1 design
  simulation.storage.decl 6 in 0 : !simulation.logic<1> design
  simulation.storage.decl 7 in 0 : i1 design
  simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %r0 = simulation.context.storage %ctx[0] : !bit
    %r1 = simulation.context.storage %ctx[1] : !logic
    %r2 = simulation.context.storage %ctx[2] : !logic
    %r3 = simulation.context.storage %ctx[3] : !bit
    %r4 = simulation.context.storage %ctx[4] : !bit
    %r5 = simulation.context.storage %ctx[5] : !bit
    %r6 = simulation.context.storage %ctx[6] : !logic
    %r7 = simulation.context.storage %ctx[7] : !bit
    %p0 = simulation.spawn @unequal(%ctx, %r0) : !ctx, !bit -> !process
    %p1 = simulation.spawn @intra(%ctx, %r1) : !ctx, !logic -> !process
    %p2 = simulation.spawn @counted(%ctx, %r2) : !ctx, !logic -> !process
    %p3 = simulation.spawn @reset(%ctx, %r3, %r4) : !ctx, !bit, !bit -> !process
    %p4 = simulation.spawn @three_edges(%ctx, %r5) : !ctx, !bit -> !process
    %p5 = simulation.spawn @unknown_level(%ctx, %r6) : !ctx, !logic -> !process
    %p6 = simulation.spawn @second_look(%ctx, %r7) : !ctx, !bit -> !process
    simulation.return
  }

  // forever begin #4 clk = 0; #5 clk = 1; end
  // The first level at time 4 is kept; it lasts 5, the other one 4.
  // CHECK-LABEL: simulation.func private @unequal(
  // CHECK-SAME: %[[CLOCK:[a-z0-9]+]]: !simulation.ref<i1>
  // CHECK: simulation.suspend.delay
  // CHECK: simulation.ref.store
  // CHECK: ^[[WAIT:bb[0-9]+]]:
  // CHECK: %[[HIGH:.*]] = simulation.time.constant 4
  // CHECK: %[[LOW:.*]] = simulation.time.constant 5
  // CHECK: %[[LEVEL:.*]] = simulation.ref.load %[[CLOCK]]
  // CHECK: %[[TIME:.*]] = arith.select %[[LEVEL]], %[[HIGH]], %[[LOW]]
  // CHECK: simulation.suspend.delay %[[TIME]] to ^[[TOGGLE:bb[0-9]+]]
  // CHECK: ^[[TOGGLE]]:
  // CHECK: %[[OLD:.*]] = simulation.ref.load %[[CLOCK]]
  // CHECK: %[[NEW:.*]] = arith.xori %[[OLD]]
  // CHECK: simulation.ref.store %[[NEW]] to %[[CLOCK]]
  // CHECK: cf.br ^[[WAIT]]
  simulation.func private @unequal(
      %ctx: !ctx {simulation.capture_kind = 0 : i32},
      %clock: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
      <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
    cf.br ^wait
  ^wait:
    %a = simulation.time.constant 4
    simulation.suspend.delay %a to ^low
  ^low:
    %zero = arith.constant false
    simulation.ref.store %zero to %clock : i1, !bit
    %b = simulation.time.constant 5
    simulation.suspend.delay %b to ^high
  ^high:
    %one = arith.constant true
    simulation.ref.store %one to %clock : i1, !bit
    cf.br ^wait
  }

  // always clk = #5 ~clk;
  // The value goes through the wait. An unknown bit stays unknown.
  // CHECK-LABEL: simulation.func private @intra(
  // CHECK: simulation.suspend.delay {{.*}} to ^{{bb[0-9]+}}(
  // CHECK: simulation.ref.store
  // CHECK: simulation.time.constant 5
  // CHECK-NEXT: simulation.suspend.delay %{{.*}} to ^{{bb[0-9]+}}{{ *$}}
  // CHECK: simulation.ref.load
  // CHECK-NEXT: simulation.logic.unary bit_not
  // CHECK-NEXT: simulation.ref.store
  simulation.func private @intra(
      %ctx: !ctx {simulation.capture_kind = 0 : i32},
      %clock: !logic {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
      <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
    cf.br ^read
  ^read:
    %old = simulation.ref.load %clock : !logic -> !simulation.logic<1>
    %new = simulation.logic.unary bit_not %old : (!simulation.logic<1>) -> !simulation.logic<1>
    %a = simulation.time.constant 5
    simulation.suspend.delay %a to ^write(%new : !simulation.logic<1>)
  ^write(%value: !simulation.logic<1>):
    simulation.ref.store %value to %clock : !simulation.logic<1>, !logic
    cf.br ^read
  }

  // begin clk = 0; repeat (2) #3 clk = ~clk; forever #6 clk = ~clk; end
  // The counted loop runs before the clock: two waits of 3, then 6 for good.
  // CHECK-LABEL: simulation.func private @counted(
  // CHECK-COUNT-2: simulation.time.constant 3
  // CHECK-NOT: simulation.time.constant 3
  // CHECK: simulation.time.constant 6
  // CHECK-NOT: arith.select
  simulation.func private @counted(
      %ctx: !ctx {simulation.capture_kind = 0 : i32},
      %clock: !logic {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
      <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
    %zero = simulation.logic.constant false, false : !simulation.logic<1>
    simulation.ref.store %zero to %clock : !simulation.logic<1>, !logic
    %two = arith.constant 2 : i64
    cf.br ^head(%two : i64)
  ^head(%left: i64):
    %c0 = arith.constant 0 : i64
    %more = arith.cmpi sgt, %left, %c0 : i64
    cf.cond_br %more, ^fast, ^slow
  ^fast:
    %a = simulation.time.constant 3
    simulation.suspend.delay %a to ^toggle(%left : i64)
  ^toggle(%count: i64):
    %old = simulation.ref.load %clock : !logic -> !simulation.logic<1>
    %new = simulation.logic.unary bit_not %old : (!simulation.logic<1>) -> !simulation.logic<1>
    simulation.ref.store %new to %clock : !simulation.logic<1>, !logic
    %c1 = arith.constant 1 : i64
    %next = arith.subi %count, %c1 : i64
    cf.br ^head(%next : i64)
  ^slow:
    %b = simulation.time.constant 6
    simulation.suspend.delay %b to ^slow_toggle
  ^slow_toggle:
    %old2 = simulation.ref.load %clock : !logic -> !simulation.logic<1>
    %new2 = simulation.logic.unary bit_not %old2 : (!simulation.logic<1>) -> !simulation.logic<1>
    simulation.ref.store %new2 to %clock : !simulation.logic<1>, !logic
    cf.br ^slow
  }

  // begin rst = 1; #20 rst = 0; forever begin clk = 1; #1 clk = 0; #2; end end
  // The reset stays in front of the clock.
  // CHECK-LABEL: simulation.func private @reset(
  // CHECK-SAME: %[[CLOCK:[a-z0-9]+]]: !simulation.ref<i1> {{.*}} %[[RESET:[a-z0-9]+]]: !simulation.ref<i1>
  // CHECK: simulation.ref.store %{{.*}} to %[[RESET]]
  // CHECK: simulation.suspend.delay
  // CHECK: simulation.ref.store %{{.*}} to %[[RESET]]
  // CHECK: simulation.ref.store %{{.*}} to %[[CLOCK]]
  // CHECK-NOT: %[[RESET]]
  // CHECK: arith.select
  simulation.func private @reset(
      %ctx: !ctx {simulation.capture_kind = 0 : i32},
      %clock: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
      %reset: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64})
      <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
    %true = arith.constant true
    simulation.ref.store %true to %reset : i1, !bit
    %a = simulation.time.constant 20
    simulation.suspend.delay %a to ^released
  ^released:
    %false = arith.constant false
    simulation.ref.store %false to %reset : i1, !bit
    cf.br ^high
  ^high:
    %one = arith.constant true
    simulation.ref.store %one to %clock : i1, !bit
    %b = simulation.time.constant 1
    simulation.suspend.delay %b to ^low
  ^low:
    %zero = arith.constant false
    simulation.ref.store %zero to %clock : i1, !bit
    %c = simulation.time.constant 2
    simulation.suspend.delay %c to ^high
  }

  // The levels last 1, 2, 3, 2 in turn: no wave of two times.
  // CHECK-LABEL: simulation.func private @three_edges(
  // CHECK-NOT: arith.select
  // CHECK-COUNT-4: simulation.suspend.delay
  simulation.func private @three_edges(
      %ctx: !ctx {simulation.capture_kind = 0 : i32},
      %clock: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64})
      <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
    cf.br ^a
  ^a:
    %one = arith.constant true
    simulation.ref.store %one to %clock : i1, !bit
    %t1 = simulation.time.constant 1
    simulation.suspend.delay %t1 to ^b
  ^b:
    %zero = arith.constant false
    simulation.ref.store %zero to %clock : i1, !bit
    %t2 = simulation.time.constant 2
    simulation.suspend.delay %t2 to ^c
  ^c:
    %one2 = arith.constant true
    simulation.ref.store %one2 to %clock : i1, !bit
    %t3 = simulation.time.constant 3
    simulation.suspend.delay %t3 to ^d
  ^d:
    %zero2 = arith.constant false
    simulation.ref.store %zero2 to %clock : i1, !bit
    %t4 = simulation.time.constant 2
    simulation.suspend.delay %t4 to ^a
  }

  // forever #5 if (clk) clk = 0; else clk = 1;
  // An unknown bit becomes 1 here, where an inversion would keep x. The process
  // stays as it is and gets a private timer, as it does the same work each time.
  // CHECK-LABEL: simulation.func private @unknown_level(
  // CHECK: simulation.suspend.edge
  // CHECK: cf.cond_br
  // CHECK-NOT: bit_not
  // CHECK-LABEL: simulation.func private @second_look(
  simulation.func private @unknown_level(
      %ctx: !ctx {simulation.capture_kind = 0 : i32},
      %clock: !logic {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64})
      <{entry_kind = 1 : i32, code_unit_id = 7 : i64}> {
    cf.br ^wait
  ^wait:
    %a = simulation.time.constant 5
    simulation.suspend.delay %a to ^test
  ^test:
    %old = simulation.ref.load %clock : !logic -> !simulation.logic<1>
    %high = simulation.logic.is_true %old : !simulation.logic<1>
    cf.cond_br %high, ^fall, ^rise
  ^fall:
    %zero = simulation.logic.constant false, false : !simulation.logic<1>
    simulation.ref.store %zero to %clock : !simulation.logic<1>, !logic
    cf.br ^wait
  ^rise:
    %one = simulation.logic.constant true, false : !simulation.logic<1>
    simulation.ref.store %one to %clock : !simulation.logic<1>, !logic
    cf.br ^wait
  }

  // begin #1; x = clk; forever begin #5; x = ~x; clk = x; end end
  // The value lives in the process, not in the clock. It still inverts what
  // the bit was, so the clock alternates by inversion.
  // CHECK: simulation.ref.load
  // CHECK: simulation.suspend.delay {{.*}}(
  // CHECK: simulation.ref.store
  // CHECK: simulation.time.constant 5
  // CHECK-NEXT: simulation.suspend.delay %{{.*}} to ^{{bb[0-9]+}}{{ *$}}
  simulation.func private @second_look(
      %ctx: !ctx {simulation.capture_kind = 0 : i32},
      %clock: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 7 : i64})
      <{entry_kind = 1 : i32, code_unit_id = 8 : i64}> {
    %a = simulation.time.constant 1
    simulation.suspend.delay %a to ^start
  ^start:
    %x = simulation.ref.load %clock : !bit -> i1
    cf.br ^wait(%x : i1)
  ^wait(%now: i1):
    %b = simulation.time.constant 5
    simulation.suspend.delay %b to ^toggle(%now : i1)
  ^toggle(%was: i1):
    %true = arith.constant true
    %next = arith.xori %was, %true : i1
    simulation.ref.store %next to %clock : i1, !bit
    cf.br ^wait(%next : i1)
  }
}
