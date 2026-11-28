// RUN: talos-opt %s --split-input-file -o /dev/null \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-native-aot-analysis)' \
// RUN:   2>&1 | FileCheck %s

// IEEE 1800-2023 13.3: a task with no time control runs to completion in its
// caller's activation. A task that only enables such tasks never suspends
// either, so under the AOT scheduler the process enabling it stays native.
// CHECK-LABEL: native-aot eligible=true fully=true
// CHECK-NEXT: actor 0 @root
// CHECK-NEXT: actor 1 @host
// CHECK-NOT: bytecode
// CHECK-NOT: reason
module {
  simulation.design @nested_plain_task {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 task hierarchy "outer"
    simulation.code_unit.decl 4 in 0 task hierarchy "inner"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 1 : i64, entry_kind = 0 : i32} {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 2 : i64, entry_kind = 1 : i32} {
      simulation.task.call @outer(%ctx) arguments 1 to ^after : !simulation.context
    ^after:
      simulation.return
    }
    simulation.func private @outer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 3 : i64, entry_kind = 12 : i32} {
      simulation.task.call @inner(%ctx) arguments 1 to ^after : !simulation.context
    ^after:
      simulation.return
    }
    simulation.func private @inner(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 4 : i64, entry_kind = 12 : i32} {
      simulation.return
    }
  }
}

// -----

// A generated eval body cannot make a task call, and an eval plan cannot own a
// process without one. Where the plan may become an eval plan, a task that
// enables another task keeps its callers on the runtime.
// CHECK-LABEL: native-aot eligible=true fully=false
// CHECK: bytecode @host bb0
// CHECK: reason task, await, or join control is present
module attributes {schedule.native_scheduler = 3 : i32} {
  simulation.design @nested_plain_task_eval {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 task hierarchy "outer"
    simulation.code_unit.decl 4 in 0 task hierarchy "inner"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 1 : i64, entry_kind = 0 : i32} {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 2 : i64, entry_kind = 1 : i32} {
      simulation.task.call @outer(%ctx) arguments 1 to ^after : !simulation.context
    ^after:
      simulation.return
    }
    simulation.func private @outer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 3 : i64, entry_kind = 12 : i32} {
      simulation.task.call @inner(%ctx) arguments 1 to ^after : !simulation.context
    ^after:
      simulation.return
    }
    simulation.func private @inner(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 4 : i64, entry_kind = 12 : i32} {
      simulation.return
    }
  }
}

// -----

// The same holds for a task that enables no task: the eval plan cannot own
// its caller, which therefore stays on the runtime. Without VPI such a task is
// usually an ordinary call by now; this one stands for a task that keeps its
// activation (TalosSimInline).
// CHECK-LABEL: native-aot eligible=true fully=false
// CHECK: bytecode @host bb0
// CHECK: reason task, await, or join control is present
module attributes {schedule.native_scheduler = 3 : i32} {
  simulation.design @plain_task_eval {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 task hierarchy "leaf"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 1 : i64, entry_kind = 0 : i32} {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 2 : i64, entry_kind = 1 : i32} {
      simulation.task.call @leaf(%ctx) arguments 1 to ^after : !simulation.context
    ^after:
      simulation.return
    }
    simulation.func private @leaf(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 3 : i64, entry_kind = 12 : i32} {
      simulation.return
    }
  }
}

// -----

// So does the auto scheduler, represented as eval with auto_requested until a
// backend is selected: a missed owner would disable its eval plan altogether.
// CHECK-LABEL: native-aot eligible=true fully=false
// CHECK: bytecode @host bb0
// CHECK: reason task, await, or join control is present
module attributes {schedule.native_scheduler = 3 : i32, schedule.native_scheduler.auto_requested} {
  simulation.design @nested_plain_task_auto {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "host"
    simulation.code_unit.decl 3 in 0 task hierarchy "outer"
    simulation.code_unit.decl 4 in 0 task hierarchy "inner"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 1 : i64, entry_kind = 0 : i32} {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 2 : i64, entry_kind = 1 : i32} {
      simulation.task.call @outer(%ctx) arguments 1 to ^after : !simulation.context
    ^after:
      simulation.return
    }
    simulation.func private @outer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 3 : i64, entry_kind = 12 : i32} {
      simulation.task.call @inner(%ctx) arguments 1 to ^after : !simulation.context
    ^after:
      simulation.return
    }
    simulation.func private @inner(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 4 : i64, entry_kind = 12 : i32} {
      simulation.return
    }
  }
}
