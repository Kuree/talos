// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// IEEE 1800-2023 4.5, 10.4.2: outside EvalRuntimeCalendar, two-state eval
// bodies defer dirty-summary maintenance (and reuse compact metadata for
// certified scalar roots), generated scalar commits do not clear DirtySummary,
// and __talos_eval_export_nba_metadata_v1 publishes summary bits at runtime
// boundaries.

// CHECK-LABEL: module @compact_two_state
// CHECK: llvm.mlir.global internal constant @__talos_aot_schedule_plan_v1()
// CHECK: %[[COMPLETE:.+]] = llvm.mlir.addressof @__talos_eval_export_nba_metadata_v1
// CHECK-NEXT: llvm.insertvalue %[[COMPLETE]], %{{.+}}[43]
// CHECK-LABEL: llvm.func @update.__talos_eval_body_0(
// CHECK: %[[ACC:.*]] = llvm.mlir.addressof @__talos_aot_nba_accumulator_0
// CHECK: %[[VALUE:.*]] = llvm.getelementptr %[[ACC]][0]
// CHECK: llvm.store {{.*}}, %[[VALUE]]
// CHECK-NOT: llvm.getelementptr %[[ACC]][32]
// CHECK-NOT: llvm.getelementptr %[[ACC]][64]
// CHECK-NOT: llvm.getelementptr %[[ACC]][68]
// CHECK: llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// CHECK-NOT: llvm.mlir.addressof @__talos_aot_nba_dirty_summary_v1
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @__talos_aot_static_nba_commit_v1(
// CHECK-NOT: llvm.mlir.addressof @__talos_aot_nba_dirty_summary_v1
// CHECK: llvm.return
// CHECK-LABEL: llvm.func internal @__talos_eval_export_nba_metadata_v1()
// CHECK-SAME: passthrough = ["noinline", "cold"]
// CHECK: llvm.mlir.addressof @__talos_aot_nba_dirty_summary_v1
// CHECK: llvm.return

module @compact_two_state attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.two_state,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @compact_two_state_design {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "update"
    simulation.code_unit.decl 4 in 0 always hierarchy "watcher"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i64 design

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %q = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %c = simulation.spawn @clock(%ctx, %clk) :
          !simulation.context, !simulation.ref<i1> -> !simulation.process
      %u = simulation.spawn @update(%ctx, %clk, %q) :
          !simulation.context, !simulation.ref<i1>, !simulation.ref<i8>
          -> !simulation.process
      %w = simulation.spawn @watcher(%ctx, %q) :
          !simulation.context, !simulation.ref<i8> -> !simulation.process
      simulation.return
    }

    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<i1>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 3
      simulation.suspend.delay %delay to ^toggle
          <{site = #schedule.continuation<id = 1>,
           timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<i1> -> i1
      %one = arith.constant true
      %new = arith.xori %old, %one : i1
      simulation.ref.store %new to %clk : i1, !simulation.ref<i1>
      cf.br ^wait
    }

    simulation.func @update(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<i1>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %q: !simulation.ref<i8>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^step
          <{site = #schedule.continuation<id = 2>}> : !simulation.ref<i1>
    ^step:
      %cur = simulation.ref.load %q : !simulation.ref<i8> -> i8
      %inc = arith.constant 1 : i8
      %next = arith.addi %cur, %inc : i8
      simulation.nba.enqueue %next to %q : (i8, !simulation.ref<i8>) -> ()
      cf.br ^wait
    }

    simulation.func @watcher(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<i8>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %q to ^resume
          <{site = #schedule.continuation<id = 3>}> : !simulation.ref<i8>
    ^resume:
      cf.br ^wait
    }
  }
}

// -----

// With an unmapped delayed NBA sibling (hasUnmappedEnqueue), compact staging
// is disabled, yet generated eval bodies still defer DirtySummary writes and
// scalar commits do not clear DirtySummary. Export publishes only the summary
// bits without shadow globals or a normal-return guard.
// CHECK-LABEL: module @summary_only_two_state
// CHECK-NOT: @__talos_eval_nba_exported_roots_v1
// CHECK-NOT: @__talos_eval_nba_exported_live_v1
// CHECK: llvm.mlir.global internal constant @__talos_aot_schedule_plan_v1()
// CHECK: %[[COMPLETE2:.+]] = llvm.mlir.addressof @__talos_eval_export_nba_metadata_v1
// CHECK-NEXT: llvm.insertvalue %[[COMPLETE2]], %{{.+}}[43]
// CHECK-LABEL: llvm.func @update.__talos_eval_body_0(
// CHECK: %[[ACC2:.*]] = llvm.mlir.addressof @__talos_aot_nba_accumulator_0
// CHECK: llvm.getelementptr %[[ACC2]][32]
// CHECK: llvm.getelementptr %[[ACC2]][64]
// CHECK: llvm.getelementptr %[[ACC2]][68]
// CHECK: llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// CHECK-NOT: llvm.mlir.addressof @__talos_aot_nba_dirty_summary_v1
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @__talos_aot_static_nba_commit_v1(
// CHECK-NOT: llvm.mlir.addressof @__talos_aot_nba_dirty_summary_v1
// CHECK: llvm.return
// CHECK-LABEL: llvm.func internal @__talos_eval_export_nba_metadata_v1()
// CHECK-SAME: passthrough = ["noinline", "cold"]
// CHECK: llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// CHECK: llvm.mlir.addressof @__talos_aot_nba_dirty_summary_v1
// CHECK: llvm.return
// CHECK-NOT: llvm.func internal @__talos_eval_export_nba_metadata_on_return_v1

module @summary_only_two_state attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.two_state,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @summary_only_two_state_design {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "update"
    simulation.code_unit.decl 4 in 0 always hierarchy "watcher"
    simulation.code_unit.decl 5 in 0 initial hierarchy "delayed_tb"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i64 design

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %q = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %tb = simulation.context.storage %ctx[2] : !simulation.ref<i8>
      %c = simulation.spawn @clock(%ctx, %clk) :
          !simulation.context, !simulation.ref<i1> -> !simulation.process
      %u = simulation.spawn @update(%ctx, %clk, %q) :
          !simulation.context, !simulation.ref<i1>, !simulation.ref<i8>
          -> !simulation.process
      %w = simulation.spawn @watcher(%ctx, %q) :
          !simulation.context, !simulation.ref<i8> -> !simulation.process
      %t = simulation.spawn @delayed_tb(%ctx, %tb) :
          !simulation.context, !simulation.ref<i8> -> !simulation.process
      simulation.return
    }

    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<i1>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 3
      simulation.suspend.delay %delay to ^toggle
          <{site = #schedule.continuation<id = 1>,
           timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<i1> -> i1
      %one = arith.constant true
      %new = arith.xori %old, %one : i1
      simulation.ref.store %new to %clk : i1, !simulation.ref<i1>
      cf.br ^wait
    }

    simulation.func @update(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<i1>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %q: !simulation.ref<i8>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^step
          <{site = #schedule.continuation<id = 2>}> : !simulation.ref<i1>
    ^step:
      %cur = simulation.ref.load %q : !simulation.ref<i8> -> i8
      %inc = arith.constant 1 : i8
      %next = arith.addi %cur, %inc : i8
      simulation.nba.enqueue %next to %q : (i8, !simulation.ref<i8>) -> ()
      cf.br ^wait
    }

    simulation.func @watcher(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<i8>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %q to ^resume
          <{site = #schedule.continuation<id = 3>}> : !simulation.ref<i8>
    ^resume:
      cf.br ^wait
    }

    simulation.func @delayed_tb(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %tb: !simulation.ref<i8>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %z = simulation.time.constant 0
      simulation.suspend.delay %z to ^after
          <{site = #schedule.continuation<id = 4>}>
    ^after:
      %val = arith.constant 7 : i8
      %d = simulation.time.constant 1
      simulation.nba.enqueue %val to %tb after %d : (i8, !simulation.ref<i8>, !simulation.time) -> ()
      simulation.return
    }
  }
}

// -----

// With >= 8 scalar roots in a non-fully-static design, the scalar NBA commit
// takes the table-driven loop form (emitScalarNBACommitLoop) and also omits
// DirtySummary clearing while deferring summary updates to export.
// CHECK-LABEL: module @loop_commit_two_state
// CHECK: @__talos_eval_nba_commit_accumulators_v1
// CHECK-LABEL: llvm.func @__talos_aot_static_nba_commit_v1(
// CHECK-NOT: llvm.mlir.addressof @__talos_aot_nba_dirty_summary_v1
// CHECK: llvm.return
// CHECK-LABEL: llvm.func internal @__talos_eval_export_nba_metadata_v1()
// CHECK: llvm.mlir.addressof @__talos_aot_nba_dirty_summary_v1
// CHECK: llvm.return

module @loop_commit_two_state attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.two_state,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @loop_commit_two_state_design {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "update"
    simulation.code_unit.decl 4 in 0 always hierarchy "watcher"
    simulation.code_unit.decl 5 in 0 initial hierarchy "delayed_tb"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.storage.decl 4 in 0 : i8 design
    simulation.storage.decl 5 in 0 : i8 design
    simulation.storage.decl 6 in 0 : i8 design
    simulation.storage.decl 7 in 0 : i8 design
    simulation.storage.decl 8 in 0 : i8 design
    simulation.storage.decl 9 in 0 : i8 design
    simulation.storage.decl 10 in 0 : i8 design
    simulation.storage.decl 11 in 0 : i8 design
    simulation.storage.decl 12 in 0 : i8 design
    simulation.storage.decl 13 in 0 : i8 design
    simulation.storage.decl 14 in 0 : i8 design
    simulation.storage.decl 15 in 0 : i8 design
    simulation.storage.decl 16 in 0 : i8 design
    simulation.storage.decl 17 in 0 : i8 design
    simulation.storage.decl 18 in 0 : i64 design

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %q0 = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %tb = simulation.context.storage %ctx[17] : !simulation.ref<i8>
      %c = simulation.spawn @clock(%ctx, %clk) :
          !simulation.context, !simulation.ref<i1> -> !simulation.process
      %u = simulation.spawn @update(%ctx, %clk) :
          !simulation.context, !simulation.ref<i1> -> !simulation.process
      %w = simulation.spawn @watcher(%ctx, %q0) :
          !simulation.context, !simulation.ref<i8> -> !simulation.process
      %t = simulation.spawn @delayed_tb(%ctx, %tb) :
          !simulation.context, !simulation.ref<i8> -> !simulation.process
      simulation.return
    }

    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<i1>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 3
      simulation.suspend.delay %delay to ^toggle
          <{site = #schedule.continuation<id = 1>,
           timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<i1> -> i1
      %one = arith.constant true
      %new = arith.xori %old, %one : i1
      simulation.ref.store %new to %clk : i1, !simulation.ref<i1>
      cf.br ^wait
    }

    simulation.func @update(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<i1>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^step
          <{site = #schedule.continuation<id = 2>}> : !simulation.ref<i1>
    ^step:
      %inc = arith.constant 1 : i8
      %q1 = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %v1 = simulation.ref.load %q1 : !simulation.ref<i8> -> i8
      %n1 = arith.addi %v1, %inc : i8
      simulation.nba.enqueue %n1 to %q1 : (i8, !simulation.ref<i8>) -> ()
      %q2 = simulation.context.storage %ctx[2] : !simulation.ref<i8>
      %v2 = simulation.ref.load %q2 : !simulation.ref<i8> -> i8
      %n2 = arith.addi %v2, %inc : i8
      simulation.nba.enqueue %n2 to %q2 : (i8, !simulation.ref<i8>) -> ()
      %q3 = simulation.context.storage %ctx[3] : !simulation.ref<i8>
      %v3 = simulation.ref.load %q3 : !simulation.ref<i8> -> i8
      %n3 = arith.addi %v3, %inc : i8
      simulation.nba.enqueue %n3 to %q3 : (i8, !simulation.ref<i8>) -> ()
      %q4 = simulation.context.storage %ctx[4] : !simulation.ref<i8>
      %v4 = simulation.ref.load %q4 : !simulation.ref<i8> -> i8
      %n4 = arith.addi %v4, %inc : i8
      simulation.nba.enqueue %n4 to %q4 : (i8, !simulation.ref<i8>) -> ()
      %q5 = simulation.context.storage %ctx[5] : !simulation.ref<i8>
      %v5 = simulation.ref.load %q5 : !simulation.ref<i8> -> i8
      %n5 = arith.addi %v5, %inc : i8
      simulation.nba.enqueue %n5 to %q5 : (i8, !simulation.ref<i8>) -> ()
      %q6 = simulation.context.storage %ctx[6] : !simulation.ref<i8>
      %v6 = simulation.ref.load %q6 : !simulation.ref<i8> -> i8
      %n6 = arith.addi %v6, %inc : i8
      simulation.nba.enqueue %n6 to %q6 : (i8, !simulation.ref<i8>) -> ()
      %q7 = simulation.context.storage %ctx[7] : !simulation.ref<i8>
      %v7 = simulation.ref.load %q7 : !simulation.ref<i8> -> i8
      %n7 = arith.addi %v7, %inc : i8
      simulation.nba.enqueue %n7 to %q7 : (i8, !simulation.ref<i8>) -> ()
      %q8 = simulation.context.storage %ctx[8] : !simulation.ref<i8>
      %v8 = simulation.ref.load %q8 : !simulation.ref<i8> -> i8
      %n8 = arith.addi %v8, %inc : i8
      simulation.nba.enqueue %n8 to %q8 : (i8, !simulation.ref<i8>) -> ()
      %q9 = simulation.context.storage %ctx[9] : !simulation.ref<i8>
      %v9 = simulation.ref.load %q9 : !simulation.ref<i8> -> i8
      %n9 = arith.addi %v9, %inc : i8
      simulation.nba.enqueue %n9 to %q9 : (i8, !simulation.ref<i8>) -> ()
      %q10 = simulation.context.storage %ctx[10] : !simulation.ref<i8>
      %v10 = simulation.ref.load %q10 : !simulation.ref<i8> -> i8
      %n10 = arith.addi %v10, %inc : i8
      simulation.nba.enqueue %n10 to %q10 : (i8, !simulation.ref<i8>) -> ()
      %q11 = simulation.context.storage %ctx[11] : !simulation.ref<i8>
      %v11 = simulation.ref.load %q11 : !simulation.ref<i8> -> i8
      %n11 = arith.addi %v11, %inc : i8
      simulation.nba.enqueue %n11 to %q11 : (i8, !simulation.ref<i8>) -> ()
      %q12 = simulation.context.storage %ctx[12] : !simulation.ref<i8>
      %v12 = simulation.ref.load %q12 : !simulation.ref<i8> -> i8
      %n12 = arith.addi %v12, %inc : i8
      simulation.nba.enqueue %n12 to %q12 : (i8, !simulation.ref<i8>) -> ()
      %q13 = simulation.context.storage %ctx[13] : !simulation.ref<i8>
      %v13 = simulation.ref.load %q13 : !simulation.ref<i8> -> i8
      %n13 = arith.addi %v13, %inc : i8
      simulation.nba.enqueue %n13 to %q13 : (i8, !simulation.ref<i8>) -> ()
      %q14 = simulation.context.storage %ctx[14] : !simulation.ref<i8>
      %v14 = simulation.ref.load %q14 : !simulation.ref<i8> -> i8
      %n14 = arith.addi %v14, %inc : i8
      simulation.nba.enqueue %n14 to %q14 : (i8, !simulation.ref<i8>) -> ()
      %q15 = simulation.context.storage %ctx[15] : !simulation.ref<i8>
      %v15 = simulation.ref.load %q15 : !simulation.ref<i8> -> i8
      %n15 = arith.addi %v15, %inc : i8
      simulation.nba.enqueue %n15 to %q15 : (i8, !simulation.ref<i8>) -> ()
      %q16 = simulation.context.storage %ctx[16] : !simulation.ref<i8>
      %v16 = simulation.ref.load %q16 : !simulation.ref<i8> -> i8
      %n16 = arith.addi %v16, %inc : i8
      simulation.nba.enqueue %n16 to %q16 : (i8, !simulation.ref<i8>) -> ()
      cf.br ^wait
    }

    simulation.func @watcher(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<i8>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %q to ^resume
          <{site = #schedule.continuation<id = 3>}> : !simulation.ref<i8>
    ^resume:
      cf.br ^wait
    }

    simulation.func @delayed_tb(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %tb: !simulation.ref<i8>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 17 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %z = simulation.time.constant 0
      simulation.suspend.delay %z to ^after
          <{site = #schedule.continuation<id = 4>}>
    ^after:
      %val = arith.constant 7 : i8
      %d = simulation.time.constant 1
      simulation.nba.enqueue %val to %tb after %d : (i8, !simulation.ref<i8>, !simulation.time) -> ()
      simulation.return
    }
  }
}
