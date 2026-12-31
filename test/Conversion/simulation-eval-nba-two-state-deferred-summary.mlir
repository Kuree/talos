// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// IEEE 1800-2023 4.5, 10.4.2: outside EvalRuntimeCalendar, two-state eval
// bodies defer dirty-summary maintenance (and reuse compact metadata for
// certified scalar roots), generated scalar commits do not clear DirtySummary,
// and __talos_eval_export_nba_metadata_v1 publishes summary bits at boundaries.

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
!c = !simulation.context
!p = !simulation.process
!r1 = !simulation.ref<i1>
!r8 = !simulation.ref<i8>
module @compact_two_state attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", native.two_state, schedule.native_scheduler = 3 : i32} {
  simulation.design @d1 {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "c"
    simulation.code_unit.decl 3 in 0 always hierarchy "u"
    simulation.code_unit.decl 4 in 0 always hierarchy "w"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i64 design
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %c[0] : !r1
      %q = simulation.context.storage %c[1] : !r8
      %p0 = simulation.spawn @clock(%c, %clk) : !c, !r1 -> !p
      %p1 = simulation.spawn @update(%c, %clk, %q) : !c, !r1, !r8 -> !p
      %p2 = simulation.spawn @watcher(%c, %q) : !c, !r8 -> !p
      simulation.return
    }
    simulation.func @clock(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 3
      simulation.suspend.delay %d to ^t <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^t:
      %o = simulation.ref.load %clk : !r1 -> i1
      %k = arith.constant true
      %n = arith.xori %o, %k : i1
      simulation.ref.store %n to %clk : i1, !r1
      cf.br ^w
    }
    simulation.func @update(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %clk to ^s <{site = #schedule.continuation<id = 2>}> : !r1
    ^s:
      %v = simulation.ref.load %q : !r8 -> i8
      %k = arith.constant 1 : i8
      %n = arith.addi %v, %k : i8
      simulation.nba.enqueue %n to %q : (i8, !r8) -> ()
      cf.br ^w
    }
    simulation.func @watcher(%c: !c {simulation.capture_kind = 0 : i32}, %q: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.change %q to ^r <{site = #schedule.continuation<id = 3>}> : !r8
    ^r:
      cf.br ^w
    }
  }
}

// -----

// With an unmapped delayed NBA sibling (hasUnmappedEnqueue), compact staging
// is disabled, yet DirtySummary updates remain deferred without shadow globals.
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
!c = !simulation.context
!p = !simulation.process
!r1 = !simulation.ref<i1>
!r8 = !simulation.ref<i8>
module @summary_only_two_state attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", native.two_state, schedule.native_scheduler = 3 : i32} {
  simulation.design @d2 {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "c"
    simulation.code_unit.decl 3 in 0 always hierarchy "u"
    simulation.code_unit.decl 4 in 0 always hierarchy "w"
    simulation.code_unit.decl 5 in 0 initial hierarchy "d"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %c[0] : !r1
      %q = simulation.context.storage %c[1] : !r8
      %tb = simulation.context.storage %c[2] : !r8
      %p0 = simulation.spawn @clock(%c, %clk) : !c, !r1 -> !p
      %p1 = simulation.spawn @update(%c, %clk, %q) : !c, !r1, !r8 -> !p
      %p2 = simulation.spawn @watcher(%c, %q) : !c, !r8 -> !p
      %p3 = simulation.spawn @delayed_tb(%c, %tb) : !c, !r8 -> !p
      simulation.return
    }
    simulation.func @clock(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 3
      simulation.suspend.delay %d to ^t <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^t:
      %o = simulation.ref.load %clk : !r1 -> i1
      %k = arith.constant true
      %n = arith.xori %o, %k : i1
      simulation.ref.store %n to %clk : i1, !r1
      cf.br ^w
    }
    simulation.func @update(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %clk to ^s <{site = #schedule.continuation<id = 2>}> : !r1
    ^s:
      %v = simulation.ref.load %q : !r8 -> i8
      %k = arith.constant 1 : i8
      %n = arith.addi %v, %k : i8
      simulation.nba.enqueue %n to %q : (i8, !r8) -> ()
      cf.br ^w
    }
    simulation.func @watcher(%c: !c {simulation.capture_kind = 0 : i32}, %q: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.change %q to ^r <{site = #schedule.continuation<id = 3>}> : !r8
    ^r:
      cf.br ^w
    }
    simulation.func @delayed_tb(%c: !c {simulation.capture_kind = 0 : i32}, %tb: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %z = simulation.time.constant 0
      simulation.suspend.delay %z to ^a <{site = #schedule.continuation<id = 4>}>
    ^a:
      %v = arith.constant 7 : i8
      %d = simulation.time.constant 1
      simulation.nba.enqueue %v to %tb after %d : (i8, !r8, !simulation.time) -> ()
      simulation.return
    }
  }
}

// -----

// With >= 8 scalar roots in a non-fully-static design, scalar NBA commit takes
// the table-driven loop form while still deferring DirtySummary updates.
// CHECK-LABEL: module @loop_commit_two_state
// CHECK: @__talos_eval_nba_commit_accumulators_v1
// CHECK-LABEL: llvm.func @__talos_aot_static_nba_commit_v1(
// CHECK-NOT: llvm.mlir.addressof @__talos_aot_nba_dirty_summary_v1
// CHECK: llvm.return
// CHECK-LABEL: llvm.func internal @__talos_eval_export_nba_metadata_v1()
// CHECK: llvm.mlir.addressof @__talos_aot_nba_dirty_summary_v1
// CHECK: llvm.return
!c = !simulation.context
!p = !simulation.process
!r1 = !simulation.ref<i1>
!r8 = !simulation.ref<i8>
module @loop_commit_two_state attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", native.two_state, schedule.native_scheduler = 3 : i32} {
  simulation.design @d3 {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "c"
    simulation.code_unit.decl 3 in 0 always hierarchy "u"
    simulation.code_unit.decl 4 in 0 always hierarchy "w"
    simulation.code_unit.decl 5 in 0 initial hierarchy "d"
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
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %c[0] : !r1
      %q1 = simulation.context.storage %c[1] : !r8
      %tb = simulation.context.storage %c[17] : !r8
      %p0 = simulation.spawn @clock(%c, %clk) : !c, !r1 -> !p
      %p1 = simulation.spawn @update(%c, %clk) : !c, !r1 -> !p
      %p2 = simulation.spawn @watcher(%c, %q1) : !c, !r8 -> !p
      %p3 = simulation.spawn @delayed_tb(%c, %tb) : !c, !r8 -> !p
      simulation.return
    }
    simulation.func @clock(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 3
      simulation.suspend.delay %d to ^t <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^t:
      %o = simulation.ref.load %clk : !r1 -> i1
      %k = arith.constant true
      %n = arith.xori %o, %k : i1
      simulation.ref.store %n to %clk : i1, !r1
      cf.br ^w
    }
    simulation.func @update(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %clk to ^s <{site = #schedule.continuation<id = 2>}> : !r1
    ^s:
      %k = arith.constant 1 : i8
      %q1 = simulation.context.storage %c[1] : !r8
      %v1 = simulation.ref.load %q1 : !r8 -> i8
      %n = arith.addi %v1, %k : i8
      simulation.nba.enqueue %n to %q1 : (i8, !r8) -> ()
      %q2 = simulation.context.storage %c[2] : !r8
      simulation.nba.enqueue %n to %q2 : (i8, !r8) -> ()
      %q3 = simulation.context.storage %c[3] : !r8
      simulation.nba.enqueue %n to %q3 : (i8, !r8) -> ()
      %q4 = simulation.context.storage %c[4] : !r8
      simulation.nba.enqueue %n to %q4 : (i8, !r8) -> ()
      %q5 = simulation.context.storage %c[5] : !r8
      simulation.nba.enqueue %n to %q5 : (i8, !r8) -> ()
      %q6 = simulation.context.storage %c[6] : !r8
      simulation.nba.enqueue %n to %q6 : (i8, !r8) -> ()
      %q7 = simulation.context.storage %c[7] : !r8
      simulation.nba.enqueue %n to %q7 : (i8, !r8) -> ()
      %q8 = simulation.context.storage %c[8] : !r8
      simulation.nba.enqueue %n to %q8 : (i8, !r8) -> ()
      %q9 = simulation.context.storage %c[9] : !r8
      simulation.nba.enqueue %n to %q9 : (i8, !r8) -> ()
      %q10 = simulation.context.storage %c[10] : !r8
      simulation.nba.enqueue %n to %q10 : (i8, !r8) -> ()
      %q11 = simulation.context.storage %c[11] : !r8
      simulation.nba.enqueue %n to %q11 : (i8, !r8) -> ()
      %q12 = simulation.context.storage %c[12] : !r8
      simulation.nba.enqueue %n to %q12 : (i8, !r8) -> ()
      %q13 = simulation.context.storage %c[13] : !r8
      simulation.nba.enqueue %n to %q13 : (i8, !r8) -> ()
      %q14 = simulation.context.storage %c[14] : !r8
      simulation.nba.enqueue %n to %q14 : (i8, !r8) -> ()
      %q15 = simulation.context.storage %c[15] : !r8
      simulation.nba.enqueue %n to %q15 : (i8, !r8) -> ()
      %q16 = simulation.context.storage %c[16] : !r8
      simulation.nba.enqueue %n to %q16 : (i8, !r8) -> ()
      cf.br ^w
    }
    simulation.func @watcher(%c: !c {simulation.capture_kind = 0 : i32}, %q: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.change %q to ^r <{site = #schedule.continuation<id = 3>}> : !r8
    ^r:
      cf.br ^w
    }
    simulation.func @delayed_tb(%c: !c {simulation.capture_kind = 0 : i32}, %tb: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 17 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %z = simulation.time.constant 0
      simulation.suspend.delay %z to ^a <{site = #schedule.continuation<id = 4>}>
    ^a:
      %v = arith.constant 7 : i8
      %d = simulation.time.constant 1
      simulation.nba.enqueue %v to %tb after %d : (i8, !r8, !simulation.time) -> ()
      simulation.return
    }
  }
}
