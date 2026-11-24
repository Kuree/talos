// RUN: not talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),test-talos-simulation-schedule-analysis{preemptions=true})' -o /dev/null 2>&1 | FileCheck %s

// Malformed Active preemption metadata. An error about a function or the
// design names only its location, without a print of the operation: re-arm
// trials in compute fusion evaluate this analysis speculatively.
// CHECK-NOT: see current operation

module {
  simulation.design @stale_peer {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "first"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 0 : i32} {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    // CHECK: :[[# @LINE + 2]]:5: error: Active preemption has a stale source actor
    // CHECK-NOT: see current operation
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 1 : i64} {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %now = simulation.time.constant 0
      cf.br ^body
    ^body:
      simulation.suspend.delay %now to ^rest {resume_region = 2 : i32, schedule.active_preemption_after = [@missing]}
    ^rest:
      simulation.suspend.change %in to ^body : !simulation.ref<i1>
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 2 : i64} {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      cf.br ^body
    ^body:
      simulation.suspend.change %in to ^body : !simulation.ref<i1>
    }
  }
}

// -----

module {
  // CHECK: :[[# @LINE + 2]]:3: error: Active run order has a stale source actor
  // CHECK-NOT: see current operation
  simulation.design @stale_run {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "first"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 0 : i32} {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 1 : i64} {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %now = simulation.time.constant 0
      cf.br ^body
    ^body:
      simulation.suspend.delay %now to ^rest {resume_region = 2 : i32, schedule.active_preemption_runs = [@missing, @first], schedule.active_preemption_resume = 1 : i64}
    ^rest:
      simulation.suspend.change %in to ^body : !simulation.ref<i1>
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 2 : i64} {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      cf.br ^body
    ^body:
      simulation.suspend.change %in to ^body : !simulation.ref<i1>
    }
  }
}


// -----

module {
  simulation.design @missing_continuation {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "first"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 0 : i32} {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 1 : i64} {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %now = simulation.time.constant 0
      cf.br ^body
    ^body:
      simulation.suspend.delay %now to ^rest {resume_region = 2 : i32, schedule.active_preemption_runs = [@first, @second, @first, @second], schedule.active_preemption_resume = 2 : i64}
    ^rest:
      simulation.suspend.change %in to ^body : !simulation.ref<i1>
    }
    // CHECK: :[[# @LINE + 2]]:5: error: Active run order has no continuation for a run
    // CHECK-NOT: see current operation
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 2 : i64} {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      cf.br ^body
    ^body:
      simulation.suspend.change %in to ^body : !simulation.ref<i1>
    }
  }
}


// -----

module {
  // CHECK: :[[# @LINE + 2]]:3: error: Active source interleavings have cyclic phase constraints
  // CHECK-NOT: see current operation
  simulation.design @cyclic {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "first"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 0 : i32} {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 1 : i64} {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %now = simulation.time.constant 0
      cf.br ^body
    ^body:
      simulation.suspend.delay %now to ^rest {resume_region = 2 : i32, schedule.active_preemption_after = [@second]}
    ^rest:
      simulation.suspend.change %in to ^body : !simulation.ref<i1>
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 2 : i64} {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %now = simulation.time.constant 0
      cf.br ^body
    ^body:
      simulation.suspend.delay %now to ^rest {resume_region = 2 : i32, schedule.active_preemption_after = [@first]}
    ^rest:
      simulation.suspend.change %in to ^body : !simulation.ref<i1>
    }
  }
}

