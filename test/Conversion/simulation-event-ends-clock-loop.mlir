// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// The keeper follows the triggered state of the event (IEEE 1800-2023 10.3,
// 15.5.3). The clock loop is not shared with the runtime, so it ends in each
// time step with a trigger, and the runtime runs the rest of that step. The
// flop therefore needs native code outside of the loop also.
// CHECK: module attributes
// CHECK-NOT: schedule.eval.runtime_calendar
// CHECK: llvm.mlir.addressof @flop.__talos_table_body
// CHECK: llvm.mlir.addressof @flop.__talos_start
// CHECK: llvm.call @talos_rt_v2_scheduler_prepare_periodic_aot
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_drain_periodic_aot

!ctx = !simulation.context
!ref = !simulation.ref<i1>
!event = !simulation.event
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32, native.closed_executable} {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "flop"
    simulation.code_unit.decl 4 in 0 always hierarchy "keeper"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %state = simulation.context.storage %ctx[2] : !ref
      %e = simulation.context.event %ctx[0] : !event
      %p0 = simulation.spawn @clock(%ctx, %c) : !ctx, !ref -> !simulation.process
      %p1 = simulation.spawn @flop(%ctx, %c, %q) : !ctx, !ref, !ref -> !simulation.process
      %p2 = simulation.spawn @keeper(%ctx, %e, %state) : !ctx, !event, !ref -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^tick
    ^tick:
      %v = simulation.ref.load %c : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.ref.store %n to %c : i1, !ref
      cf.br ^wait
    }
    simulation.func @flop(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^assign : !ref
    ^assign:
      %v = simulation.ref.load %q : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.nba.enqueue %n to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func @keeper(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %e: !event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}, %state: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      %v = simulation.event.triggered %e
      simulation.ref.store %v to %state : i1, !ref
      %watch = simulation.managed.watch event %e : !event
      simulation.suspend.change %watch to ^wait : !simulation.managed_watch
    }
  }
}
