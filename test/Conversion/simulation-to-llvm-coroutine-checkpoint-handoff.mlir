// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   -o %t.mlir
// RUN: FileCheck %s < %t.mlir
// RUN: FileCheck %s --check-prefix=OUTLINE < %t.mlir
// RUN: talos-translate --mlir-to-llvmir %t.mlir | opt -passes='coro-early,coro-split<reuse-storage>,coro-cleanup,default<O3>' -S | FileCheck %s --check-prefix=LLVM
// RUN: talos-opt %s '--test-talos-set-module-attributes=attrs="{native.disable_two_state_specialization}"' | talos-opt --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=FOUR --implicit-check-not='__talos_two_state' --implicit-check-not='__talos_path_known' --implicit-check-not='__talos_eval_path_dispatch_v1_' --implicit-check-not='schedule.eval.local_promotion_ranges'

// A checkpoint-capable owner stays in the generated Tier-1/Tier-2 closure on
// its known path.  The unsupported display leaf is fractured into a cold
// Tier-3 callback and queued only after the generated coordinator returns.
// Without state specialization, the complete canonical activation executes at
// a checkpoint instead. Its preceding NBA staging must remain before display.
// FOUR-LABEL: llvm.func @guarded.__talos_table_body(
// FOUR: llvm.mlir.addressof @__talos_aot_nba_accumulator_0
// FOUR: llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// FOUR: llvm.call @talos_rt_v1_display
// FOUR-LABEL: llvm.func @__talos_direct_fragment_{{.*}}.__talos_execute.checkpoint(
// FOUR: llvm.call @talos_rt_v1_scheduler_execute_aot_actor
// FOUR: llvm.return
// FOUR-LABEL: llvm.func @__talos_direct_fragment_{{.*}}.__talos_execute(
// FOUR-NOT: llvm.call
// FOUR: llvm.mlir.addressof @__talos_eval_checkpoint_callback_v1
// FOUR: llvm.return
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @checkpoint_handoff {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "handoff.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "handoff.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "handoff.guarded"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !simulation.logic<1> design
    simulation.storage.decl 2 in 0 : !simulation.logic<1> design

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] :
          !simulation.ref<!simulation.logic<1>>
      %source = simulation.context.storage %ctx[1] :
          !simulation.ref<!simulation.logic<1>>
      %destination = simulation.context.storage %ctx[2] :
          !simulation.ref<!simulation.logic<1>>
      %clock_process = simulation.spawn @clock(%ctx, %clock) :
          !simulation.context, !simulation.ref<!simulation.logic<1>>
          -> !simulation.process
      %guarded_process = simulation.spawn @guarded(
          %ctx, %clock, %source, %destination) :
          !simulation.context, !simulation.ref<!simulation.logic<1>>,
          !simulation.ref<!simulation.logic<1>>,
          !simulation.ref<!simulation.logic<1>> -> !simulation.process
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

    simulation.func @guarded(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<!simulation.logic<1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %source: !simulation.ref<!simulation.logic<1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64},
        %destination: !simulation.ref<!simulation.logic<1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clock to ^resume
          <{site = #schedule.continuation<id = 2>}> :
          !simulation.ref<!simulation.logic<1>>
    ^resume:
      %value = simulation.ref.load %source :
          !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %zero = simulation.logic.constant 0 : i1, 0 : i1 :
          !simulation.logic<1>
      %known_path = simulation.logic.compare case_eq %value, %zero :
          (!simulation.logic<1>, !simulation.logic<1>) -> i1
      cf.cond_br %known_path, ^publish, ^checkpoint
    ^publish:
      simulation.nba.enqueue %value to %destination :
          (!simulation.logic<1>,
           !simulation.ref<!simulation.logic<1>>) -> ()
      cf.br ^wait
    ^checkpoint:
      %unknown = simulation.logic.constant 0 : i1, 1 : i1 :
          !simulation.logic<1>
      simulation.nba.enqueue %unknown to %destination :
          (!simulation.logic<1>,
           !simulation.ref<!simulation.logic<1>>) -> ()
      // Runtime-only preparation for the cold checkpoint must not disqualify
      // the whole periodic eval group. The path probe replaces this complete
      // block with its Tier-3 return before validating its hot closure.
      %now = simulation.time.now %ctx
      %stdout = arith.constant -2147483647 : i32
      %message = simulation.bytes.constant "checkpoint %0t"
      simulation.display %ctx to %stdout(%message, %now) newline = true radix = <decimal>
          flags = [0, 0] : !simulation.bytes, i64
      // Keep an SSA edge from the checkpoint into the tail that the path
      // probe removes.  The probe must detach the complete removed subgraph
      // before clearing this block; otherwise this use becomes dangling.
      cf.br ^checkpoint_tail(%stdout : i32)
    ^checkpoint_tail(%unused: i32):
      cf.br ^wait
    }
  }
}

// The whole-closure certificate scans the exact canonical unknown-plane
// range before clearing this owner's pending bit.
// CHECK-LABEL: llvm.func @__talos_eval_kernel_promotion_scan_v1(
// CHECK-SAME: passthrough = ["noinline", "cold"]
// CHECK-NEXT: %[[SCAN_PENDING:.*]] = llvm.mlir.addressof @__talos_eval_promotion_pending_mask_v1
// CHECK: llvm.mlir.addressof @__talos_eval_kernel_promotion_owners_v1
// CHECK: llvm.mlir.addressof @__talos_eval_kernel_promotion_ranges_v1
// CHECK: llvm.mlir.addressof @__talos_eval_kernel_promotion_hints_v1
// CHECK: llvm.mlir.addressof @__talos_state_unknown
// CHECK: llvm.load {{.*}} : !llvm.ptr -> i64
// CHECK: llvm.and {{.*}} : i64
// CHECK: %[[OWNER_WORD:.*]] = llvm.getelementptr %[[SCAN_PENDING]][%{{.*}}] : (!llvm.ptr, i64)
// CHECK: llvm.store %{{.*}}, %[[OWNER_WORD]]
// CHECK-LABEL: llvm.func @__talos_eval_kernel_promotion_ready_v1(
// CHECK-SAME: passthrough = ["alwaysinline"]
// CHECK: llvm.mlir.addressof @__talos_eval_kernel_promotion_latched_v1
// CHECK: llvm.call @__talos_eval_kernel_promotion_scan_v1

// The clock loop gets the inline route. Both value domains in the
// coordinator meet at a single call to its cold copy.
// CHECK-LABEL: llvm.func @__talos_aot_schedule_run_v1(
// CHECK: llvm.call @__talos_eval_path_dispatch_v1_0(%arg1) {schedule.eval.direct_call}
// CHECK-LABEL: llvm.func @__talos_eval_dispatch_v1(
// CHECK-NEXT: %[[DISPATCH_PENDING:.*]] = llvm.mlir.addressof @__talos_eval_promotion_pending_mask_v1
// CHECK-NOT: llvm.call @__talos_eval_path_dispatch_v1_0
// CHECK: llvm.load %[[DISPATCH_PENDING]]
// CHECK-NOT: llvm.call @__talos_eval_path_dispatch_v1_0
// CHECK: llvm.call @__talos_eval_path_dispatch_v1_0.shared(%arg1) {no_inline, schedule.eval.direct_call}
// CHECK-NOT: llvm.call @__talos_eval_path_dispatch_v1_0
// CHECK-LABEL: llvm.func @__talos_eval_checkpoint_body_v1_0(
// CHECK: llvm.call @talos_rt_v1_scheduler_time
// CHECK: llvm.call @talos_rt_v1_display
// CHECK-LABEL: llvm.func @__talos_eval_four_state_fallback_v1_0(
// CHECK-DAG: %[[FALLBACK:.*]] = llvm.mlir.addressof @__talos_eval_step_four_state_fallback_v1
// CHECK-DAG: %[[ONE:.*]] = llvm.mlir.constant(1 : i8)
// CHECK: llvm.store %[[ONE]], %[[FALLBACK]]
// CHECK-DAG: %[[ROOTS:.*]] = llvm.mlir.addressof @__talos_eval_fast_nba_roots_v1
// CHECK-DAG: %[[ROOT_ZERO:.*]] = llvm.mlir.zero : !llvm.array<1 x i64>
// CHECK: llvm.store %[[ROOT_ZERO]], %[[ROOTS]]
// CHECK: llvm.call @__talos_eval_checkpoint_body_v1_0
// CHECK-SAME: no_inline
// CHECK: llvm.call @talos_rt_v1_scheduler_queue_aot_checkpoint
// CHECK-LABEL: llvm.func @__talos_eval_path_dispatch_v1_0(
// CHECK: llvm.cond_br {{.*}}, ^[[PROMOTED:bb[0-9]+]], ^[[TRANSIENT:bb[0-9]+]]
// CHECK: ^[[TRANSIENT]]:
// CHECK: llvm.call @guarded.__talos_eval_body_0.__talos_path_known_0
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_time
// CHECK: ^[[PROMOTED]]:
// CHECK: llvm.call @guarded.__talos_eval_body_0.__talos_checkpoint_path_0
// CHECK-DAG: llvm.mlir.addressof @__talos_eval_checkpoint_callback_v1
// CHECK-DAG: llvm.mlir.addressof @__talos_eval_four_state_fallback_v1_0
// CHECK-NOT: llvm.call @talos_rt_
// CHECK: llvm.return

// The local unknown branch shares its original four-state body; the selected
// two-state branch keeps its normal inlining policy.
// OUTLINE-LABEL: llvm.func @__talos_eval_path_dispatch_v1_0(
// OUTLINE: llvm.call @guarded.__talos_eval_body_0.__talos_two_state_0(
// OUTLINE-NOT: no_inline
// OUTLINE: llvm.return
// OUTLINE: llvm.call @guarded.__talos_eval_body_0(
// OUTLINE-SAME: no_inline

// LLVM-LABEL: define {{.*}}@__talos_eval_four_state_fallback_v1_0(
// LLVM: call i32 @__talos_eval_checkpoint_body_v1_0({{.*}}) #[[NOINLINE:[0-9]+]]
// LLVM-LABEL: define {{.*}}@__talos_eval_path_dispatch_v1_0(
// LLVM: call i32 @guarded.__talos_eval_body_0({{.*}}) #[[NOINLINE]]
// LLVM: attributes #[[NOINLINE]] = { {{.*}}noinline{{.*}} }
