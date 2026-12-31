// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// IEEE 1800-2023 20.2: $finish, $stop and $fatal end the current time step.
// An explicit termination inside an eval checkpoint body calls its own runtime
// entry point after staging the pending NBA, and returns the runtime status
// instead of continuing the body. The checkpoint driver polls the runtime
// after every body and stops dispatching once termination was requested, so
// no further activation or NBA commit runs in that time step. It reads the
// termination word, which stays set when a process that the runtime ran has
// already entered the final phase (9.2.3). All routes share the function that
// does so.
//
// A $finish or $fatal (an implicit $finish, 20.10) also runs inline in the
// generated eval bodies: the owner's wrapper may terminate, so the dispatcher
// polls the context's termination word after the owner and stops
// dispatching. The dispatcher publishes the word's address on entry, once per
// context, for when the runtime calls it rather than the periodic loop. With
// four-state semantics the owner keeps its path probe and checkpoint copy;
// the last split shows a frontend two-state owner, which needs neither.
// CHECK-LABEL: llvm.func @work.__talos_eval_body_0.__talos_two_state_0(
// CHECK: llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// CHECK: %[[STATUS:.*]] = llvm.call @talos_rt_v1_scheduler_fatal(%arg0,
// CHECK-NEXT: %[[ZERO:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: %[[CONTINUE:.*]] = llvm.icmp "eq" %[[STATUS]], %[[ZERO]]
// CHECK-NEXT: llvm.cond_br %[[CONTINUE]]
// CHECK-LABEL: llvm.func @__talos_direct_fragment_2_6.__talos_execute(
// CHECK-SAME: schedule.eval.may_terminate
// CHECK-LABEL: llvm.func @__talos_eval_dispatch_v1(
// CHECK: %[[SLOT:.*]] = llvm.mlir.addressof @__talos_eval_termination_context_v1
// CHECK-NEXT: %[[CACHED:.*]] = llvm.load %[[SLOT]]
// CHECK-NEXT: %[[CURRENT:.*]] = llvm.icmp "eq" %[[CACHED]], %arg1
// CHECK-NEXT: llvm.cond_br %[[CURRENT]], ^[[ENTERED:bb[0-9]+]], ^[[PUBLISH:bb[0-9]+]]
// CHECK: ^[[PUBLISH]]:
// CHECK-NEXT: %[[OWN:.*]] = llvm.call @talos_rt_v1_scheduler_termination_word(%arg1)
// CHECK-NEXT: %[[PUBLISHED:.*]] = llvm.mlir.addressof @__talos_periodic_termination_v1
// CHECK-NEXT: llvm.store %[[OWN]], %[[PUBLISHED]]
// CHECK-NEXT: llvm.store %arg1, %[[SLOT]]
// CHECK-NEXT: llvm.br ^[[ENTERED]]
// CHECK: ^[[ENTERED]]:
// CHECK-NEXT: %[[ADDRESS:.*]] = llvm.mlir.addressof @__talos_periodic_termination_v1
// CHECK-NEXT: %[[WORD:.*]] = llvm.load %[[ADDRESS]]
// CHECK: llvm.call @__talos_eval_path_dispatch_v1_0
// CHECK: %[[REQUESTED:.*]] = llvm.load %[[WORD]]
// CHECK-NEXT: %[[NONE:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: %[[STOPPING:.*]] = llvm.icmp "ne" %[[REQUESTED]], %[[NONE]]
// CHECK-NEXT: llvm.cond_br %[[STOPPING]]

// The cold checkpoint copy of the eval body takes none of the body's roles.
// CHECK-LABEL: llvm.func @__talos_eval_checkpoint_body_v1_0(
// CHECK-NOT: schedule.eval.role
// CHECK: %[[DIRTY:.*]] = llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// CHECK-NEXT: %[[MARK:.*]] = llvm.getelementptr %[[DIRTY]][0]
// CHECK-NEXT: %[[PENDING:.*]] = llvm.load %[[MARK]]
// CHECK-NEXT: %[[ROOT:.*]] = llvm.mlir.constant(1 : i64)
// CHECK-NEXT: %[[MARKED:.*]] = llvm.or %[[PENDING]], %[[ROOT]]
// CHECK-NEXT: llvm.store %[[MARKED]], %[[MARK]]
// CHECK: %[[STATUS:.*]] = llvm.call @talos_rt_v1_scheduler_fatal(%arg0,
// CHECK-NEXT: %[[ZERO:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: %[[CONTINUE:.*]] = llvm.icmp "eq" %[[STATUS]], %[[ZERO]]
// CHECK-NEXT: llvm.cond_br %[[CONTINUE]]
// CHECK-LABEL: llvm.func @__talos_eval_four_state_fallback_v1_0(
// CHECK: %[[BODY:.*]] = llvm.call @__talos_eval_checkpoint_body_v1_0(%arg0)
// CHECK-NEXT: %[[RESULT:.*]] = llvm.call @__talos_eval_finish_checkpoint_v1(%arg0, %[[BODY]])
// CHECK-NEXT: llvm.return %[[RESULT]]
// CHECK-LABEL: llvm.func @__talos_eval_finish_checkpoint_v1(
// CHECK: %[[IDLE:.*]] = llvm.icmp "eq" %arg1,
// CHECK: %[[WORD:.*]] = llvm.call @talos_rt_v1_scheduler_termination_word(%arg0)
// CHECK-NEXT: %[[REQUESTED:.*]] = llvm.load %[[WORD]]
// CHECK: %[[RUNNING:.*]] = llvm.icmp "eq" %[[REQUESTED]],
// CHECK: %[[NEXT:.*]] = llvm.and %[[IDLE]], %[[RUNNING]]
// CHECK: llvm.cond_br %[[NEXT]]

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 0 : i32
} {
  simulation.design @termination {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "work"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %count = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %zero = arith.constant 0 : i32
      %false = arith.constant false
      simulation.ref.store %zero to %count : i32, !simulation.ref<i32>
      simulation.ref.store %false to %clock : i1, !simulation.ref<i1>
      %c = simulation.spawn @clock(%ctx, %clock) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %w = simulation.spawn @work(%ctx, %clock, %count) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i32> -> !simulation.process
      simulation.return
    }
    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func @work(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %count: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clock to ^resume : !simulation.ref<i1>
    ^resume:
      %old = simulation.ref.load %count : !simulation.ref<i32> -> i32
      %one = arith.constant 1 : i32
      %next = arith.addi %old, %one : i32
      simulation.ref.store %next to %count : i32, !simulation.ref<i32>
      %observed = simulation.ref.load %count : !simulation.ref<i32> -> i32
      %limit = arith.constant 500 : i32
      %done = arith.cmpi eq, %observed, %limit : i32
      cf.cond_br %done, ^terminate, ^wait
    ^terminate:
      %nba = arith.constant 999 : i32
      simulation.nba.enqueue %nba to %count : (i32, !simulation.ref<i32>) -> ()
      %verbosity = arith.constant 0 : i32
      simulation.fatal %ctx, %verbosity
      simulation.return
    }
  }
}

// -----

// CHECK-LABEL: llvm.func @__talos_eval_checkpoint_body_v1_0(
// CHECK: %[[DIRTY:.*]] = llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// CHECK-NEXT: %[[MARK:.*]] = llvm.getelementptr %[[DIRTY]][0]
// CHECK-NEXT: %[[PENDING:.*]] = llvm.load %[[MARK]]
// CHECK-NEXT: %[[ROOT:.*]] = llvm.mlir.constant(1 : i64)
// CHECK-NEXT: %[[MARKED:.*]] = llvm.or %[[PENDING]], %[[ROOT]]
// CHECK-NEXT: llvm.store %[[MARKED]], %[[MARK]]
// CHECK: %[[STATUS:.*]] = llvm.call @talos_rt_v1_scheduler_finish(%arg0,
// CHECK-NEXT: %[[ZERO:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: %[[CONTINUE:.*]] = llvm.icmp "eq" %[[STATUS]], %[[ZERO]]
// CHECK-NEXT: llvm.cond_br %[[CONTINUE]]
// CHECK-LABEL: llvm.func @__talos_eval_four_state_fallback_v1_0(
// CHECK: %[[BODY:.*]] = llvm.call @__talos_eval_checkpoint_body_v1_0(%arg0)
// CHECK-NEXT: %[[RESULT:.*]] = llvm.call @__talos_eval_finish_checkpoint_v1(%arg0, %[[BODY]])
// CHECK-NEXT: llvm.return %[[RESULT]]
// CHECK-LABEL: llvm.func @__talos_eval_finish_checkpoint_v1(
// CHECK: %[[IDLE:.*]] = llvm.icmp "eq" %arg1,
// CHECK: %[[WORD:.*]] = llvm.call @talos_rt_v1_scheduler_termination_word(%arg0)
// CHECK-NEXT: %[[REQUESTED:.*]] = llvm.load %[[WORD]]
// CHECK: %[[RUNNING:.*]] = llvm.icmp "eq" %[[REQUESTED]],
// CHECK: %[[NEXT:.*]] = llvm.and %[[IDLE]], %[[RUNNING]]
// CHECK: llvm.cond_br %[[NEXT]]

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 0 : i32
} {
  simulation.design @termination {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "work"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %count = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %zero = arith.constant 0 : i32
      %false = arith.constant false
      simulation.ref.store %zero to %count : i32, !simulation.ref<i32>
      simulation.ref.store %false to %clock : i1, !simulation.ref<i1>
      %c = simulation.spawn @clock(%ctx, %clock) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %w = simulation.spawn @work(%ctx, %clock, %count) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i32> -> !simulation.process
      simulation.return
    }
    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func @work(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %count: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clock to ^resume : !simulation.ref<i1>
    ^resume:
      %old = simulation.ref.load %count : !simulation.ref<i32> -> i32
      %one = arith.constant 1 : i32
      %next = arith.addi %old, %one : i32
      simulation.ref.store %next to %count : i32, !simulation.ref<i32>
      %observed = simulation.ref.load %count : !simulation.ref<i32> -> i32
      %limit = arith.constant 500 : i32
      %done = arith.cmpi eq, %observed, %limit : i32
      cf.cond_br %done, ^terminate, ^wait
    ^terminate:
      %nba = arith.constant 999 : i32
      simulation.nba.enqueue %nba to %count : (i32, !simulation.ref<i32>) -> ()
      %verbosity = arith.constant 0 : i32
      simulation.finish %ctx, %verbosity
      simulation.return
    }
  }
}

// -----

// CHECK-LABEL: llvm.func @__talos_eval_checkpoint_body_v1_0(
// CHECK: %[[DIRTY:.*]] = llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// CHECK-NEXT: %[[MARK:.*]] = llvm.getelementptr %[[DIRTY]][0]
// CHECK-NEXT: %[[PENDING:.*]] = llvm.load %[[MARK]]
// CHECK-NEXT: %[[ROOT:.*]] = llvm.mlir.constant(1 : i64)
// CHECK-NEXT: %[[MARKED:.*]] = llvm.or %[[PENDING]], %[[ROOT]]
// CHECK-NEXT: llvm.store %[[MARKED]], %[[MARK]]
// CHECK: %[[STATUS:.*]] = llvm.call @talos_rt_v1_scheduler_stop(%arg0,
// CHECK-NEXT: %[[ZERO:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: %[[CONTINUE:.*]] = llvm.icmp "eq" %[[STATUS]], %[[ZERO]]
// CHECK-NEXT: llvm.cond_br %[[CONTINUE]]
// CHECK-LABEL: llvm.func @__talos_eval_four_state_fallback_v1_0(
// CHECK: %[[BODY:.*]] = llvm.call @__talos_eval_checkpoint_body_v1_0(%arg0)
// CHECK-NEXT: %[[RESULT:.*]] = llvm.call @__talos_eval_finish_checkpoint_v1(%arg0, %[[BODY]])
// CHECK-NEXT: llvm.return %[[RESULT]]
// CHECK-LABEL: llvm.func @__talos_eval_finish_checkpoint_v1(
// CHECK: %[[IDLE:.*]] = llvm.icmp "eq" %arg1,
// CHECK: %[[WORD:.*]] = llvm.call @talos_rt_v1_scheduler_termination_word(%arg0)
// CHECK-NEXT: %[[REQUESTED:.*]] = llvm.load %[[WORD]]
// CHECK: %[[RUNNING:.*]] = llvm.icmp "eq" %[[REQUESTED]],
// CHECK: %[[NEXT:.*]] = llvm.and %[[IDLE]], %[[RUNNING]]
// CHECK: llvm.cond_br %[[NEXT]]

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 0 : i32
} {
  simulation.design @termination {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "work"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %count = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %zero = arith.constant 0 : i32
      %false = arith.constant false
      simulation.ref.store %zero to %count : i32, !simulation.ref<i32>
      simulation.ref.store %false to %clock : i1, !simulation.ref<i1>
      %c = simulation.spawn @clock(%ctx, %clock) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %w = simulation.spawn @work(%ctx, %clock, %count) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i32> -> !simulation.process
      simulation.return
    }
    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func @work(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %count: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clock to ^resume : !simulation.ref<i1>
    ^resume:
      %old = simulation.ref.load %count : !simulation.ref<i32> -> i32
      %one = arith.constant 1 : i32
      %next = arith.addi %old, %one : i32
      simulation.ref.store %next to %count : i32, !simulation.ref<i32>
      %observed = simulation.ref.load %count : !simulation.ref<i32> -> i32
      %limit = arith.constant 500 : i32
      %done = arith.cmpi eq, %observed, %limit : i32
      cf.cond_br %done, ^terminate, ^wait
    ^terminate:
      %nba = arith.constant 999 : i32
      simulation.nba.enqueue %nba to %count : (i32, !simulation.ref<i32>) -> ()
      %verbosity = arith.constant 0 : i32
      simulation.stop %ctx, %verbosity
      simulation.return
    }
  }
}

// -----

// CHECK-LABEL: llvm.func @work.__talos_eval_body_0.__talos_two_state_0(
// CHECK: llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// CHECK: %[[STATUS:.*]] = llvm.call @talos_rt_v1_scheduler_fatal(%arg0,
// CHECK-NEXT: %[[ZERO:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: %[[CONTINUE:.*]] = llvm.icmp "eq" %[[STATUS]], %[[ZERO]]
// CHECK-NEXT: llvm.cond_br %[[CONTINUE]]
// CHECK-NOT: llvm.func @work.__talos_eval_body_0.__talos_path_known_0(
// CHECK-LABEL: llvm.func @__talos_direct_fragment_2_6.__talos_execute(
// CHECK-SAME: schedule.eval.may_terminate
// CHECK-LABEL: llvm.func @__talos_eval_dispatch_v1(
// CHECK: %[[SLOT:.*]] = llvm.mlir.addressof @__talos_eval_termination_context_v1
// CHECK-NEXT: %[[CACHED:.*]] = llvm.load %[[SLOT]]
// CHECK-NEXT: %[[CURRENT:.*]] = llvm.icmp "eq" %[[CACHED]], %arg1
// CHECK-NEXT: llvm.cond_br %[[CURRENT]], ^[[ENTERED:bb[0-9]+]], ^[[PUBLISH:bb[0-9]+]]
// CHECK: ^[[PUBLISH]]:
// CHECK-NEXT: %[[OWN:.*]] = llvm.call @talos_rt_v1_scheduler_termination_word(%arg1)
// CHECK-NEXT: %[[PUBLISHED:.*]] = llvm.mlir.addressof @__talos_periodic_termination_v1
// CHECK-NEXT: llvm.store %[[OWN]], %[[PUBLISHED]]
// CHECK-NEXT: llvm.store %arg1, %[[SLOT]]
// CHECK-NEXT: llvm.br ^[[ENTERED]]
// CHECK: ^[[ENTERED]]:
// CHECK-NEXT: %[[ADDRESS:.*]] = llvm.mlir.addressof @__talos_periodic_termination_v1
// CHECK-NEXT: %[[WORD:.*]] = llvm.load %[[ADDRESS]]
// CHECK: llvm.call @__talos_direct_fragment_2_6.__talos_execute.two_state(%arg1)
// CHECK: %[[REQUESTED:.*]] = llvm.load %[[WORD]]
// CHECK-NEXT: %[[NONE:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: %[[STOPPING:.*]] = llvm.icmp "ne" %[[REQUESTED]], %[[NONE]]
// CHECK-NEXT: llvm.cond_br %[[STOPPING]]
// CHECK-NOT: llvm.func @__talos_eval_checkpoint_body_v1_

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.two_state,
  schedule.native_scheduler = 0 : i32
} {
  simulation.design @termination {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "work"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %count = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %zero = arith.constant 0 : i32
      %false = arith.constant false
      simulation.ref.store %zero to %count : i32, !simulation.ref<i32>
      simulation.ref.store %false to %clock : i1, !simulation.ref<i1>
      %c = simulation.spawn @clock(%ctx, %clock) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %w = simulation.spawn @work(%ctx, %clock, %count) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i32> -> !simulation.process
      simulation.return
    }
    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func @work(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %count: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clock to ^resume : !simulation.ref<i1>
    ^resume:
      %old = simulation.ref.load %count : !simulation.ref<i32> -> i32
      %one = arith.constant 1 : i32
      %next = arith.addi %old, %one : i32
      simulation.ref.store %next to %count : i32, !simulation.ref<i32>
      %observed = simulation.ref.load %count : !simulation.ref<i32> -> i32
      %limit = arith.constant 500 : i32
      %done = arith.cmpi eq, %observed, %limit : i32
      cf.cond_br %done, ^terminate, ^wait
    ^terminate:
      %nba = arith.constant 999 : i32
      simulation.nba.enqueue %nba to %count : (i32, !simulation.ref<i32>) -> ()
      %verbosity = arith.constant 0 : i32
      simulation.fatal %ctx, %verbosity
      simulation.return
    }
  }
}
