// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),test-talos-activation-phases{effect-roots=true})' -o /dev/null 2>&1 | FileCheck %s

// The block ^2 only pins captures and is no compute fragment, so the block ^4
// is fragment 3. It runs after the NBA region that changed s1, in phase 2, and
// its store changes s2 there (IEEE 1800-2023 4.5). ^3 changes nothing.
// CHECK: phases bridge valid=1
// CHECK: @late: ^0{1|-} ^1{1|2} ^2{-|1} ^3{-|1} ^4{-|2} writes=s2,
// CHECK: s1 changes {-|2}
// CHECK-NEXT: s2 changes {-|2}

!ctx = !simulation.context
!bit = !simulation.ref<i1>
module {
  simulation.design @bridge {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "flop"
    simulation.code_unit.decl 4 in 0 always hierarchy "late"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @clock(%ctx) : !ctx -> !simulation.process
      %p1 = simulation.spawn @flop(%ctx) : !ctx -> !simulation.process
      %p2 = simulation.spawn @late(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %half = simulation.time.constant 5
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %half to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func @flop(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %q = simulation.context.storage %ctx[1] : !bit
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %old = simulation.ref.load %q : !bit -> i1
      %new = arith.xori %old, %true : i1
      simulation.nba.enqueue %new to %q : (i1, !bit) -> ()
      cf.br ^wait
    }
    simulation.func @late(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %q = simulation.context.storage %ctx[1] : !bit
      %z = simulation.context.storage %ctx[2] : !bit
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^bridge : !bit
    ^bridge:
      cf.br ^change {schedule.observer_capture_bridge}
    ^change:
      simulation.suspend.change %q to ^body : !bit
    ^body:
      %old = simulation.ref.load %z : !bit -> i1
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %z : i1, !bit
      cf.br ^wait
    }
  }
}
