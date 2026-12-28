// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off})' -o %t.mlir
// RUN: talos-opt %t.mlir --split-input-file --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %t.mlir --split-input-file '--test-talos-set-module-attributes=attrs="{runtime.execution_flags = #runtime.execution_flags<has_bytecode|coverage_schema>}"' --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %t.mlir --split-input-file '--test-talos-set-module-attributes=attrs="{runtime.execution_flags = #runtime.execution_flags<has_bytecode|coverage_schema>, coverage.metrics = [\"line\"]}"' --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=EXCLUSIVE

// The fork child's delay lives on its runtime frame, including when it
// evaluates to zero (IEEE 1800-2023 4.4.2.3, 9.3.2, 9.4.1). A schema for
// procedural sampling alone adds no event (19.8). In both cases the loop
// shares slots with the parent, which the flop's NBA can wake (9.4.2),
// including coincident edges. Only strictly earlier edges can run quietly.
// The generated reader keeps its bytecode fallback (4.5, 4.7).
// CHECK-LABEL: module attributes
// CHECK-SAME: schedule.eval.runtime_calendar
// CHECK: llvm.mlir.addressof @flop.__talos_bytecode_entry
// CHECK-NOT: @flop.__talos_table_body
// CHECK: llvm.call @talos_rt_v2_scheduler_prepare_periodic_aot
// CHECK: llvm.call @talos_rt_v1_scheduler_drain_periodic_aot
// CHECK: llvm.icmp "ult" %[[D:[0-9]+]], %{{[0-9]+}} : i64
// CHECK: llvm.icmp "ult" %{{[0-9]+}}, %[[D]] : i64

// The closure has one immediate NBA and no runtime effects. The same
// dispatcher runs both modes, including the canonical commit for q. The
// loop asks the runtime when an edge is due, not after each deadline that
// it drains, since many of them can lie between two edges.
// CHECK: llvm.call @__talos_periodic_quiet_v1
// CHECK-NOT: llvm.call @__talos_periodic_quiet_v1
// CHECK: llvm.call @talos_rt_v1_scheduler_enter_periodic_aot
// CHECK-NOT: llvm.call @__talos_periodic_quiet_v1
// CHECK: llvm.call @talos_rt_v1_periodic_quiet(
// CHECK: llvm.func @__talos_eval_dispatch_v1({{.*}}i1)
// CHECK-COUNT-1: llvm.call @__talos_aot_runtime_nba_commit_v1
// CHECK-NOT: llvm.call @__talos_aot_runtime_nba_commit_v1

// With coverage instrumentation the loop has its own calendar. While
// the parent waits for q (9.4.2), the scheduler needs the source executor.
// EXCLUSIVE-NOT: schedule.eval.runtime_calendar
// EXCLUSIVE: llvm.mlir.addressof @flop.__talos_table_body
// EXCLUSIVE: llvm.mlir.addressof @flop.__talos_start

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32, native.closed_executable} {
  simulation.design @timeout {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i64 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "flop"
    simulation.code_unit.decl 4 in 0 initial hierarchy "parent"
    simulation.code_unit.decl 5 in 0 fork hierarchy "child"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %p = simulation.spawn @clock(%ctx, %c) : !ctx, !ref -> !simulation.process
      %w = simulation.spawn @flop(%ctx, %c, %q) : !ctx, !ref, !ref -> !simulation.process
      %t = simulation.spawn @parent(%ctx, %q) : !ctx, !ref -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^tick
    ^tick:
      %v = simulation.ref.load %c : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.ref.store %n to %c : i1, !ref
      cf.br ^wait
    }
    simulation.func @flop(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^assign : !ref
    ^assign:
      %one = arith.constant true
      simulation.nba.enqueue %one to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func @parent(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %p = simulation.spawn @child(%ctx) : !ctx -> !simulation.process
      simulation.suspend.change %q to ^end : !ref
    ^end:
      simulation.return
    }
    simulation.func @child(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 13 : i32, code_unit_id = 5 : i64}> {
      %arg = simulation.context.storage %ctx[2] : !simulation.ref<i64>
      %ticks = simulation.ref.load %arg : !simulation.ref<i64> -> i64
      %delay = simulation.time.scale %ticks by 1 signed = false : i64
      simulation.suspend.delay %delay to ^end
    ^end:
      simulation.return
    }
  }
}

// -----

// Only the generated flop waits for a signal. The initial's second delay
// can be zero or tie an edge. Keep the exclusive loop's deadline check
// before the toggle (IEEE 1800-2023 4.5, 9.4.1).
// CHECK-LABEL: module attributes
// CHECK-NOT: schedule.eval.runtime_calendar
// CHECK: llvm.call @talos_rt_v2_scheduler_prepare_periodic_aot
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_drain_periodic_aot
// CHECK: llvm.icmp "ule" {{.*}} : i64
// CHECK-NEXT: llvm.mlir.constant(21 : i32)
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_drain_periodic_aot

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32, native.closed_executable} {
  simulation.design @timed_run {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i64 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "flop"
    simulation.code_unit.decl 4 in 0 initial hierarchy "parent"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %p = simulation.spawn @clock(%ctx, %c) : !ctx, !ref -> !simulation.process
      %w = simulation.spawn @flop(%ctx, %c, %q) : !ctx, !ref, !ref -> !simulation.process
      %t = simulation.spawn @parent(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^tick
    ^tick:
      %v = simulation.ref.load %c : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.ref.store %n to %c : i1, !ref
      cf.br ^wait
    }
    simulation.func @flop(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^assign : !ref
    ^assign:
      %one = arith.constant true
      simulation.nba.enqueue %one to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func @parent(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %start = simulation.time.constant 12
      simulation.suspend.delay %start to ^run
    ^run:
      %arg = simulation.context.storage %ctx[2] : !simulation.ref<i64>
      %ticks = simulation.ref.load %arg : !simulation.ref<i64> -> i64
      %delay = simulation.time.scale %ticks by 1 signed = false : i64
      simulation.suspend.delay %delay to ^end
    ^end:
      simulation.return
    }
  }
}

// -----

// Only a timed initial writes the variable captured by the fork child.
// The child also watches a continuous copy (IEEE 1800-2023 4.9.1).
// Net 0 and storage 0 (the clock) have distinct physical roots. Either
// edge of the flop's event list resumes the same activation. Neither its
// NBA nor the change process it wakes can wake the child (4.5, 9.4.2.1).
// A failed immediate assertion reads the edge time and reports the error
// in the same activation (16.3, 20.3.1, 20.10).
// CHECK-LABEL: module attributes
// CHECK-NOT: schedule.eval.runtime_calendar
// CHECK: llvm.call @talos_rt_v2_scheduler_prepare_periodic_aot
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_drain_periodic_aot
// CHECK: llvm.icmp "ule" {{.*}} : i64
// CHECK-NEXT: llvm.mlir.constant(21 : i32)
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_drain_periodic_aot

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32, native.closed_executable} {
  simulation.design @disjoint {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i64 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.net.decl 0 in 0 : i1 design
    simulation.driver.decl 0 in 0 drives 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "flop"
    simulation.code_unit.decl 4 in 0 initial hierarchy "parent"
    simulation.code_unit.decl 5 in 0 initial hierarchy "writer"
    simulation.code_unit.decl 6 in 0 fork hierarchy "child"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "next"
    simulation.code_unit.decl 8 in 0 continuous hierarchy "copy"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p = simulation.spawn @clock(%ctx) : !ctx -> !simulation.process
      %w = simulation.spawn @flop(%ctx) : !ctx -> !simulation.process
      %s = simulation.spawn @writer(%ctx) : !ctx -> !simulation.process
      %a = simulation.spawn @copy(%ctx) : !ctx -> !simulation.process
      %d = simulation.spawn @next(%ctx) : !ctx -> !simulation.process
      %t = simulation.spawn @parent(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^tick
    ^tick:
      %c = simulation.context.storage %ctx[0] : !ref
      %v = simulation.ref.load %c : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.ref.store %n to %c : i1, !ref
      cf.br ^wait
    }
    simulation.func @flop(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      %c = simulation.context.storage %ctx[0] : !ref
      %r = simulation.context.storage %ctx[3] : !ref
      simulation.suspend.any %c, %r edges [1, 1] to ^assign : !ref, !ref
    ^assign:
      %q = simulation.context.storage %ctx[1] : !ref
      %d = simulation.context.storage %ctx[4] : !ref
      %v = simulation.ref.load %d : !ref -> i1
      simulation.nba.enqueue %v to %q : (i1, !ref) -> ()
      cf.cond_br %v, ^wait, ^report
    ^report:
      %now = simulation.time.now %ctx
      simulation.error %ctx
      %fd = arith.constant -2147483646 : i32
      %fmt = simulation.bytes.constant "failure at %0t"
      simulation.display %ctx to %fd(%fmt, %now) newline = true radix = <decimal> flags = [0, 0] <{scope = "disjoint"}> : !simulation.bytes, i64
      cf.br ^wait
    }
    simulation.func @next(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> {
      cf.br ^body
    ^body:
      %q = simulation.context.storage %ctx[1] : !ref
      %d = simulation.context.storage %ctx[4] : !ref
      %v = simulation.ref.load %q : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.ref.store %n to %d : i1, !ref
      simulation.suspend.change %q to ^body : !ref
    }
    simulation.func @copy(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 8 : i64}> {
      cf.br ^body
    ^body:
      %r = simulation.context.storage %ctx[3] : !ref
      %d = simulation.context.driver %ctx[0] : !simulation.driver<i1>
      %v = simulation.ref.load %r : !ref -> i1
      simulation.driver.drive %d = %v : !simulation.driver<i1>, i1
      simulation.suspend.change %r to ^body : !ref
    }
    simulation.func @writer(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %start = simulation.time.constant 12
      simulation.suspend.delay %start to ^release
    ^release:
      %r = simulation.context.storage %ctx[3] : !ref
      %one = arith.constant true
      simulation.ref.store %one to %r : i1, !ref
      simulation.return
    }
    simulation.func @parent(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %r = simulation.context.storage %ctx[3] : !ref
      %p = simulation.spawn @child(%ctx, %r) : !ctx, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @child(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %r: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 13 : i32, code_unit_id = 6 : i64}> {
      %n = simulation.context.net %ctx[0] : !simulation.net<i1>
      simulation.suspend.any %r, %n edges [1, 1] to ^run : !ref, !simulation.net<i1>
    ^run:
      %arg = simulation.context.storage %ctx[2] : !simulation.ref<i64>
      %ticks = simulation.ref.load %arg : !simulation.ref<i64> -> i64
      %delay = simulation.time.scale %ticks by 1 signed = false : i64
      simulation.suspend.delay %delay to ^end
    ^end:
      simulation.return
    }
  }
}
