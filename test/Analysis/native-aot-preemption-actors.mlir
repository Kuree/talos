// RUN: talos-opt %s -split-input-file -o /dev/null --pass-pipeline='builtin.module(test-talos-replicate,simulation.design(talos-sim-build-compute-graph),test-talos-native-aot-analysis)' 2>&1 | FileCheck %s

// A partial run order cannot assign ranks to its missing actor.
// CHECK-LABEL: native-aot eligible=false
// CHECK: reason Active preemption has an invalid source actor
// CHECK: checkpoint @actor cause=active-preemption{{$}}

module {
  simulation.design @preemption {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "actor"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      simulation.spawn @actor(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @actor(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 2 : i64} {
      %zero = simulation.time.constant 0
      simulation.suspend.delay %zero to ^done {resume_region = 2 : i32,
          schedule.active_preemption_after = ["missing"]}
    ^done:
      simulation.return
    }
  }
}

// -----

// An invalid run order stops at its first missing actor; the actor's other
// handoffs still admit their peers as checkpoint actors (1800-2023 4.7).
// CHECK-LABEL: native-aot eligible=false
// CHECK: reason Active preemption has an invalid source actor
// CHECK: checkpoint @actor cause=active-preemption{{$}}
// CHECK-NOT: checkpoint @early
// CHECK: checkpoint @late cause=active-preemption{{$}}

module {
  simulation.design @second_handoff {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "actor"
    simulation.code_unit.decl 3 in 0 initial hierarchy "early"
    simulation.code_unit.decl 4 in 0 initial hierarchy "late"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      simulation.spawn @actor(%ctx) : !simulation.context -> !simulation.process
      simulation.spawn @early(%ctx) : !simulation.context -> !simulation.process
      simulation.spawn @late(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @actor(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 2 : i64} {
      %zero = simulation.time.constant 0
      simulation.suspend.delay %zero to ^second {resume_region = 2 : i32,
          schedule.active_preemption_after = ["missing", @early]}
    ^second:
      simulation.suspend.delay %zero to ^done {resume_region = 2 : i32,
          schedule.active_preemption_after = [@late]}
    ^done:
      simulation.return
    }
    simulation.func @early(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 3 : i64} {
      simulation.return
    }
    simulation.func @late(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 4 : i64} {
      simulation.return
    }
  }
}

// -----

// Each of 130 actors hands off to @peer; so many functions are inventoried
// concurrently. Every actor and the peer keep a checkpoint.
// CHECK-LABEL: native-aot
// CHECK-COUNT-130: checkpoint @actor{{[0-9]+}} cause=active-preemption{{$}}
// CHECK-NEXT: checkpoint @peer cause=active-preemption{{$}}

module {
  simulation.design @many_handoffs {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "peer"
    simulation.code_unit.decl 3 in 0 initial hierarchy "actor#" {test.replicate = 130 : i64, test.replicate_stride = {id = 1 : i64}}
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      simulation.spawn @peer(%ctx) : !simulation.context -> !simulation.process
      simulation.spawn @"actor#"(%ctx) {test.replicate = 130 : i64} : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @peer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 2 : i64} {
      simulation.return
    }
    simulation.func @"actor#"(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 3 : i64, test.replicate = 130 : i64, test.replicate_stride = {code_unit_id = 1 : i64}} {
      %zero = simulation.time.constant 0
      simulation.suspend.delay %zero to ^done {resume_region = 2 : i32,
          schedule.active_preemption_after = [@peer]}
    ^done:
      simulation.return
    }
  }
}
