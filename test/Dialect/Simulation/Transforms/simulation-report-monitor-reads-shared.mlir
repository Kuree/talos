// RUN: talos-opt %s --talos-sim-report-monitor-reads | FileCheck %s

// The true edge alone would narrow x to v. The false edge also uses x,
// so a change of x must be reported regardless of v (21.2.3).
!ctx = !simulation.context
!v = !simulation.virtual_interface<"Bus", "">
!cell = !simulation.ref<!v>
!r = !simulation.ref<i32>
!o = !simulation.observer<i1>

simulation.design @sampled_interface {
  simulation.scope.decl 0
  simulation.scope.decl 1 parent 0 interface "Bus"
  simulation.storage.decl 0 in 0 : !v design
  simulation.storage.decl 1 in 1 : i32 design
  simulation.code_unit.decl 1 in 0 fork hierarchy "mon" <{internal}>
  simulation.code_unit.decl 2 in 0 observer hierarchy "reads" <{internal}>

  simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
      <{entry_kind = 14 : i32, code_unit_id = 2 : i64}>
      attributes {simulation.observer_result = 1 : i32} {
    %true = arith.constant true
    simulation.return %true : i1
  }

  simulation.func private @mon(%ctx: !ctx {simulation.capture_kind = 0 : i32})
      <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
      attributes {simulation.persistent_monitor} {
    %false = arith.constant false
    %v = simulation.context.storage %ctx[0] : !cell
    %x = simulation.context.storage %ctx[1] : !r
    cf.br ^loop
  ^loop:
    %h = simulation.assert.sampled_read %ctx from %v : (!ctx, !cell) -> !v
    %id = simulation.virtual_interface.scope %h : !v
    %oneId = arith.constant 1 : i64
    %selected = arith.cmpi eq, %id, %oneId : i64
    %n = simulation.assert.sampled_read %ctx from %x : (!ctx, !r) -> i32
    cf.cond_br %selected, ^join(%n : i32), ^other(%n : i32)
  ^other(%arg: i32):
    %twice = arith.addi %arg, %arg : i32
    cf.br ^join(%twice : i32)
  ^join(%value: i32):
    // CHECK: cf.cond_br %{{[0-9]+}}, ^[[JOIN:bb[0-9]+]](
    // CHECK: ^[[JOIN]](%{{.*}}: i32):
    // CHECK-NEXT: %[[X:.*]] = simulation.context.storage %{{.*}}[1]
    // CHECK-NEXT: simulation.monitor.read sampled %[[X]] : !simulation.ref<i32>
    // CHECK-NEXT: simulation.monitor.changed
    %changed = simulation.monitor.changed
    %fd = arith.constant 1 : i32
    simulation.display %ctx to %fd(%value) newline = true radix = <decimal> flags = [1] <{scope = "top", time_multiplier = 1 : i64}> : i32
    %one = simulation.observer.bind @reads values(%v : !cell) captures 0 : !o
    %two = simulation.observer.bind @reads values(%x : !r) captures 0 : !o
    simulation.suspend.observe %one, %two, %false, %false conditions 0 edges [0, 0] indices [-1, -1] to ^loop <{resume_region = 16 : i32}> : !o, !o, i1, i1
  }
}
