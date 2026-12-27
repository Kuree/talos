// RUN: talos-opt %s --talos-sim-specialize-waits | FileCheck %s

!v = !simulation.virtual_interface<"Bus", "">
!cell = !simulation.ref<!v>
!l = !simulation.logic<1>
!n = !simulation.net<!l>
!r = !simulation.ref<!l>
!o = !simulation.observer<!l>
!g = !simulation.observer<i1>
simulation.design @port {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !v design
  simulation.storage.decl 1 in 0 : !l design
  simulation.net.decl 0 in 0 : !l design
  simulation.net.decl 1 in 0 : !l design
  simulation.code_unit.decl 1 in 0 observer hierarchy "clock"
  simulation.code_unit.decl 2 in 0 observer hierarchy "enable"
  simulation.code_unit.decl 3 in 0 initial hierarchy "waiter"
  simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %cell: !cell {simulation.capture_kind = 2 : i32}) -> !l <{entry_kind = 14 : i32, code_unit_id = 1 : i64}> {
    %clk = simulation.context.net %ctx[1] : !n
    %v = simulation.ref.load %cell : !cell -> !v
    %id = simulation.virtual_interface.scope %v : !v
    %one = arith.constant 1 : i64
    %ok = arith.cmpi eq, %id, %one : i64
    cf.cond_br %ok, ^read, ^invalid
  ^read:
    %x = simulation.net.read %clk : !n -> !l
    simulation.return %x : !l
  ^invalid:
    %x0 = simulation.net.read %clk : !n -> !l
    simulation.return %x0 : !l
  }
  simulation.func private @enable(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %cell: !cell {simulation.capture_kind = 2 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 2 : i64}> {
    %en = simulation.context.storage %ctx[1] : !r
    %v = simulation.ref.load %cell : !cell -> !v
    %id = simulation.virtual_interface.scope %v : !v
    %one = arith.constant 1 : i64
    %ok = arith.cmpi eq, %id, %one : i64
    cf.cond_br %ok, ^read, ^invalid
  ^read:
    %x = simulation.ref.load %en : !r -> !l
    %ok1 = simulation.logic.is_true %x : !l
    simulation.return %ok1 : i1
  ^invalid:
    %false = arith.constant false
    simulation.return %false : i1
  }

  // Descriptor numbers overlap. The guard has its own kind and type.
  // CHECK-LABEL: simulation.func @waiter
  // CHECK: %[[CLK:.*]] = simulation.context.net {{.*}}[1]
  // CHECK: cf.cond_br
  // CHECK-NOT: observer.bind
  // CHECK: %[[EN:.*]] = simulation.context.storage {{.*}}[1]
  // CHECK: simulation.suspend.edge_iff negedge %[[CLK]] iff %[[EN]]
  // CHECK-SAME: !simulation.net<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>>
  simulation.func @waiter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
    %cell = simulation.context.storage %ctx[0] : !cell
    %clk = simulation.context.net %ctx[1] : !n
    %en = simulation.context.storage %ctx[1] : !r
    %v = simulation.ref.load %cell : !cell -> !v
    %id = simulation.virtual_interface.scope %v : !v
    %one = arith.constant 1 : i64
    %ok = arith.cmpi eq, %one, %id : i64
    cf.cond_br %ok, ^read, ^next
  ^read:
    %x = simulation.net.read %clk : !n -> !l
    %obs = simulation.observer.bind @clock values(%cell, %clk : !cell, !n) captures 1 : !o
    %guard = simulation.observer.bind @enable values(%cell, %en : !cell, !r) captures 1 : !g
    simulation.suspend.observe %obs, %x, %guard conditions 1 edges [2] indices [0] to ^next : !o, !l, !g
  ^next:
    simulation.return
  }
}
