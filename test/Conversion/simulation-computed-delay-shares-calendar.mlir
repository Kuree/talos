// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' -o %t.mlir 2>&1 | FileCheck %s
// RUN: FileCheck %s --check-prefix=BODY < %t.mlir

// A computed delay that runs once does not need shared time steps. The runtime
// resumes it in a time step of its own (IEEE 1800-2023 4.5, 9.4.1).

// No process needs the runtime at a clock edge.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=0
// BODY-NOT: runtime_calendar
// BODY-NOT: @counter.__talos_table_body(

!bit = !simulation.ref<i1>
!word = !simulation.ref<i64>
!queue = !simulation.ref<!simulation.queue<i64, 0>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @alone {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "counter"
    simulation.code_unit.decl 4 in 0 always hierarchy "worker"
    simulation.code_unit.decl 5 in 0 initial hierarchy "stop"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : !simulation.queue<i64, 0> design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %q = simulation.context.storage %ctx[1] : !word
      %items = simulation.context.storage %ctx[2] : !queue
      %go = simulation.context.storage %ctx[3] : !bit
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %k = simulation.spawn @counter(%ctx, %clk, %q) : !simulation.context, !bit, !word -> !simulation.process
      %w = simulation.spawn @worker(%ctx, %clk, %q, %items, %go) : !simulation.context, !bit, !word, !queue, !bit -> !simulation.process
      %s = simulation.spawn @stop(%ctx, %q, %go) : !simulation.context, !word, !bit -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %old = simulation.ref.load %q : !word -> i64
      %one = arith.constant 1 : i64
      %new = arith.addi %old, %one : i64
      simulation.ref.store %new to %q : i64, !word
      cf.br ^wait
    }
    simulation.func private @worker(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %items: !queue {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %value = simulation.ref.load %q : !word -> i64
      cf.br ^wait
    }
    simulation.func private @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %n = simulation.ref.load %q : !word -> i64
      %delay = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %delay to ^done
    ^done:
      %true = arith.constant true
      simulation.ref.store %true to %go : i1, !bit
      %status = arith.constant 0 : i32
      simulation.finish %ctx, %status
      simulation.return
    }
  }
}

// -----

// A process that changes a queue at each edge runs in the runtime. The clock
// loop would end at every edge, so it shares its time steps.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=1
// BODY: module attributes {{.*}}schedule.eval.runtime_calendar

!bit = !simulation.ref<i1>
!word = !simulation.ref<i64>
!queue = !simulation.ref<!simulation.queue<i64, 0>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @at_edges {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "counter"
    simulation.code_unit.decl 4 in 0 always hierarchy "worker"
    simulation.code_unit.decl 5 in 0 initial hierarchy "stop"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : !simulation.queue<i64, 0> design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %q = simulation.context.storage %ctx[1] : !word
      %items = simulation.context.storage %ctx[2] : !queue
      %go = simulation.context.storage %ctx[3] : !bit
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %k = simulation.spawn @counter(%ctx, %clk, %q) : !simulation.context, !bit, !word -> !simulation.process
      %w = simulation.spawn @worker(%ctx, %clk, %q, %items, %go) : !simulation.context, !bit, !word, !queue, !bit -> !simulation.process
      %s = simulation.spawn @stop(%ctx, %q, %go) : !simulation.context, !word, !bit -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %old = simulation.ref.load %q : !word -> i64
      %one = arith.constant 1 : i64
      %new = arith.addi %old, %one : i64
      simulation.ref.store %new to %q : i64, !word
      cf.br ^wait
    }
    simulation.func private @worker(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %items: !queue {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %value = simulation.ref.load %q : !word -> i64
      %items_now = simulation.ref.load %items : !queue -> !simulation.queue<i64, 0>
      simulation.queue.push_back %value into %items_now : !simulation.queue<i64, 0>, i64
      cf.br ^wait
    }
    simulation.func private @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %n = simulation.ref.load %q : !word -> i64
      %delay = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %delay to ^done
    ^done:
      %true = arith.constant true
      simulation.ref.store %true to %go : i1, !bit
      %status = arith.constant 0 : i32
      simulation.finish %ctx, %status
      simulation.return
    }
  }
}

// -----

// Only one path of the process needs the runtime, and the loop ends just there.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=0
// BODY-NOT: runtime_calendar

!bit = !simulation.ref<i1>
!word = !simulation.ref<i64>
!queue = !simulation.ref<!simulation.queue<i64, 0>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @some_paths {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "counter"
    simulation.code_unit.decl 4 in 0 always hierarchy "worker"
    simulation.code_unit.decl 5 in 0 initial hierarchy "stop"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : !simulation.queue<i64, 0> design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %q = simulation.context.storage %ctx[1] : !word
      %items = simulation.context.storage %ctx[2] : !queue
      %go = simulation.context.storage %ctx[3] : !bit
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %k = simulation.spawn @counter(%ctx, %clk, %q) : !simulation.context, !bit, !word -> !simulation.process
      %w = simulation.spawn @worker(%ctx, %clk, %q, %items, %go) : !simulation.context, !bit, !word, !queue, !bit -> !simulation.process
      %s = simulation.spawn @stop(%ctx, %q, %go) : !simulation.context, !word, !bit -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %old = simulation.ref.load %q : !word -> i64
      %one = arith.constant 1 : i64
      %new = arith.addi %old, %one : i64
      simulation.ref.store %new to %q : i64, !word
      cf.br ^wait
    }
    simulation.func private @worker(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %items: !queue {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %value = simulation.ref.load %q : !word -> i64
      %limit = arith.constant 100 : i64
      %full = arith.cmpi ugt, %value, %limit : i64
      cf.cond_br %full, ^use, ^wait
    ^use:
      %items_now = simulation.ref.load %items : !queue -> !simulation.queue<i64, 0>
      simulation.queue.push_back %value into %items_now : !simulation.queue<i64, 0>, i64
      cf.br ^wait
    }
    simulation.func private @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %n = simulation.ref.load %q : !word -> i64
      %delay = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %delay to ^done
    ^done:
      %true = arith.constant true
      simulation.ref.store %true to %go : i1, !bit
      %status = arith.constant 0 : i32
      simulation.finish %ctx, %status
      simulation.return
    }
  }
}

// -----

// The process waits for a signal that no clock changes.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=0
// BODY-NOT: @counter.__talos_table_body(

!bit = !simulation.ref<i1>
!word = !simulation.ref<i64>
!queue = !simulation.ref<!simulation.queue<i64, 0>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @off_clock {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "counter"
    simulation.code_unit.decl 4 in 0 always hierarchy "worker"
    simulation.code_unit.decl 5 in 0 initial hierarchy "stop"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : !simulation.queue<i64, 0> design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %q = simulation.context.storage %ctx[1] : !word
      %items = simulation.context.storage %ctx[2] : !queue
      %go = simulation.context.storage %ctx[3] : !bit
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %k = simulation.spawn @counter(%ctx, %clk, %q) : !simulation.context, !bit, !word -> !simulation.process
      %w = simulation.spawn @worker(%ctx, %clk, %q, %items, %go) : !simulation.context, !bit, !word, !queue, !bit -> !simulation.process
      %s = simulation.spawn @stop(%ctx, %q, %go) : !simulation.context, !word, !bit -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %old = simulation.ref.load %q : !word -> i64
      %one = arith.constant 1 : i64
      %new = arith.addi %old, %one : i64
      simulation.ref.store %new to %q : i64, !word
      cf.br ^wait
    }
    simulation.func private @worker(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %items: !queue {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %go to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %value = simulation.ref.load %q : !word -> i64
      %items_now = simulation.ref.load %items : !queue -> !simulation.queue<i64, 0>
      simulation.queue.push_back %value into %items_now : !simulation.queue<i64, 0>, i64
      cf.br ^wait
    }
    simulation.func private @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %n = simulation.ref.load %q : !word -> i64
      %delay = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %delay to ^done
    ^done:
      %true = arith.constant true
      simulation.ref.store %true to %go : i1, !bit
      %status = arith.constant 0 : i32
      simulation.finish %ctx, %status
      simulation.return
    }
  }
}

// -----

// A computed delay in a loop can be #0, for which the loop cannot share its
// time steps (4.4.2.3). The runtime then also resumes the counter at each edge
// and runs its native code there.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=0
// BODY: llvm.func {{.*}}@counter.__talos_table_body(
// BODY-NOT: runtime_calendar

!bit = !simulation.ref<i1>
!word = !simulation.ref<i64>
!queue = !simulation.ref<!simulation.queue<i64, 0>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @cannot_share {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "counter"
    simulation.code_unit.decl 4 in 0 always hierarchy "worker"
    simulation.code_unit.decl 5 in 0 initial hierarchy "stop"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : !simulation.queue<i64, 0> design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %q = simulation.context.storage %ctx[1] : !word
      %items = simulation.context.storage %ctx[2] : !queue
      %go = simulation.context.storage %ctx[3] : !bit
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %k = simulation.spawn @counter(%ctx, %clk, %q) : !simulation.context, !bit, !word -> !simulation.process
      %w = simulation.spawn @worker(%ctx, %clk, %q, %items, %go) : !simulation.context, !bit, !word, !queue, !bit -> !simulation.process
      %s = simulation.spawn @stop(%ctx, %q, %go) : !simulation.context, !word, !bit -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %old = simulation.ref.load %q : !word -> i64
      %one = arith.constant 1 : i64
      %new = arith.addi %old, %one : i64
      simulation.ref.store %new to %q : i64, !word
      cf.br ^wait
    }
    simulation.func private @worker(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %items: !queue {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %value = simulation.ref.load %q : !word -> i64
      %items_now = simulation.ref.load %items : !queue -> !simulation.queue<i64, 0>
      simulation.queue.push_back %value into %items_now : !simulation.queue<i64, 0>, i64
      cf.br ^wait
    }
    simulation.func private @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      %n = simulation.ref.load %q : !word -> i64
      %delay = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %delay to ^wait
    }
  }
}

// -----

// Nothing needs the runtime at each edge, but the runtime resumes the timer,
// also at an edge. It then runs the native code of the counter there.
// CHECK: talos eval runtime-calendar eligibility: {{.*}} eligible=0
// BODY: llvm.func {{.*}}@counter.__talos_table_body(
// BODY-NOT: runtime_calendar

!bit = !simulation.ref<i1>
!word = !simulation.ref<i64>
!queue = !simulation.ref<!simulation.queue<i64, 0>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @recurring {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "counter"
    simulation.code_unit.decl 4 in 0 always hierarchy "worker"
    simulation.code_unit.decl 5 in 0 initial hierarchy "stop"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : !simulation.queue<i64, 0> design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %q = simulation.context.storage %ctx[1] : !word
      %items = simulation.context.storage %ctx[2] : !queue
      %go = simulation.context.storage %ctx[3] : !bit
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %k = simulation.spawn @counter(%ctx, %clk, %q) : !simulation.context, !bit, !word -> !simulation.process
      %w = simulation.spawn @worker(%ctx, %clk, %q, %items, %go) : !simulation.context, !bit, !word, !queue, !bit -> !simulation.process
      %s = simulation.spawn @stop(%ctx, %q, %go) : !simulation.context, !word, !bit -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %old = simulation.ref.load %q : !word -> i64
      %one = arith.constant 1 : i64
      %new = arith.addi %old, %one : i64
      simulation.ref.store %new to %q : i64, !word
      cf.br ^wait
    }
    simulation.func private @worker(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %items: !queue {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      %period = simulation.time.constant 7
      simulation.suspend.delay %period to ^body
    ^body:
      %value = simulation.ref.load %q : !word -> i64
      cf.br ^wait
    }
    simulation.func private @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %go: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %n = simulation.ref.load %q : !word -> i64
      %delay = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %delay to ^done
    ^done:
      %true = arith.constant true
      simulation.ref.store %true to %go : i1, !bit
      %status = arith.constant 0 : i32
      simulation.finish %ctx, %status
      simulation.return
    }
  }
}
