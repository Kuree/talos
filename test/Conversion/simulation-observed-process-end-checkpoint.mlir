// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-materialize-clocked-control,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// IEEE 1800-2023 9.7: status() is FINISHED, and await() returns, once a process
// has ended. The procedure `once` has nothing left to do after its wait, so
// only another process that asks for its state needs the runtime to see the end:
//   initial begin p = process::self(); @(n); end
// Then the generated code hands the last activation to the runtime.

//   initial #36 state = p.status();
// CHECK-LABEL: llvm.func @__talos_direct_fragment_3_{{[0-9]+}}.__talos_execute.checkpoint(
// CHECK-NOT: llvm.func
// CHECK: llvm.call @talos_rt_v1_scheduler_execute_aot_actor(
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @__talos_direct_fragment_3_{{[0-9]+}}.__talos_execute(
// CHECK-NOT: llvm.func
// CHECK: llvm.mlir.addressof @__talos_eval_checkpoint_callback_v1
// CHECK: llvm.return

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
    simulation.code_unit.decl 5 in 0 initial hierarchy "finished_initial.read"
    simulation.storage.decl 2 in 0 : !simulation.process design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i4 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %n = simulation.context.storage %ctx[1] : !simulation.ref<i4>
      %p = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.process>
      %state = simulation.context.storage %ctx[3] : !simulation.ref<i32>
      %a = simulation.spawn @clock(%ctx, %clock) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %b = simulation.spawn @count(%ctx, %clock, %n) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i4> -> !simulation.process
      %c = simulation.spawn @once(%ctx, %n, %p) : !simulation.context, !simulation.ref<i4>, !simulation.ref<!simulation.process> -> !simulation.process
      %d = simulation.spawn @read(%ctx, %p, %state) : !simulation.context, !simulation.ref<!simulation.process>, !simulation.ref<i32> -> !simulation.process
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
        %p: !simulation.ref<!simulation.process> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %p : !simulation.process, !simulation.ref<!simulation.process>
      simulation.suspend.change %n to ^resume
          <{site = #schedule.continuation<id = 3>}> : !simulation.ref<i4>
    ^resume:
      simulation.return
    }
    simulation.func @read(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %p: !simulation.ref<!simulation.process> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %state: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %delay = simulation.time.constant 36
      simulation.suspend.delay %delay to ^sample
          <{site = #schedule.continuation<id = 4>, timing = #schedule.timing_site<id = 1, kind = calendar>}>
    ^sample:
      %h = simulation.ref.load %p : !simulation.ref<!simulation.process> -> !simulation.process
      %s = simulation.process.status %h
      simulation.ref.store %s to %state : i32, !simulation.ref<i32>
      simulation.return
    }
  }
}

// -----

//   initial begin #36 p.await(); state = 1; end
// CHECK-LABEL: llvm.func @__talos_direct_fragment_3_{{[0-9]+}}.__talos_execute.checkpoint(
// CHECK-NOT: llvm.func
// CHECK: llvm.call @talos_rt_v1_scheduler_execute_aot_actor(
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @__talos_direct_fragment_3_{{[0-9]+}}.__talos_execute(
// CHECK-NOT: llvm.func
// CHECK: llvm.mlir.addressof @__talos_eval_checkpoint_callback_v1
// CHECK: llvm.return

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
    simulation.code_unit.decl 5 in 0 initial hierarchy "finished_initial.read"
    simulation.storage.decl 2 in 0 : !simulation.process design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i4 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %n = simulation.context.storage %ctx[1] : !simulation.ref<i4>
      %p = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.process>
      %state = simulation.context.storage %ctx[3] : !simulation.ref<i32>
      %a = simulation.spawn @clock(%ctx, %clock) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %b = simulation.spawn @count(%ctx, %clock, %n) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i4> -> !simulation.process
      %c = simulation.spawn @once(%ctx, %n, %p) : !simulation.context, !simulation.ref<i4>, !simulation.ref<!simulation.process> -> !simulation.process
      %d = simulation.spawn @read(%ctx, %p, %state) : !simulation.context, !simulation.ref<!simulation.process>, !simulation.ref<i32> -> !simulation.process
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
        %p: !simulation.ref<!simulation.process> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %p : !simulation.process, !simulation.ref<!simulation.process>
      simulation.suspend.change %n to ^resume
          <{site = #schedule.continuation<id = 3>}> : !simulation.ref<i4>
    ^resume:
      simulation.return
    }
    simulation.func @read(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %p: !simulation.ref<!simulation.process> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %state: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %delay = simulation.time.constant 36
      simulation.suspend.delay %delay to ^sample
          <{site = #schedule.continuation<id = 4>, timing = #schedule.timing_site<id = 1, kind = calendar>}>
    ^sample:
      %h = simulation.ref.load %p : !simulation.ref<!simulation.process> -> !simulation.process
      simulation.suspend.await %h to ^joined
    ^joined:
      %s = arith.constant 1 : i32
      simulation.ref.store %s to %state : i32, !simulation.ref<i32>
      simulation.return
    }
  }
}

// -----

// Nothing asks for the state of a process, so generated code ends it alone.
// CHECK-LABEL: llvm.func @__talos_direct_fragment_3_{{[0-9]+}}.__talos_execute(
// CHECK-NOT: __talos_eval_checkpoint_callback_v1
// CHECK: llvm.call @once.__talos_eval_body_0
// CHECK-NOT: __talos_eval_checkpoint_callback_v1
// CHECK: llvm.return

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
    simulation.code_unit.decl 5 in 0 initial hierarchy "finished_initial.read"
    simulation.storage.decl 2 in 0 : !simulation.process design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i4 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %n = simulation.context.storage %ctx[1] : !simulation.ref<i4>
      %p = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.process>
      %state = simulation.context.storage %ctx[3] : !simulation.ref<i32>
      %a = simulation.spawn @clock(%ctx, %clock) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %b = simulation.spawn @count(%ctx, %clock, %n) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i4> -> !simulation.process
      %c = simulation.spawn @once(%ctx, %n, %p) : !simulation.context, !simulation.ref<i4>, !simulation.ref<!simulation.process> -> !simulation.process
      %d = simulation.spawn @read(%ctx, %p, %state) : !simulation.context, !simulation.ref<!simulation.process>, !simulation.ref<i32> -> !simulation.process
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
        %p: !simulation.ref<!simulation.process> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %self = simulation.process.current
      simulation.ref.store %self to %p : !simulation.process, !simulation.ref<!simulation.process>
      simulation.suspend.change %n to ^resume
          <{site = #schedule.continuation<id = 3>}> : !simulation.ref<i4>
    ^resume:
      simulation.return
    }
    simulation.func @read(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %p: !simulation.ref<!simulation.process> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %state: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %delay = simulation.time.constant 36
      simulation.suspend.delay %delay to ^sample
          <{site = #schedule.continuation<id = 4>, timing = #schedule.timing_site<id = 1, kind = calendar>}>
    ^sample:
      %h = simulation.ref.load %p : !simulation.ref<!simulation.process> -> !simulation.process
      %s = arith.constant 0 : i32
      simulation.ref.store %s to %state : i32, !simulation.ref<i32>
      simulation.return
    }
  }
}
