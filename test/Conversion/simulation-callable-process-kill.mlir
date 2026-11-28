// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s --talos-sim-thread-runtime-statuses | FileCheck %s --check-prefix=STATUS

// IEEE 1800-2023 9.7: kill() terminates its target and every descendant. A
// zero-time function that kills the process that called it (or an ancestor)
// never resumes that process. The native callable asks the runtime, and on the
// KILL_CURRENT disposition (2) returns TALOS_RT_PROCESS_KILLED_CURRENT (23)
// through the status channel; the calling process then terminates without a
// failure, as for a kill in its own body. A function still may not suspend its
// own process (9.7): that keeps the invalid-lifecycle status (14). Resuming
// its own process, which is running and so not suspended, has no effect (9.7).

// Only a call whose callee may kill marks its status check.
// STATUS-LABEL: simulation.func @caller(
// STATUS: simulation.call @die(
// STATUS: simulation.status.check %{{.*}} caller_kill
// STATUS: simulation.call @pause(
// STATUS-NOT: caller_kill
// STATUS: simulation.call @wake(
// STATUS-NOT: caller_kill
// STATUS: simulation.return

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 0 : i32
} {
  simulation.design @callable_kill {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.caller"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.die"
    simulation.code_unit.decl 4 in 0 function hierarchy "top.pause"
    simulation.code_unit.decl 5 in 0 initial hierarchy "top.waiter"
    simulation.code_unit.decl 6 in 0 function hierarchy "top.wake"

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      %process = simulation.spawn @caller(%ctx) :
          !simulation.context -> !simulation.process
      %other = simulation.spawn @waiter(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func @caller(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 2 : i64} {
      %current = simulation.process.current
      simulation.call @die(%ctx, %current) : (!simulation.context, !simulation.process) -> ()
      simulation.call @pause(%ctx, %current) : (!simulation.context, !simulation.process) -> ()
      simulation.call @wake(%ctx, %current) : (!simulation.context, !simulation.process) -> ()
      simulation.return
    }

    simulation.func @waiter(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 5 : i64} {
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume
    ^resume:
      %current = simulation.process.current
      simulation.call @die(%ctx, %current) : (!simulation.context, !simulation.process) -> ()
      simulation.return
    }

    simulation.func private @die(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 3 : i64} {
      simulation.process.control kill %target to ^after
    ^after:
      simulation.return
    }

    simulation.func private @pause(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 4 : i64} {
      simulation.process.control suspend %target to ^after
    ^after:
      simulation.return
    }

    simulation.func private @wake(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 6 : i64} {
      simulation.process.control resume %target to ^after
    ^after:
      simulation.return
    }
  }
}

// A plain process ends cleanly when its callee killed it.
// CHECK-LABEL: llvm.func @caller(
// CHECK: %[[RESULT_BITS:.*]] = llvm.call @die(
// CHECK: llvm.cond_br %{{.*}}, ^{{.*}}, ^[[FAILED:bb[0-9]+]]
// CHECK: ^[[FAILED]]:
// CHECK-NEXT: %[[KILLED:.*]] = llvm.mlir.constant(23 : i32)
// CHECK-NEXT: %[[IS_KILLED:.*]] = llvm.icmp "eq" %[[RESULT_BITS]], %[[KILLED]]
// CHECK-NEXT: %[[OK:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: %[[RESULT:.*]] = llvm.select %[[IS_KILLED]], %[[OK]], %[[RESULT_BITS]]
// CHECK-NEXT: llvm.return %[[RESULT]]

// So does a suspendable one: its stored status stays OK and it reaches the
// shared termination.
// CHECK-LABEL: llvm.func @waiter.__talos_coro_ramp(
// CHECK: %[[WAITER_STATUS:.*]] = llvm.call @die(
// CHECK: llvm.cond_br %{{.*}}, ^{{.*}}, ^[[WAITER_FAILED:bb[0-9]+]]
// CHECK: ^[[WAITER_FAILED]]:
// CHECK-NEXT: %[[WAITER_KILLED:.*]] = llvm.mlir.constant(23 : i32)
// CHECK-NEXT: %[[WAITER_IS_KILLED:.*]] = llvm.icmp "eq" %[[WAITER_STATUS]], %[[WAITER_KILLED]]
// CHECK-NEXT: %[[WAITER_OK:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: %[[WAITER_RESULT:.*]] = llvm.select %[[WAITER_IS_KILLED]], %[[WAITER_OK]], %[[WAITER_STATUS]]
// CHECK-NEXT: %[[STATUS_FIELD:.*]] = llvm.getelementptr %arg0[0, 10]
// CHECK-NEXT: llvm.store %[[WAITER_RESULT]], %[[STATUS_FIELD]]

// A kill always goes to the runtime, whichever process it names.
// CHECK-LABEL: llvm.func @die(
// CHECK-NOT: talos_rt_v1_process_current
// CHECK: llvm.call @talos_rt_v1_process_control(
// CHECK: llvm.switch %{{.*}} : i32, ^[[LIFECYCLE:bb[0-9]+]] [
// CHECK-NEXT: 0: ^{{bb[0-9]+}},
// CHECK-NEXT: 2: ^[[KILL_CURRENT:bb[0-9]+]]
// CHECK: ^[[KILL_CURRENT]]:
// CHECK-NEXT: %[[CODE:.*]] = llvm.mlir.constant(23 : i32)
// CHECK-NEXT: llvm.return %[[CODE]]
// CHECK: ^[[LIFECYCLE]]:
// CHECK-NEXT: llvm.mlir.constant(14 : i32)

// A suspend of the current process is refused before the runtime call.
// CHECK-LABEL: llvm.func @pause(
// CHECK: %[[CURRENT:.*]] = llvm.call @talos_rt_v1_process_current(
// CHECK-NEXT: %[[SELF:.*]] = llvm.icmp "eq" %[[CURRENT]], %arg1
// CHECK-NEXT: llvm.cond_br %[[SELF]], ^[[REFUSED:bb[0-9]+]], ^{{bb[0-9]+}}
// CHECK: ^[[REFUSED]]:
// CHECK-NEXT: llvm.mlir.constant(14 : i32)

// A resume of the current process completes without the runtime.
// CHECK-LABEL: llvm.func @wake(
// CHECK: %[[WAKER:.*]] = llvm.call @talos_rt_v1_process_current(
// CHECK-NEXT: %[[WAKES_SELF:.*]] = llvm.icmp "eq" %[[WAKER]], %arg1
// CHECK-NEXT: llvm.cond_br %[[WAKES_SELF]], ^[[DONE:bb[0-9]+]], ^{{bb[0-9]+}}
// CHECK: ^[[DONE]]:
// CHECK-NEXT: llvm.br
