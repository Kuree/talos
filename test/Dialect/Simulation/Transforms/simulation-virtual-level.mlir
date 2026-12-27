// RUN: talos-opt %s --talos-sim-specialize-waits | FileCheck %s

!v = !simulation.virtual_interface<"Bus", "">
!cell = !simulation.ref<!v>
!r = !simulation.ref<i1>
!o = !simulation.observer<i1>
simulation.design @level {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !v design
  simulation.storage.decl 2 in 0 : i1 design
  simulation.storage.decl 1 in 0 : i1 design
  simulation.code_unit.decl 1 in 0 observer hierarchy "clock"
  simulation.code_unit.decl 2 in 0 initial hierarchy "waiter"
  simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %cell: !cell {simulation.capture_kind = 2 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 1 : i64}> {
    %alt = simulation.context.storage %ctx[2] : !r
    %clk = simulation.context.storage %ctx[1] : !r
    %v = simulation.ref.load %cell : !cell -> !v
    %id = simulation.virtual_interface.scope %v : !v
    %one = arith.constant 1 : i64
    %ok = arith.cmpi eq, %id, %one : i64
    cf.cond_br %ok, ^read(%clk : !r), ^check
  ^check:
    %two = arith.constant 2 : i64
    %other = arith.cmpi eq, %id, %two : i64
    cf.cond_br %other, ^read(%alt : !r), ^invalid
  ^read(%chosen: !r):
    %x = simulation.ref.load %chosen : !r -> i1
    %true = arith.constant true
    %not = arith.xori %x, %true : i1
    simulation.return %not : i1
  ^invalid:
    %false = arith.constant false
    simulation.return %false : i1
  }
  // wait (!v.ready) tests at entry and on each resume (9.4.3).
  // CHECK-LABEL: simulation.func @waiter
  // CHECK: %[[ALT:.*]] = simulation.context.storage {{.*}}[2]
  // CHECK: %[[CLK:.*]] = simulation.context.storage {{.*}}[1]
  // CHECK: cf.cond_br {{.*}}, ^[[TEST:bb[0-9]+]](%[[CLK]]
  // CHECK: ^[[TEST]](
  // CHECK: arith.xori
  // CHECK: cf.cond_br
  // CHECK-NOT: simulation.observer.bind
  // CHECK: simulation.suspend.change %[[CLK]]
  // CHECK-SAME: schedule.condition_wait
  // CHECK: cf.br ^[[TEST]](%[[CLK]]
  // CHECK: simulation.suspend.change %[[ALT]]
  // CHECK: cf.br ^[[TEST]](%[[ALT]]
  // CHECK: simulation.fatal
  simulation.func @waiter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
    %cell = simulation.context.storage %ctx[0] : !cell
    %alt = simulation.context.storage %ctx[2] : !r
    %clk = simulation.context.storage %ctx[1] : !r
    %v = simulation.ref.load %cell : !cell -> !v
    %id = simulation.virtual_interface.scope %v : !v
    %one = arith.constant 1 : i64
    %ok = arith.cmpi eq, %one, %id : i64
    cf.cond_br %ok, ^read(%clk : !r), ^check
  ^check:
    %two = arith.constant 2 : i64
    %other = arith.cmpi eq, %id, %two : i64
    cf.cond_br %other, ^read(%alt : !r), ^invalid
  ^read(%chosen: !r):
    %x = simulation.ref.load %chosen : !r -> i1
    %true = arith.constant true
    %not = arith.xori %x, %true : i1
    cf.cond_br %not, ^next, ^wait
  ^wait:
    %false = arith.constant false
    %obs = simulation.observer.bind @clock values(%cell, %clk, %alt : !cell, !r, !r) captures 1 : !o
    simulation.suspend.observe %obs, %false conditions 0 edges [0] indices [-1] to ^next {schedule.condition_wait} : !o, i1
  ^next:
    simulation.return
  ^invalid:
    %status = arith.constant 1 : i32
    simulation.fatal %ctx, %status
    simulation.return
  }
}
