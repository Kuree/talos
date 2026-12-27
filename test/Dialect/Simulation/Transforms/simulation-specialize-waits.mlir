// RUN: talos-opt %s --talos-sim-specialize-waits | FileCheck %s

!v = !simulation.virtual_interface<"Bus", "">
!cell = !simulation.ref<!v>
!r = !simulation.ref<i1>
!o = !simulation.observer<i1>
simulation.design @single {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !v design
  simulation.storage.decl 1 in 0 : i1 design
  simulation.storage.decl 2 in 0 : i1 design
  simulation.code_unit.decl 3 in 0 initial hierarchy "disagree"
  simulation.code_unit.decl 1 in 0 observer hierarchy "clock"
  simulation.code_unit.decl 2 in 0 initial hierarchy "waiter"
  simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %cell: !cell {simulation.capture_kind = 2 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 1 : i64}> {
    %clk = simulation.context.storage %ctx[1] : !r
    %v = simulation.ref.load %cell : !cell -> !v
    %id = simulation.virtual_interface.scope %v : !v
    %one = arith.constant 1 : i64
    %ok = arith.cmpi eq, %id, %one : i64
    cf.cond_br %ok, ^read, ^invalid
  ^read:
    %x = simulation.ref.load %clk : !r -> i1
    simulation.return %x : i1
  ^invalid:
    %false = arith.constant false
    simulation.return %false : i1
  }
  // A singleton still checks the scope (25.9). The wait alone changes.
  // CHECK-LABEL: simulation.func @waiter
  // CHECK: %[[CLK:.*]] = simulation.context.storage {{.*}}[1]
  // CHECK: simulation.virtual_interface.scope
  // CHECK: cf.cond_br
  // CHECK-NOT: observer.bind
  // CHECK: simulation.suspend.edge posedge %[[CLK]] to ^[[RESUME:bb[0-9]+]]
  // CHECK: ^[[RESUME]]:
  // CHECK: cf.br
  // CHECK: simulation.fatal
  simulation.func @waiter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
    %cell = simulation.context.storage %ctx[0] : !cell
    %clk = simulation.context.storage %ctx[1] : !r
    %v = simulation.ref.load %cell : !cell -> !v
    %id = simulation.virtual_interface.scope %v : !v
    %one = arith.constant 1 : i64
    %ok = arith.cmpi eq, %one, %id : i64
    cf.cond_br %ok, ^read, ^invalid
  ^read:
    %x = simulation.ref.load %clk : !r -> i1
    %obs = simulation.observer.bind @clock values(%cell, %clk : !cell, !r) captures 1 : !o
    simulation.suspend.observe %obs, %x conditions 0 edges [1] indices [-1] to ^next : !o, i1
  ^next:
    simulation.return
  ^invalid:
    %status = arith.constant 1 : i32
    simulation.fatal %ctx, %status
    simulation.return
  }
  // An evaluator selecting a different cell for this same scope cannot
  // replace the encounter-time value. Its sibling above still qualifies.
  // CHECK-LABEL: simulation.func @disagree
  // CHECK: simulation.observer.bind @clock
  // CHECK: simulation.suspend.observe
  simulation.func @disagree(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
    %cell = simulation.context.storage %ctx[0] : !cell
    %clk = simulation.context.storage %ctx[2] : !r
    %v = simulation.ref.load %cell : !cell -> !v
    %id = simulation.virtual_interface.scope %v : !v
    %one = arith.constant 1 : i64
    %ok = arith.cmpi eq, %one, %id : i64
    cf.cond_br %ok, ^read, ^invalid
  ^read:
    %x = simulation.ref.load %clk : !r -> i1
    %obs = simulation.observer.bind @clock values(%cell, %clk : !cell, !r) captures 1 : !o
    simulation.suspend.observe %obs, %x conditions 0 edges [1] indices [-1] to ^next : !o, i1
  ^next:
    simulation.return
  ^invalid:
    %status = arith.constant 1 : i32
    simulation.fatal %ctx, %status
    simulation.return
  }
}

simulation.design @two {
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
    simulation.return %x : i1
  ^invalid:
    %false = arith.constant false
    simulation.return %false : i1
  }
  // Multiple arrivals each get a private resume block.
  // CHECK-LABEL: simulation.func @waiter
  // CHECK: %[[ALT:.*]] = simulation.context.storage {{.*}}[2]
  // CHECK: %[[CLK:.*]] = simulation.context.storage {{.*}}[1]
  // CHECK-NOT: observer.bind
  // CHECK: simulation.suspend.edge negedge %[[CLK]] to ^[[A:bb[0-9]+]]
  // CHECK: ^[[A]]:
  // CHECK-NEXT: cf.br ^[[COMMON:bb[0-9]+]]
  // CHECK: simulation.suspend.edge negedge %[[ALT]] to ^[[B:bb[0-9]+]]
  // CHECK: ^[[B]]:
  // CHECK-NEXT: cf.br ^[[COMMON]]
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
    %obs = simulation.observer.bind @clock values(%cell, %clk, %alt : !cell, !r, !r) captures 1 : !o
    simulation.suspend.observe %obs, %x conditions 0 edges [2] indices [-1] to ^next : !o, i1
  ^next:
    simulation.return
  ^invalid:
    %status = arith.constant 1 : i32
    simulation.fatal %ctx, %status
    simulation.return
  }
}

simulation.design @gated {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !v design
  simulation.storage.decl 3 in 0 : i1 design
  simulation.storage.decl 4 in 0 : i1 design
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
    simulation.return %x : i1
  ^invalid:
    %false = arith.constant false
    simulation.return %false : i1
  }
  simulation.code_unit.decl 3 in 0 observer hierarchy "guard"
  simulation.func private @guard(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %cell: !cell {simulation.capture_kind = 2 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
    %alt = simulation.context.storage %ctx[3] : !r
    %clk = simulation.context.storage %ctx[4] : !r
    %v = simulation.ref.load %cell : !cell -> !v
    %id = simulation.virtual_interface.scope %v : !v
    %one = arith.constant 2 : i64
    %ok = arith.cmpi eq, %id, %one : i64
    cf.cond_br %ok, ^read(%clk : !r), ^check
  ^check:
    %two = arith.constant 1 : i64
    %other = arith.cmpi eq, %id, %two : i64
    cf.cond_br %other, ^read(%alt : !r), ^invalid
  ^read(%chosen: !r):
    %x = simulation.ref.load %chosen : !r -> i1
    simulation.return %x : i1
  ^invalid:
    %false = arith.constant false
    simulation.return %false : i1
  }
  // The guard tests scopes in reverse order. Pair by scope (9.4.2.3).
  // CHECK-LABEL: simulation.func @waiter
  // CHECK: %[[ALT:.*]] = simulation.context.storage {{.*}}[2]
  // CHECK: %[[CLK:.*]] = simulation.context.storage {{.*}}[1]
  // CHECK-NOT: observer.bind
  // CHECK: %[[GA:.*]] = simulation.context.storage {{.*}}[3]
  // CHECK: simulation.suspend.edge_iff negedge %[[CLK]] iff %[[GA]] to ^[[A:bb[0-9]+]]
  // CHECK: ^[[A]]:
  // CHECK-NEXT: cf.br ^[[COMMON:bb[0-9]+]]
  // CHECK: %[[GB:.*]] = simulation.context.storage {{.*}}[4]
  // CHECK: simulation.suspend.edge_iff negedge %[[ALT]] iff %[[GB]] to ^[[B:bb[0-9]+]]
  // CHECK: ^[[B]]:
  // CHECK-NEXT: cf.br ^[[COMMON]]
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
    %obs = simulation.observer.bind @clock values(%cell, %clk, %alt : !cell, !r, !r) captures 1 : !o
    %guard = simulation.observer.bind @guard values(%cell : !cell) captures 1 : !o
    simulation.suspend.observe %obs, %x, %guard conditions 1 edges [2] indices [0] to ^next : !o, i1, !o
  ^next:
    simulation.return
  ^invalid:
    %status = arith.constant 1 : i32
    simulation.fatal %ctx, %status
    simulation.return
  }
}
