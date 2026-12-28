// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep))' -o %t.mlir
// RUN: talos-opt %t.mlir --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --implicit-check-not=vpi_capture_nba_commit --implicit-check-not=nba_record_boundary

// IEEE 1800-2023 9.4.2, 10.4.2: @watch, a program process that the runtime
// runs, can begin its wait in the middle of a time slot, after @update staged
// its NBA updates. The generated barrier wakes only generated readers, so that
// without VPI too the coordinator's NBA cut takes the answer
// TALOS_RT_RUNTIME_WORK_PUBLISH (2) to an entry of the barrier that sets a flag,
// with which the barrier publishes each queued record to the runtime.

!words = !simulation.unpacked_array<0 : 31 x !simulation.logic<32>>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @eval_nba_publishing_wait {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer
        hierarchy "eval_nba_publishing_wait.root"
    simulation.code_unit.decl 2 in 0 always
        hierarchy "eval_nba_publishing_wait.clock"
    simulation.code_unit.decl 3 in 0 always
        hierarchy "eval_nba_publishing_wait.update"
    simulation.code_unit.decl 4 in 0 initial
        hierarchy "eval_nba_publishing_wait.watch"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !words design
    simulation.storage.decl 2 in 0 : !simulation.logic<64> design

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] :
          !simulation.ref<!simulation.logic<1>>
      %data = simulation.context.storage %ctx[1] :
          !simulation.ref<!words>
      %index = simulation.context.storage %ctx[2] :
          !simulation.ref<!simulation.logic<64>>
      %c = simulation.spawn @clock(%ctx, %clock) :
          !simulation.context, !simulation.ref<!simulation.logic<1>>
          -> !simulation.process
      %p = simulation.spawn @update(%ctx, %clock, %data, %index) :
          !simulation.context, !simulation.ref<!simulation.logic<1>>,
          !simulation.ref<!words>,
          !simulation.ref<!simulation.logic<64>> -> !simulation.process
      %w = simulation.spawn @watch(%ctx, %data) :
          !simulation.context, !simulation.ref<!words> -> !simulation.process
      simulation.return
    }

    simulation.func @watch(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %data: !simulation.ref<!words>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64, domain = 1 : i32,
          home_region = 10 : i32}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %data to ^wait
          <{site = #schedule.continuation<id = 3>}> :
          !simulation.ref<!words>
    }

    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<!simulation.logic<1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
          <{site = #schedule.continuation<id = 1>,
           timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clock :
          !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %new = simulation.logic.unary bit_not %old :
          (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %new to %clock : !simulation.logic<1>,
          !simulation.ref<!simulation.logic<1>>
      cf.br ^wait
    }

    simulation.func @update(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<!simulation.logic<1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %data: !simulation.ref<!words>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64},
        %index: !simulation.ref<!simulation.logic<64>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clock to ^resume
          <{site = #schedule.continuation<id = 2>}> :
          !simulation.ref<!simulation.logic<1>>
    ^resume:
      %low = simulation.ref.load %index :
          !simulation.ref<!simulation.logic<64>> -> !simulation.logic<64>
      %element = simulation.ref.array_element %data[%low] :
          (!simulation.ref<!words>, !simulation.logic<64>) ->
          !simulation.ref<!simulation.logic<32>>
      %lo = simulation.ref.extract %element from 0 :
          !simulation.ref<!simulation.logic<32>> -> !simulation.ref<!simulation.logic<8>>
      %hi = simulation.ref.extract %element from 4 :
          !simulation.ref<!simulation.logic<32>> -> !simulation.ref<!simulation.logic<8>>
      %value = simulation.logic.constant 85 : i8, 0 : i8 : !simulation.logic<8>
      simulation.nba.enqueue %value to %lo :
          (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      simulation.nba.enqueue %value to %hi :
          (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      cf.br ^wait
    }
  }
}

// CHECK-LABEL: llvm.func internal @__talos_aot_static_nba_commit_publishing_v1(
// CHECK-SAME: passthrough = ["noinline", "cold"]
// CHECK: llvm.mlir.addressof @__talos_eval_nba_publishing_v1
// CHECK: llvm.call @__talos_aot_static_nba_commit_v1(%arg0, %arg1, %arg2, %arg3)

// CHECK-LABEL: llvm.func @__talos_eval_dispatch_v1(
// CHECK: %[[ANSWER:.*]] = llvm.call @talos_rt_v1_scheduler_runtime_work_pending(%arg1, %{{.*}})
// CHECK-NEXT: %[[NONE:.*]] = llvm.mlir.constant(0 : i32) : i32
// CHECK-NEXT: %[[ANY:.*]] = llvm.icmp "ne" %[[ANSWER]], %[[NONE]] : i32
// CHECK-NEXT: llvm.cond_br %[[ANY]], ^[[NONZERO:bb[0-9]+]], ^{{bb[0-9]+}}
// CHECK: ^[[NONZERO]]:
// CHECK-NEXT: %[[PUBLISH:.*]] = llvm.mlir.constant(2 : i32) : i32
// CHECK-NEXT: %[[IS:.*]] = llvm.icmp "eq" %[[ANSWER]], %[[PUBLISH]] : i32
// CHECK-NEXT: llvm.cond_br %[[IS]], ^[[COPY:bb[0-9]+]], ^{{bb[0-9]+}}
// CHECK: ^[[COPY]]:
// CHECK: %[[STATUS:.*]] = llvm.call @__talos_aot_static_nba_commit_publishing_v1(%arg0, %arg1, %{{.*}}, %{{.*}})
// CHECK: llvm.call @talos_rt_v1_scheduler_publish_nba_commit(%arg1, %{{.*}}) : (!llvm.ptr, i32) -> i32

// The ordinary barrier publishes nothing.
// CHECK-LABEL: llvm.func @__talos_aot_static_nba_commit_v1(
// CHECK-NOT: publish_nba_commit
// CHECK: llvm.return

// With the flag the drain publishes before each record and after the last, and
// names the record that comes next.
// CHECK-LABEL: llvm.func internal @__talos_aot_ordered_nba_drain_v1(
// CHECK: %[[SIZE:.*]] = llvm.getelementptr %{{.*}}[0, 1] : (!llvm.ptr) -> !llvm.ptr, !llvm.struct<(ptr, i32, i32, i32)>
// CHECK-NEXT: %[[FLAG:.*]] = llvm.mlir.addressof @__talos_eval_nba_publishing_v1
// CHECK-NEXT: %[[BYTE:.*]] = llvm.load %[[FLAG]]
// CHECK: llvm.cond_br %{{.*}}, ^[[TAKE:bb[0-9]+]], ^{{bb[0-9]+}}
// CHECK-NEXT: ^[[TAKE]]:
// CHECK-NEXT: %[[DONE:.*]] = llvm.call @talos_rt_v1_scheduler_publish_nba_commit(%arg0, %[[NEXT:.*]]) : (!llvm.ptr, i32) -> i32
// CHECK: %[[COUNT:.*]] = llvm.load %[[SIZE]]
// CHECK-NEXT: llvm.icmp "ult" %[[NEXT]], %[[COUNT]]
