// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' -o %t.mlir 2>&1 | FileCheck %s
// RUN: FileCheck %s --check-prefix=BODY < %t.mlir

// A computed delay that runs once does not need shared time steps; the runtime
// resumes it in a time step of its own (IEEE 1800-2023 4.5, 9.4.1).

// No process needs the runtime at a clock edge.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=0
// BODY-NOT: runtime_calendar
// BODY-NOT: @counter.__talos_table_body(

!b = !simulation.ref<i1>
!w = !simulation.ref<i64>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @alone {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "k"
    simulation.code_unit.decl 3 in 0 always hierarchy "c"
    simulation.code_unit.decl 4 in 0 initial hierarchy "s"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %k = simulation.context.storage %c[0] : !b
      %q = simulation.context.storage %c[1] : !w
      %0 = simulation.spawn @clock(%c, %k) : !simulation.context, !b -> !simulation.process
      %1 = simulation.spawn @counter(%c, %k, %q) : !simulation.context, !b, !w -> !simulation.process
      %2 = simulation.spawn @stop(%c, %q) : !simulation.context, !w -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^t
    ^t:
      %v = simulation.ref.load %k : !b -> i1
      %1 = arith.constant true
      %n = arith.xori %v, %1 : i1
      simulation.ref.store %n to %k : i1, !b
      cf.br ^w
    }
    simulation.func private @counter(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %k to ^b {schedule.procedural_event_wait, schedule.repeating_always_wait} : !b
    ^b:
      %v = simulation.ref.load %q : !w -> i64
      %1 = arith.constant 1 : i64
      %n = arith.addi %v, %1 : i64
      simulation.ref.store %n to %q : i64, !w
      cf.br ^w
    }
    simulation.func private @stop(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %n = simulation.ref.load %q : !w -> i64
      %d = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %d to ^done
    ^done:
      %s = arith.constant 0 : i32
      simulation.finish %c, %s
      simulation.return
    }
  }
}

// -----

// A process that changes a queue at each edge runs in the runtime, so the
// clock loop shares its time steps.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=1
// BODY: module attributes {{.*}}schedule.eval.runtime_calendar

!b = !simulation.ref<i1>
!w = !simulation.ref<i64>
!q = !simulation.ref<!simulation.queue<i64, 0>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @at_edges {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "k"
    simulation.code_unit.decl 3 in 0 always hierarchy "w"
    simulation.code_unit.decl 4 in 0 initial hierarchy "s"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : !simulation.queue<i64, 0> design
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %k = simulation.context.storage %c[0] : !b
      %q = simulation.context.storage %c[1] : !w
      %a = simulation.context.storage %c[2] : !q
      %0 = simulation.spawn @clock(%c, %k) : !simulation.context, !b -> !simulation.process
      %1 = simulation.spawn @worker(%c, %k, %q, %a) : !simulation.context, !b, !w, !q -> !simulation.process
      %2 = simulation.spawn @stop(%c, %q) : !simulation.context, !w -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^t
    ^t:
      %v = simulation.ref.load %k : !b -> i1
      %1 = arith.constant true
      %n = arith.xori %v, %1 : i1
      simulation.ref.store %n to %k : i1, !b
      cf.br ^w
    }
    simulation.func private @worker(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %a: !q {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %k to ^b {schedule.procedural_event_wait, schedule.repeating_always_wait} : !b
    ^b:
      %v = simulation.ref.load %q : !w -> i64
      %u = simulation.ref.load %a : !q -> !simulation.queue<i64, 0>
      simulation.queue.push_back %v into %u : !simulation.queue<i64, 0>, i64
      cf.br ^w
    }
    simulation.func private @stop(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %n = simulation.ref.load %q : !w -> i64
      %d = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %d to ^done
    ^done:
      simulation.return
    }
  }
}

// -----

// Only one path of the process needs the runtime, and the loop ends just there.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=0
// BODY-NOT: runtime_calendar

!b = !simulation.ref<i1>
!w = !simulation.ref<i64>
!q = !simulation.ref<!simulation.queue<i64, 0>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @some_paths {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "k"
    simulation.code_unit.decl 3 in 0 always hierarchy "w"
    simulation.code_unit.decl 4 in 0 initial hierarchy "s"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : !simulation.queue<i64, 0> design
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %k = simulation.context.storage %c[0] : !b
      %q = simulation.context.storage %c[1] : !w
      %a = simulation.context.storage %c[2] : !q
      %0 = simulation.spawn @clock(%c, %k) : !simulation.context, !b -> !simulation.process
      %1 = simulation.spawn @worker(%c, %k, %q, %a) : !simulation.context, !b, !w, !q -> !simulation.process
      %2 = simulation.spawn @stop(%c, %q) : !simulation.context, !w -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^t
    ^t:
      %v = simulation.ref.load %k : !b -> i1
      %1 = arith.constant true
      %n = arith.xori %v, %1 : i1
      simulation.ref.store %n to %k : i1, !b
      cf.br ^w
    }
    simulation.func private @worker(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %a: !q {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %k to ^b {schedule.procedural_event_wait, schedule.repeating_always_wait} : !b
    ^b:
      %v = simulation.ref.load %q : !w -> i64
      %lim = arith.constant 100 : i64
      %gt = arith.cmpi ugt, %v, %lim : i64
      cf.cond_br %gt, ^u, ^w
    ^u:
      %u = simulation.ref.load %a : !q -> !simulation.queue<i64, 0>
      simulation.queue.push_back %v into %u : !simulation.queue<i64, 0>, i64
      cf.br ^w
    }
    simulation.func private @stop(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %n = simulation.ref.load %q : !w -> i64
      %d = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %d to ^done
    ^done:
      simulation.return
    }
  }
}

// -----

// The process waits for a signal that no clock changes.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=0
// BODY-NOT: @counter.__talos_table_body(

!b = !simulation.ref<i1>
!w = !simulation.ref<i64>
!q = !simulation.ref<!simulation.queue<i64, 0>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @off_clock {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "k"
    simulation.code_unit.decl 3 in 0 always hierarchy "c"
    simulation.code_unit.decl 4 in 0 always hierarchy "w"
    simulation.code_unit.decl 5 in 0 initial hierarchy "s"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : !simulation.queue<i64, 0> design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %k = simulation.context.storage %c[0] : !b
      %q = simulation.context.storage %c[1] : !w
      %a = simulation.context.storage %c[2] : !q
      %g = simulation.context.storage %c[3] : !b
      %0 = simulation.spawn @clock(%c, %k) : !simulation.context, !b -> !simulation.process
      %1 = simulation.spawn @counter(%c, %k, %q) : !simulation.context, !b, !w -> !simulation.process
      %2 = simulation.spawn @worker(%c, %q, %a, %g) : !simulation.context, !w, !q, !b -> !simulation.process
      %3 = simulation.spawn @stop(%c, %q, %g) : !simulation.context, !w, !b -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^t
    ^t:
      %v = simulation.ref.load %k : !b -> i1
      %1 = arith.constant true
      %n = arith.xori %v, %1 : i1
      simulation.ref.store %n to %k : i1, !b
      cf.br ^w
    }
    simulation.func private @counter(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %k to ^b {schedule.procedural_event_wait, schedule.repeating_always_wait} : !b
    ^b:
      %v = simulation.ref.load %q : !w -> i64
      %1 = arith.constant 1 : i64
      %n = arith.addi %v, %1 : i64
      simulation.ref.store %n to %q : i64, !w
      cf.br ^w
    }
    simulation.func private @worker(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %a: !q {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %g: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %g to ^b {schedule.procedural_event_wait, schedule.repeating_always_wait} : !b
    ^b:
      %v = simulation.ref.load %q : !w -> i64
      %u = simulation.ref.load %a : !q -> !simulation.queue<i64, 0>
      simulation.queue.push_back %v into %u : !simulation.queue<i64, 0>, i64
      cf.br ^w
    }
    simulation.func private @stop(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %g: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %n = simulation.ref.load %q : !w -> i64
      %d = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %d to ^done
    ^done:
      %1 = arith.constant true
      simulation.ref.store %1 to %g : i1, !b
      simulation.return
    }
  }
}

// -----

// A computed delay in a loop can be #0 (4.4.2.3), so the loop cannot share
// time steps; the runtime resumes the counter and runs its native body there.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=0
// BODY: llvm.func {{.*}}@counter.__talos_table_body(
// BODY-NOT: runtime_calendar

!b = !simulation.ref<i1>
!w = !simulation.ref<i64>
!q = !simulation.ref<!simulation.queue<i64, 0>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @cannot_share {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "k"
    simulation.code_unit.decl 3 in 0 always hierarchy "c"
    simulation.code_unit.decl 4 in 0 always hierarchy "w"
    simulation.code_unit.decl 5 in 0 initial hierarchy "s"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : !simulation.queue<i64, 0> design
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %k = simulation.context.storage %c[0] : !b
      %q = simulation.context.storage %c[1] : !w
      %a = simulation.context.storage %c[2] : !q
      %0 = simulation.spawn @clock(%c, %k) : !simulation.context, !b -> !simulation.process
      %1 = simulation.spawn @counter(%c, %k, %q) : !simulation.context, !b, !w -> !simulation.process
      %2 = simulation.spawn @worker(%c, %k, %q, %a) : !simulation.context, !b, !w, !q -> !simulation.process
      %3 = simulation.spawn @stop(%c, %q) : !simulation.context, !w -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^t
    ^t:
      %v = simulation.ref.load %k : !b -> i1
      %1 = arith.constant true
      %n = arith.xori %v, %1 : i1
      simulation.ref.store %n to %k : i1, !b
      cf.br ^w
    }
    simulation.func private @counter(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %k to ^b {schedule.procedural_event_wait, schedule.repeating_always_wait} : !b
    ^b:
      %v = simulation.ref.load %q : !w -> i64
      %1 = arith.constant 1 : i64
      %n = arith.addi %v, %1 : i64
      simulation.ref.store %n to %q : i64, !w
      cf.br ^w
    }
    simulation.func private @worker(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %a: !q {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %k to ^b {schedule.procedural_event_wait, schedule.repeating_always_wait} : !b
    ^b:
      %v = simulation.ref.load %q : !w -> i64
      %u = simulation.ref.load %a : !q -> !simulation.queue<i64, 0>
      simulation.queue.push_back %v into %u : !simulation.queue<i64, 0>, i64
      cf.br ^w
    }
    simulation.func private @stop(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      cf.br ^w
    ^w:
      %n = simulation.ref.load %q : !w -> i64
      %d = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %d to ^w
    }
  }
}

// -----

// Nothing needs the runtime at each edge, but a recurring timer can land on an
// edge, so the runtime runs the counter's native body there.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=0
// BODY: llvm.func {{.*}}@counter.__talos_table_body(
// BODY-NOT: runtime_calendar

!b = !simulation.ref<i1>
!w = !simulation.ref<i64>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @recurring {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "k"
    simulation.code_unit.decl 3 in 0 always hierarchy "c"
    simulation.code_unit.decl 4 in 0 always hierarchy "t"
    simulation.code_unit.decl 5 in 0 initial hierarchy "s"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %k = simulation.context.storage %c[0] : !b
      %q = simulation.context.storage %c[1] : !w
      %0 = simulation.spawn @clock(%c, %k) : !simulation.context, !b -> !simulation.process
      %1 = simulation.spawn @counter(%c, %k, %q) : !simulation.context, !b, !w -> !simulation.process
      %2 = simulation.spawn @timer(%c, %q) : !simulation.context, !w -> !simulation.process
      %3 = simulation.spawn @stop(%c, %q) : !simulation.context, !w -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^t
    ^t:
      %v = simulation.ref.load %k : !b -> i1
      %1 = arith.constant true
      %n = arith.xori %v, %1 : i1
      simulation.ref.store %n to %k : i1, !b
      cf.br ^w
    }
    simulation.func private @counter(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %k: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %k to ^b {schedule.procedural_event_wait, schedule.repeating_always_wait} : !b
    ^b:
      %v = simulation.ref.load %q : !w -> i64
      %1 = arith.constant 1 : i64
      %n = arith.addi %v, %1 : i64
      simulation.ref.store %n to %q : i64, !w
      cf.br ^w
    }
    simulation.func private @timer(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 7
      simulation.suspend.delay %d to ^b
    ^b:
      %v = simulation.ref.load %q : !w -> i64
      cf.br ^w
    }
    simulation.func private @stop(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !w {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %n = simulation.ref.load %q : !w -> i64
      %d = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %d to ^done
    ^done:
      simulation.return
    }
  }
}
