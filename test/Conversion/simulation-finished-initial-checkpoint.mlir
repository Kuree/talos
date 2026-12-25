// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-materialize-clocked-control,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// IEEE 1800-2023 9.2.1: an initial procedure executes once. The generated
// scheduler selects the owner of each wait below at every later change, too.
// The rest of both procedures triggers an event, which needs the runtime, but
// the runtime has no process after they have finished. So the generated
// function first asks whether the process still waits there, for a signal that
// another process writes, as in `once`, and for a clock, as in `twice`.

//   initial begin @(n); -> e; end
// CHECK-LABEL: llvm.func @__talos_direct_fragment_3_{{[0-9]+}}.__talos_execute(
// CHECK: %[[ARMED:.+]] = llvm.call @talos_rt_v1_scheduler_signal_wait_armed(
// CHECK-NEXT: %[[ZERO:.+]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: %[[WAITS:.+]] = llvm.icmp "ne" %[[ARMED]], %[[ZERO]]
// CHECK-NEXT: llvm.cond_br %[[WAITS]], ^[[HANDOFF:bb[0-9]+]], ^[[FINISHED:bb[0-9]+]]
// CHECK-NEXT: ^[[HANDOFF]]:
// CHECK: llvm.mlir.addressof @__talos_eval_checkpoint_callback_v1
// CHECK: ^[[FINISHED]]:
// CHECK-NEXT: %[[OK:.+]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: llvm.return %[[OK]]

// An initial procedure without an exit always waits again, so nothing asks.
//   initial forever begin @(n); -> e; end
// CHECK-LABEL: llvm.func @__talos_direct_fragment_5_{{[0-9]+}}.__talos_execute(
// CHECK-NOT: signal_wait_armed
// CHECK: llvm.mlir.addressof @__talos_eval_checkpoint_callback_v1
// CHECK-NOT: signal_wait_armed

//   initial begin @(posedge clock); @(posedge clock); -> e; end
// CHECK-LABEL: llvm.func @__talos_direct_fragment_4_{{[0-9]+}}.__talos_execute(
// CHECK: llvm.call @talos_rt_v1_scheduler_signal_wait_armed(
// CHECK: llvm.mlir.addressof @__talos_eval_checkpoint_callback_v1

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @finished_initial {
    simulation.scope.decl 0 hierarchy "finished_initial"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "finished_initial.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "finished_initial.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "finished_initial.count"
    simulation.code_unit.decl 4 in 0 initial hierarchy "finished_initial.once"
    simulation.code_unit.decl 5 in 0 initial hierarchy "finished_initial.twice"
    simulation.code_unit.decl 6 in 0 initial hierarchy "finished_initial.endless"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i4 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %n = simulation.context.storage %ctx[1] : !simulation.ref<i4>
      %e = simulation.context.event %ctx[0] : !simulation.event
      %a = simulation.spawn @clock(%ctx, %clock) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %b = simulation.spawn @count(%ctx, %clock, %n) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i4> -> !simulation.process
      %c = simulation.spawn @once(%ctx, %n, %e) : !simulation.context, !simulation.ref<i4>, !simulation.event -> !simulation.process
      %d = simulation.spawn @twice(%ctx, %clock, %e) : !simulation.context, !simulation.ref<i1>, !simulation.event -> !simulation.process
      %f = simulation.spawn @endless(%ctx, %n, %e) : !simulation.context, !simulation.ref<i4>, !simulation.event -> !simulation.process
      simulation.return
    }
    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
          <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func @count(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %n: !simulation.ref<i4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %one = arith.constant 1 : i4
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clock to ^edge
          <{site = #schedule.continuation<id = 2>}> : !simulation.ref<i1>
    ^edge:
      %old = simulation.ref.load %n : !simulation.ref<i4> -> i4
      %new = arith.addi %old, %one : i4
      simulation.nba.enqueue %new to %n
          <{site = #schedule.nba_site<id = 0, commit = 5, storage = root_accumulator>}> : (i4, !simulation.ref<i4>) -> ()
      cf.br ^wait
    }
    simulation.func @once(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %n: !simulation.ref<i4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      simulation.suspend.change %n to ^resume
          <{site = #schedule.continuation<id = 3>}> : !simulation.ref<i4>
    ^resume:
      simulation.event.trigger %e nonblocking = false
      simulation.return
    }
    simulation.func @endless(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %n: !simulation.ref<i4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %n to ^resume
          <{site = #schedule.continuation<id = 7>}> : !simulation.ref<i4>
    ^resume:
      simulation.event.trigger %e nonblocking = false
      cf.br ^wait
    }
    simulation.func @twice(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      simulation.suspend.edge posedge %clock to ^second
          <{site = #schedule.continuation<id = 4>}> : !simulation.ref<i1>
    ^second:
      simulation.suspend.edge posedge %clock to ^resume
          <{site = #schedule.continuation<id = 6>}> : !simulation.ref<i1>
    ^resume:
      simulation.event.trigger %e nonblocking = false
      simulation.return
    }
  }
}
