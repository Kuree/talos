// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=true},talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Processes that wait for the same edges of the same bits, and only read the
// design and capture nonblocking assignments, share one wait although none of
// their updates may come early: here a force writes the design at any time
// (IEEE 1800-2023 10.6.2). An event of the list resumes the wait once, in
// whatever order the list has (9.4.2.1); the bodies are Active events in any
// order (4.7); and each value is captured before any update (4.9.4), so
// `second` still reads the old `q0`.
// Another edge (`third`), a blocking assignment (`fourth`) and a different
// event list (`fifth`) keep their own processes.

// CHECK-LABEL: simulation.design @forced
// CHECK-NOT: spawn @first
// CHECK: simulation.spawn @control
// CHECK-NEXT: simulation.spawn @__talos_shared_wait_0_0(
// CHECK-NEXT: simulation.spawn @third
// CHECK-NEXT: simulation.spawn @fourth
// CHECK-NEXT: simulation.spawn @fifth
// CHECK-NEXT: simulation.return
// CHECK-NOT: @first
// CHECK-NOT: @second
// CHECK-LABEL: simulation.func private @__talos_shared_wait_0_0(
// CHECK-SAME: %[[CLK:arg[0-9]+]]: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}
// CHECK-SAME: %[[RST:arg[0-9]+]]: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}
// CHECK-SAME: %[[Q0:arg[0-9]+]]: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}
// CHECK-SAME: %[[Q1:arg[0-9]+]]: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}
// CHECK: simulation.suspend.any %[[CLK]], %[[RST]] edges [1, 2] to
// CHECK-NOT: resume_region
// CHECK: simulation.ref.load %[[Q0]]
// CHECK: simulation.nba.enqueue %{{.*}} to %[[Q0]]
// CHECK: simulation.ref.load %[[Q0]]
// CHECK: simulation.nba.enqueue %{{.*}} to %[[Q1]]
// CHECK-NOT: simulation.ref.store
// CHECK-NOT: simulation.suspend
// CHECK: {{^}}  }
!b = !simulation.logic<1>
!r = !simulation.ref<!b>
simulation.design @forced {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !b design
  simulation.storage.decl 1 in 0 : !b design
  simulation.storage.decl 2 in 0 : !b design
  simulation.storage.decl 3 in 0 : !b design
  simulation.storage.decl 4 in 0 : !b design
  simulation.storage.decl 5 in 0 : !b design
  simulation.storage.decl 6 in 0 : !b design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 always hierarchy "clock"
  simulation.code_unit.decl 3 in 0 initial hierarchy "control"
  simulation.code_unit.decl 4 in 0 always_ff hierarchy "first"
  simulation.code_unit.decl 5 in 0 always_ff hierarchy "second"
  simulation.code_unit.decl 6 in 0 always_ff hierarchy "third"
  simulation.code_unit.decl 7 in 0 always_ff hierarchy "fourth"
  simulation.code_unit.decl 8 in 0 always_ff hierarchy "fifth"
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %clk = simulation.context.storage %ctx[0] : !r
    %rst = simulation.context.storage %ctx[1] : !r
    %q0 = simulation.context.storage %ctx[2] : !r
    %q1 = simulation.context.storage %ctx[3] : !r
    %q2 = simulation.context.storage %ctx[4] : !r
    %q3 = simulation.context.storage %ctx[5] : !r
    %seen = simulation.context.storage %ctx[6] : !r
    %p2 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !r -> !simulation.process
    %p3 = simulation.spawn @control(%ctx, %q0) : !simulation.context, !r -> !simulation.process
    %p4 = simulation.spawn @first(%ctx, %clk, %rst, %q0) : !simulation.context, !r, !r, !r -> !simulation.process
    %p5 = simulation.spawn @second(%ctx, %clk, %rst, %q0, %q1) : !simulation.context, !r, !r, !r, !r -> !simulation.process
    %p6 = simulation.spawn @third(%ctx, %clk, %rst, %q2) : !simulation.context, !r, !r, !r -> !simulation.process
    %p7 = simulation.spawn @fourth(%ctx, %clk, %rst, %q2, %seen) : !simulation.context, !r, !r, !r, !r -> !simulation.process
    %p8 = simulation.spawn @fifth(%ctx, %clk, %q3) : !simulation.context, !r, !r -> !simulation.process
    simulation.return
  }
  simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
    %d = simulation.time.constant 5
    simulation.suspend.delay %d to ^toggle
  ^toggle:
    %v = simulation.ref.load %clk : !r -> !b
    %n = simulation.logic.unary bit_not %v : (!b) -> !b
    simulation.ref.store %n to %clk : !b, !r
    simulation.suspend.delay %d to ^toggle
  }
  simulation.func private @control(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q0: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
    %d = simulation.time.constant 12
    simulation.suspend.delay %d to ^force
  ^force:
    %one = simulation.logic.constant true, false : !b
    simulation.override %q0 = %one assign false : !r, !b
    simulation.return
  }
  simulation.func private @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %q0: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 5 : i32, code_unit_id = 4 : i64}> {
    cf.br ^wait
  ^wait:
    simulation.suspend.any %clk, %rst edges [1, 2] to ^body : !r, !r
  ^body:
    %old = simulation.ref.load %q0 : !r -> !b
    %next = simulation.logic.unary bit_not %old : (!b) -> !b
    simulation.nba.enqueue %next to %q0 : (!b, !r) -> ()
    cf.br ^wait
  }
  simulation.func private @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %q0: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %q1: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 5 : i32, code_unit_id = 5 : i64}> {
    cf.br ^wait
  ^wait:
    simulation.suspend.any %rst, %clk edges [2, 1] to ^body : !r, !r
  ^body:
    %old = simulation.ref.load %q0 : !r -> !b
    %next = simulation.logic.unary bit_not %old : (!b) -> !b
    simulation.nba.enqueue %next to %q1 : (!b, !r) -> ()
    cf.br ^wait
  }
  simulation.func private @third(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %q2: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 5 : i32, code_unit_id = 6 : i64}> {
    cf.br ^wait
  ^wait:
    simulation.suspend.any %clk, %rst edges [1, 1] to ^body : !r, !r
  ^body:
    %old = simulation.ref.load %q2 : !r -> !b
    %next = simulation.logic.unary bit_not %old : (!b) -> !b
    simulation.nba.enqueue %next to %q2 : (!b, !r) -> ()
    cf.br ^wait
  }
  simulation.func private @fourth(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %q2: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, %seen: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}) <{entry_kind = 5 : i32, code_unit_id = 7 : i64}> {
    cf.br ^wait
  ^wait:
    simulation.suspend.any %clk, %rst edges [1, 2] to ^body : !r, !r
  ^body:
    %old = simulation.ref.load %q2 : !r -> !b
    %next = simulation.logic.unary bit_not %old : (!b) -> !b
    simulation.ref.store %next to %seen : !b, !r
    cf.br ^wait
  }
  simulation.func private @fifth(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q3: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}) <{entry_kind = 5 : i32, code_unit_id = 8 : i64}> {
    cf.br ^wait
  ^wait:
    simulation.suspend.edge posedge %clk to ^body : !r
  ^body:
    %old = simulation.ref.load %q3 : !r -> !b
    %next = simulation.logic.unary bit_not %old : (!b) -> !b
    simulation.nba.enqueue %next to %q3 : (!b, !r) -> ()
    cf.br ^wait
  }
}

// -----
// The clock changes twice in a time step, around a #0, so a kernel with direct
// stores could run twice before the NBA region (4.4.2.3, 4.5). Both processes
// are waiting again at the second change and can share the wait. Two updates of
// one variable keep the order of the processes (4.6 b).
// CHECK-LABEL: simulation.design @repeated_clock
// CHECK: simulation.func private @__talos_shared_wait_0_0(
// CHECK: simulation.suspend.edge posedge
// CHECK-NOT: resume_region
// CHECK: simulation.logic.constant false, false
// CHECK: simulation.nba.enqueue
// CHECK: simulation.logic.constant true, false
// CHECK: simulation.nba.enqueue
// CHECK-NOT: simulation.ref.store
// CHECK: {{^}}  }
!b = !simulation.logic<1>
!r = !simulation.ref<!b>
simulation.design @repeated_clock {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !b design
  simulation.storage.decl 1 in 0 : !b design
  simulation.storage.decl 2 in 0 : !b design
  simulation.storage.decl 3 in 0 : !b design
  simulation.storage.decl 4 in 0 : !b design
  simulation.storage.decl 5 in 0 : !b design
  simulation.storage.decl 6 in 0 : !b design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 always hierarchy "clock"
  simulation.code_unit.decl 3 in 0 always_ff hierarchy "clear"
  simulation.code_unit.decl 4 in 0 always_ff hierarchy "set"
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %clk = simulation.context.storage %ctx[0] : !r
    %rst = simulation.context.storage %ctx[1] : !r
    %q0 = simulation.context.storage %ctx[2] : !r
    %q1 = simulation.context.storage %ctx[3] : !r
    %q2 = simulation.context.storage %ctx[4] : !r
    %q3 = simulation.context.storage %ctx[5] : !r
    %seen = simulation.context.storage %ctx[6] : !r
    %p2 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !r -> !simulation.process
    %p3 = simulation.spawn @clear(%ctx, %clk, %q0) : !simulation.context, !r, !r -> !simulation.process
    %p4 = simulation.spawn @set(%ctx, %clk, %q0) : !simulation.context, !r, !r -> !simulation.process
    simulation.return
  }
  simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
    %d = simulation.time.constant 5
    %none = simulation.time.constant 0
    simulation.suspend.delay %d to ^toggle
  ^toggle:
    %v = simulation.ref.load %clk : !r -> !b
    %n = simulation.logic.unary bit_not %v : (!b) -> !b
    simulation.ref.store %n to %clk : !b, !r
    simulation.suspend.delay %none to ^again
  ^again:
    %w = simulation.ref.load %clk : !r -> !b
    %m = simulation.logic.unary bit_not %w : (!b) -> !b
    simulation.ref.store %m to %clk : !b, !r
    simulation.suspend.delay %d to ^toggle
  }
  simulation.func private @clear(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q0: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
    cf.br ^wait
  ^wait:
    simulation.suspend.edge posedge %clk to ^body : !r
  ^body:
    %value = simulation.logic.constant false, false : !b
    simulation.nba.enqueue %value to %q0 : (!b, !r) -> ()
    cf.br ^wait
  }
  simulation.func private @set(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q0: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 5 : i32, code_unit_id = 4 : i64}> {
    cf.br ^wait
  ^wait:
    simulation.suspend.edge posedge %clk to ^body : !r
  ^body:
    %value = simulation.logic.constant true, false : !b
    simulation.nba.enqueue %value to %q0 : (!b, !r) -> ()
    cf.br ^wait
  }
}

// -----
// `rst` always copies `clk`, but the force can change one of the two alone
// (10.6.2): waits on a signal and on its copy stay separate.
// CHECK-LABEL: simulation.design @copied_clock
// CHECK-NOT: __talos_shared_wait
// CHECK: simulation.spawn @on_clock
// CHECK: simulation.spawn @on_copy
// CHECK-NOT: __talos_shared_wait
!b = !simulation.logic<1>
!r = !simulation.ref<!b>
simulation.design @copied_clock {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !b design
  simulation.storage.decl 1 in 0 : !b design
  simulation.storage.decl 2 in 0 : !b design
  simulation.storage.decl 3 in 0 : !b design
  simulation.storage.decl 4 in 0 : !b design
  simulation.storage.decl 5 in 0 : !b design
  simulation.storage.decl 6 in 0 : !b design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 always hierarchy "clock"
  simulation.code_unit.decl 6 in 0 always_comb hierarchy "copy"
  simulation.code_unit.decl 3 in 0 initial hierarchy "control"
  simulation.code_unit.decl 4 in 0 always_ff hierarchy "on_clock"
  simulation.code_unit.decl 5 in 0 always_ff hierarchy "on_copy"
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %clk = simulation.context.storage %ctx[0] : !r
    %rst = simulation.context.storage %ctx[1] : !r
    %q0 = simulation.context.storage %ctx[2] : !r
    %q1 = simulation.context.storage %ctx[3] : !r
    %q2 = simulation.context.storage %ctx[4] : !r
    %q3 = simulation.context.storage %ctx[5] : !r
    %seen = simulation.context.storage %ctx[6] : !r
    %p2 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !r -> !simulation.process
    %p6 = simulation.spawn @copy(%ctx, %clk, %rst) : !simulation.context, !r, !r -> !simulation.process
    %p3 = simulation.spawn @control(%ctx, %rst) : !simulation.context, !r -> !simulation.process
    %p4 = simulation.spawn @on_clock(%ctx, %clk, %q0) : !simulation.context, !r, !r -> !simulation.process
    %p5 = simulation.spawn @on_copy(%ctx, %rst, %q1) : !simulation.context, !r, !r -> !simulation.process
    simulation.return
  }
  simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
    %d = simulation.time.constant 5
    simulation.suspend.delay %d to ^toggle
  ^toggle:
    %v = simulation.ref.load %clk : !r -> !b
    %n = simulation.logic.unary bit_not %v : (!b) -> !b
    simulation.ref.store %n to %clk : !b, !r
    simulation.suspend.delay %d to ^toggle
  }
  simulation.func private @copy(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 6 : i64}> {
    cf.br ^body
  ^body:
    %v = simulation.ref.load %clk : !r -> !b
    simulation.ref.store %v to %rst : !b, !r
    simulation.suspend.change %clk to ^body : !r
  }
  simulation.func private @control(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %rst: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
    %d = simulation.time.constant 12
    simulation.suspend.delay %d to ^force
  ^force:
    %one = simulation.logic.constant true, false : !b
    simulation.override %rst = %one assign false : !r, !b
    simulation.return
  }
  simulation.func private @on_clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q0: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 5 : i32, code_unit_id = 4 : i64}> {
    cf.br ^wait
  ^wait:
    simulation.suspend.edge posedge %clk to ^body : !r
  ^body:
    %old = simulation.ref.load %q0 : !r -> !b
    %next = simulation.logic.unary bit_not %old : (!b) -> !b
    simulation.nba.enqueue %next to %q0 : (!b, !r) -> ()
    cf.br ^wait
  }
  simulation.func private @on_copy(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %rst: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %q1: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 5 : i32, code_unit_id = 5 : i64}> {
    cf.br ^wait
  ^wait:
    simulation.suspend.edge posedge %rst to ^body : !r
  ^body:
    %old = simulation.ref.load %q1 : !r -> !b
    %next = simulation.logic.unary bit_not %old : (!b) -> !b
    simulation.nba.enqueue %next to %q1 : (!b, !r) -> ()
    cf.br ^wait
  }
}

// -----

// The first process waits for one driver of a net, the second for the net. The
// other driver can cause an edge of the net alone (IEEE 1800-2023 6.6.1), so
// the two waits stay separate.
!b = !simulation.logic<1>
!d = !simulation.driver<!b>
!n = !simulation.net<!b>
!r = !simulation.ref<!b>
// CHECK-LABEL: simulation.design @driver_and_net
// CHECK: simulation.spawn @on_driver(
// CHECK: simulation.spawn @on_net(
// CHECK: simulation.suspend.any {{.*}} edges [1] {{.*}} : !simulation.driver<
// CHECK: simulation.suspend.any {{.*}} edges [1] {{.*}} : !simulation.net<
module {
 simulation.design @driver_and_net {
  simulation.scope.decl 0
  simulation.net.decl 0 in 0 : !b design
  simulation.driver.decl 0 in 0 drives 0 : !b design
  simulation.driver.decl 1 in 0 drives 0 : !b design
  simulation.storage.decl 0 in 0 : !b design
  simulation.storage.decl 1 in 0 : !b design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 always hierarchy "on_driver"
  simulation.code_unit.decl 3 in 0 always hierarchy "on_net"
  simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %u = simulation.spawn @on_driver(%c) : !simulation.context -> !simulation.process
    %v = simulation.spawn @on_net(%c) : !simulation.context -> !simulation.process
    simulation.return
  }
  simulation.func private @on_driver(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
    %d = simulation.context.driver %c[0] : !d
    cf.br ^wait
  ^wait:
    simulation.suspend.any %d edges [1] to ^fire : !d
  ^fire:
    %a = simulation.context.storage %c[0] : !r
    %one = simulation.logic.constant true, false : !b
    simulation.nba.enqueue %one to %a : (!b, !r) -> ()
    cf.br ^wait
  }
  simulation.func private @on_net(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
    %n = simulation.context.net %c[0] : !n
    cf.br ^wait
  ^wait:
    simulation.suspend.any %n edges [1] to ^fire : !n
  ^fire:
    %a = simulation.context.storage %c[1] : !r
    %one = simulation.logic.constant true, false : !b
    simulation.nba.enqueue %one to %a : (!b, !r) -> ()
    cf.br ^wait
  }
 }
}
