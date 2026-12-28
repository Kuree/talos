// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep))' -o %t.read.mlir
// RUN: talos-opt %t.read.mlir --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=READ --implicit-check-not=nba_record_boundary
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep))' -o %t.off.mlir
// RUN: talos-opt %t.off.mlir --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=OFF --implicit-check-not=publishing_v --implicit-check-not=capture_nba_commit --implicit-check-not=nba_record_boundary

// IEEE 1800-2023 38.36.1 (lrm-2023.txt:74046) and 10.4.2: a VPI value-change
// watch first registered in a time slot after the owner below staged its NBA
// updates receives each change those updates make, in order. Under --vpi=read
// the coordinator's NBA cut takes the runtime's answer
// TALOS_RT_RUNTIME_WORK_PUBLISH (2) to an entry of the four-state barrier that
// captures before each queued record and once after the barrier. A flag that the
// entry sets selects the captures; --vpi=off emits neither the entry nor the
// tests.

!words = !simulation.unpacked_array<0 : 31 x !simulation.logic<32>>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @eval_nba_publishing_commit {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer
        hierarchy "eval_nba_publishing_commit.root"
    simulation.code_unit.decl 2 in 0 always
        hierarchy "eval_nba_publishing_commit.clock"
    simulation.code_unit.decl 3 in 0 always
        hierarchy "eval_nba_publishing_commit.update"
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
      simulation.return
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

// The entry sets the flag for the duration of the call, whatever it returns.
// READ-LABEL: llvm.func internal @__talos_aot_static_nba_commit_publishing_v1(
// READ-SAME: passthrough = ["noinline", "cold"]
// READ-NEXT: %[[SET:.*]] = llvm.mlir.constant(1 : i8) : i8
// READ-NEXT: %[[FLAG:.*]] = llvm.mlir.addressof @__talos_eval_nba_publishing_v1
// READ-NEXT: llvm.store %[[SET]], %[[FLAG]]
// READ-NEXT: %[[RESULT:.*]] = llvm.call @__talos_aot_static_nba_commit_v1(%arg0, %arg1, %arg2, %arg3)
// READ-NEXT: %[[CLEAR:.*]] = llvm.mlir.constant(0 : i8) : i8
// READ-NEXT: %[[FLAG_AGAIN:.*]] = llvm.mlir.addressof @__talos_eval_nba_publishing_v1
// READ-NEXT: llvm.store %[[CLEAR]], %[[FLAG_AGAIN]]
// READ-NEXT: llvm.return %[[RESULT]] : i32

// The NBA cut, the coordinator's only runtime query here, proceeds on 0,
// tests for PUBLISH on any other answer, and yields otherwise.
// READ-LABEL: llvm.func @__talos_eval_dispatch_v1(
// READ: %[[ANSWER:.*]] = llvm.call @talos_rt_v1_scheduler_runtime_work_pending(%arg1, %{{.*}})
// READ-NEXT: %[[NONE:.*]] = llvm.mlir.constant(0 : i32) : i32
// READ-NEXT: %[[ANY:.*]] = llvm.icmp "ne" %[[ANSWER]], %[[NONE]] : i32
// READ-NEXT: llvm.cond_br %[[ANY]], ^[[NONZERO:bb[0-9]+]], ^{{bb[0-9]+}}
// READ: ^[[NONZERO]]:
// READ-NEXT: %[[PUBLISH:.*]] = llvm.mlir.constant(2 : i32) : i32
// READ-NEXT: %[[IS:.*]] = llvm.icmp "eq" %[[ANSWER]], %[[PUBLISH]] : i32
// READ-NEXT: llvm.cond_br %[[IS]], ^[[COPY:bb[0-9]+]], ^{{bb[0-9]+}}
// READ: ^[[COPY]]:
// READ: %[[STATUS:.*]] = llvm.call @__talos_aot_static_nba_commit_publishing_v1(%arg0, %arg1, %{{.*}}, %{{.*}})
// READ-NEXT: %[[OK:.*]] = llvm.mlir.constant(0 : i32) : i32
// READ-NEXT: %[[DONE:.*]] = llvm.icmp "eq" %[[STATUS]], %[[OK]] : i32
// READ-NEXT: llvm.cond_br %[[DONE]], ^[[FINAL:bb[0-9]+]], ^[[JOIN:bb[0-9]+]](%[[STATUS]] : i32)
// READ: ^[[FINAL]]:
// READ-NEXT: %[[LAST:.*]] = llvm.mlir.constant(1 : i32) : i32
// READ-NEXT: %[[NONEXT:.*]] = llvm.mlir.constant(-1 : i32) : i32
// READ-NEXT: %[[CAPTURED:.*]] = llvm.call @talos_rt_v1_vpi_capture_nba_commit(%arg1, %[[LAST]], %[[NONEXT]]) : (!llvm.ptr, i32, i32) -> i32
// READ-NEXT: llvm.br ^[[JOIN]](%[[CAPTURED]] : i32)

// The barrier itself captures nothing. With the flag it enters the drain also
// for an empty queue, since the drain captures once after the last record.
// READ-LABEL: llvm.func @__talos_aot_static_nba_commit_v1(
// READ-NOT: capture_nba_commit
// READ: %[[QUEUED:.*]] = llvm.icmp "ne"
// READ-NEXT: %[[MODE:.*]] = llvm.mlir.addressof @__talos_eval_nba_publishing_v1
// READ-NEXT: %[[MODE_BYTE:.*]] = llvm.load %[[MODE]]
// READ-NEXT: %[[UNSET:.*]] = llvm.mlir.constant(0 : i8) : i8
// READ-NEXT: %[[PUBLISHING:.*]] = llvm.icmp "ne" %[[MODE_BYTE]], %[[UNSET]] : i8
// READ-NEXT: %[[ENTER:.*]] = llvm.or %[[QUEUED]], %[[PUBLISHING]] : i1
// READ-NEXT: llvm.cond_br %[[ENTER]], ^[[DRAIN:bb[0-9]+]], ^{{bb[0-9]+}}
// READ: ^[[DRAIN]]:
// READ: llvm.call @__talos_aot_ordered_nba_drain_v1(
// READ: llvm.return

// The two-state barrier runs only without a client, and does not test the flag.
// READ-LABEL: llvm.func internal @__talos_aot_static_nba_commit_two_state_fast_v1(
// READ-NOT: @__talos_eval_nba_publishing_v1
// READ: {{^  }}llvm.func

// The drain captures where it loads the queue size: before each record and
// after the last. A failed capture returns its status at once.
// READ-LABEL: llvm.func internal @__talos_aot_ordered_nba_drain_v1(
// READ: %[[SIZE:.*]] = llvm.getelementptr %{{.*}}[0, 1] : (!llvm.ptr) -> !llvm.ptr, !llvm.struct<(ptr, i32, i32, i32)>
// READ-NEXT: %[[DRAIN_FLAG:.*]] = llvm.mlir.addressof @__talos_eval_nba_publishing_v1
// READ-NEXT: %[[DRAIN_BYTE:.*]] = llvm.load %[[DRAIN_FLAG]]
// READ-NEXT: %[[DRAIN_UNSET:.*]] = llvm.mlir.constant(0 : i8) : i8
// READ-NEXT: %[[CAPTURES:.*]] = llvm.icmp "ne" %[[DRAIN_BYTE]], %[[DRAIN_UNSET]] : i8
// READ-NEXT: llvm.cond_br %[[CAPTURES]], ^[[TAKE:bb[0-9]+]], ^[[LOAD:bb[0-9]+]]
// READ-NEXT: ^[[TAKE]]:
// READ-NEXT: %[[BEFORE:.*]] = llvm.mlir.constant(0 : i32) : i32
// READ-NEXT: %[[CAPTURE:.*]] = llvm.call @talos_rt_v1_vpi_capture_nba_commit(%arg0, %[[BEFORE]], %{{.*}}) : (!llvm.ptr, i32, i32) -> i32
// READ-NEXT: %[[CLEAN:.*]] = llvm.mlir.constant(0 : i32) : i32
// READ-NEXT: %[[KEEP:.*]] = llvm.icmp "eq" %[[CAPTURE]], %[[CLEAN]] : i32
// READ-NEXT: llvm.cond_br %[[KEEP]], ^[[LOAD]], ^[[STOP:bb[0-9]+]]
// READ-NEXT: ^[[STOP]]:
// READ-NEXT: llvm.return %[[CAPTURE]] : i32
// READ-NEXT: ^[[LOAD]]:
// READ-NEXT: llvm.load %[[SIZE]]

// OFF-LABEL: llvm.func @__talos_eval_dispatch_v1(
// OFF: llvm.call @talos_rt_v1_scheduler_runtime_work_pending
