// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-inline{opt-level=3 synchronous-tasks=true tiny-cost=0 specialization-cost=0}))' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-inline{opt-level=3 tiny-cost=0 specialization-cost=0}))' | FileCheck %s --check-prefix=VPI

// IEEE 1800-2023 13.3: a task without time control runs to completion inside
// its caller's activation, and without VPI its activation has no observable
// frame (37.12, 37.43). Its enable becomes an ordinary call of a function copy
// of the task, nested enables included, so every tier runs it inside the
// caller's activation; the inliner then treats the copy like any function
// (inlining is disabled here to show the copies). A $finish, $fatal or, in
// batch mode, $stop in the task, or in a function it calls, still ends the
// caller (20.2, 20.10), so the caller polls after the copy. The copy is no DPI export; C still enables
// the task (35.8).
//
// A task keeps its enable when it may suspend, may end its program ($exit,
// 24.7), has an output format that names the running code unit (%m,
// 21.2.1.5), or enables such a task. An always_comb also keeps its enables:
// it is sensitive to what its tasks write, unlike what it writes itself
// (9.2.2.2.1).

module {
  simulation.design @synchronous_tasks {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 always hierarchy "actor"
    simulation.code_unit.decl 2 in 0 task hierarchy "outer"
    simulation.code_unit.decl 3 in 0 task hierarchy "inner"
    simulation.code_unit.decl 4 in 0 task hierarchy "waits"
    simulation.code_unit.decl 5 in 0 task hierarchy "unscoped"
    simulation.code_unit.decl 6 in 0 task hierarchy "calls_unscoped"
    simulation.code_unit.decl 7 in 0 task hierarchy "finishes"
    simulation.code_unit.decl 8 in 0 always_comb hierarchy "comb"
    simulation.code_unit.decl 9 in 0 function hierarchy "helper"
    simulation.code_unit.decl 10 in 0 task hierarchy "quiet"
    simulation.code_unit.decl 11 in 0 task hierarchy "fails"
    simulation.code_unit.decl 12 in 0 task hierarchy "exits"
    simulation.code_unit.decl 13 in 0 task hierarchy "stops"

    simulation.func @actor(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        attributes {code_unit_id = 1 : i64, entry_kind = 3 : i32} {
      cf.br ^outer
    ^outer:
      simulation.task.call @outer(%ctx, %out) arguments 2 to ^quiet
          : !simulation.context, !simulation.ref<i8>
    ^quiet:
      simulation.task.call @quiet(%ctx, %out) arguments 2 to ^waits
          : !simulation.context, !simulation.ref<i8>
    ^waits:
      simulation.task.call @waits(%ctx) arguments 1 to ^unscoped
          : !simulation.context
    ^unscoped:
      simulation.task.call @calls_unscoped(%ctx) arguments 1 to ^finishes
          : !simulation.context
    ^finishes:
      simulation.task.call @finishes(%ctx) arguments 1 to ^fails
          : !simulation.context
    ^fails:
      simulation.task.call @fails(%ctx) arguments 1 to ^stops
          : !simulation.context
    ^stops:
      simulation.task.call @stops(%ctx) arguments 1 to ^exits
          : !simulation.context
    ^exits:
      simulation.task.call @exits(%ctx) arguments 1 to ^done
          : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func @comb(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %out: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        attributes {code_unit_id = 8 : i64, entry_kind = 4 : i32} {
      simulation.task.call @inner(%ctx, %out) arguments 2 to ^done
          : !simulation.context, !simulation.ref<i8>
    ^done:
      simulation.return
    }

    simulation.func private @outer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %o: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        attributes {code_unit_id = 2 : i64, entry_kind = 12 : i32,
                    dpi.export, dpi.c_identifier = "outer",
                    dpi.scope_id = 0 : i64, dpi.export_id = 1 : i32,
                    dpi.logical_inputs = 0 : i32, dpi.abi_signature = [],
                    dpi.aggregate_layouts = []} {
      simulation.task.call @inner(%ctx, %o) arguments 2 to ^done
          : !simulation.context, !simulation.ref<i8>
    ^done:
      simulation.return
    }

    simulation.func private @inner(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %o: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        attributes {code_unit_id = 3 : i64, entry_kind = 12 : i32} {
      simulation.call @helper(%ctx) : (!simulation.context) -> ()
      %ended = simulation.termination.requested %ctx
      cf.cond_br %ended, ^end, ^store
    ^store:
      %one = arith.constant 1 : i8
      simulation.ref.store %one to %o : i8, !simulation.ref<i8>
      simulation.return
    ^end:
      simulation.return
    }

    simulation.func private @helper(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {code_unit_id = 9 : i64, entry_kind = 8 : i32} {
      %verbosity = arith.constant 1 : i32
      simulation.finish %ctx, %verbosity
      simulation.return
    }

    simulation.func private @quiet(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %o: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        attributes {code_unit_id = 10 : i64, entry_kind = 12 : i32} {
      %two = arith.constant 2 : i8
      simulation.ref.store %two to %o : i8, !simulation.ref<i8>
      simulation.return
    }

    simulation.func private @waits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {code_unit_id = 4 : i64, entry_kind = 12 : i32} {
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume
    ^resume:
      simulation.return
    }

    simulation.func private @unscoped(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {code_unit_id = 5 : i64, entry_kind = 12 : i32} {
      %stdout = arith.constant -2147483647 : i32
      %format = simulation.bytes.constant "%m"
      simulation.display %ctx to %stdout(%format) newline = true radix = <decimal> flags = [0] : !simulation.bytes
      simulation.return
    }

    simulation.func private @calls_unscoped(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {code_unit_id = 6 : i64, entry_kind = 12 : i32} {
      simulation.task.call @unscoped(%ctx) arguments 1 to ^done
          : !simulation.context
    ^done:
      simulation.return
    }

    simulation.func private @finishes(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {code_unit_id = 7 : i64, entry_kind = 12 : i32} {
      %verbosity = arith.constant 1 : i32
      simulation.finish %ctx, %verbosity
      simulation.return
    }

    simulation.func private @fails(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {code_unit_id = 11 : i64, entry_kind = 12 : i32} {
      %verbosity = arith.constant 1 : i32
      simulation.fatal %ctx, %verbosity
      simulation.return
    }

    simulation.func private @stops(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {code_unit_id = 13 : i64, entry_kind = 12 : i32} {
      %verbosity = arith.constant 1 : i32
      simulation.stop %ctx, %verbosity
      simulation.return
    }

    simulation.func private @exits(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {code_unit_id = 12 : i64, entry_kind = 12 : i32} {
      simulation.program.exit %ctx
      simulation.return
    }
  }
}

// CHECK-LABEL: simulation.func @actor(
// CHECK-SAME: %[[CTX:[A-Za-z0-9_]+]]: !simulation.context
// CHECK-SAME: %[[OUT:[A-Za-z0-9_]+]]: !simulation.ref<i8>
// CHECK: simulation.call @[[OUTER:outer.__talos_call[A-Za-z0-9_]*]](%[[CTX]], %[[OUT]])
// CHECK-NEXT: %[[ENDED:.*]] = simulation.termination.requested %[[CTX]]
// CHECK-NEXT: cf.cond_br %[[ENDED]], ^[[END:bb[0-9]+]], ^[[QUIET:bb[0-9]+]]
// CHECK: ^[[QUIET]]:
// CHECK-NEXT: simulation.call @[[QUIET_COPY:quiet.__talos_call[A-Za-z0-9_]*]](%[[CTX]], %[[OUT]])
// CHECK-NEXT: cf.br ^[[WAITS:bb[0-9]+]]
// CHECK: ^[[WAITS]]:
// CHECK-NEXT: simulation.task.call @waits(
// CHECK: simulation.task.call @calls_unscoped(
// CHECK: simulation.call @[[FINISHES:finishes.__talos_call[A-Za-z0-9_]*]](%[[CTX]])
// CHECK-NEXT: %[[FINISHED:.*]] = simulation.termination.requested %[[CTX]]
// CHECK-NEXT: cf.cond_br %[[FINISHED]], ^[[FINISH_END:bb[0-9]+]], ^[[FAILS:bb[0-9]+]]
// CHECK: ^[[FAILS]]:
// CHECK-NEXT: simulation.call @[[FAILS_COPY:fails.__talos_call[A-Za-z0-9_]*]](%[[CTX]])
// CHECK-NEXT: %[[FAILED:.*]] = simulation.termination.requested %[[CTX]]
// CHECK-NEXT: cf.cond_br %[[FAILED]], ^[[FAIL_END:bb[0-9]+]], ^[[STOPS:bb[0-9]+]]
// CHECK: ^[[STOPS]]:
// CHECK-NEXT: simulation.call @[[STOPS_COPY:stops.__talos_call[A-Za-z0-9_]*]](%[[CTX]])
// CHECK-NEXT: %[[STOPPED:.*]] = simulation.termination.requested %[[CTX]]
// CHECK-NEXT: cf.cond_br %[[STOPPED]], ^[[STOP_END:bb[0-9]+]], ^[[EXITS:bb[0-9]+]]
// CHECK: ^[[EXITS]]:
// CHECK-NEXT: simulation.task.call @exits(
// CHECK: ^[[STOP_END]]:
// CHECK-NEXT: simulation.return
// CHECK: ^[[FAIL_END]]:
// CHECK-NEXT: simulation.return
// CHECK: ^[[FINISH_END]]:
// CHECK-NEXT: simulation.return
// CHECK: ^[[END]]:
// CHECK-NEXT: simulation.return

// CHECK-LABEL: simulation.func @comb(
// CHECK-NEXT: simulation.task.call @inner(

// CHECK: simulation.func private @[[OUTER]](
// CHECK-SAME: code_unit_id = [[OUTER_UNIT:[0-9]+]] : i64
// CHECK-NOT: dpi.
// CHECK-SAME: entry_kind = 8 : i32
// CHECK-NOT: dpi.
// CHECK-SAME: {
// CHECK: simulation.call @[[INNER:inner.__talos_call[A-Za-z0-9_]*]](
// CHECK-NEXT: simulation.termination.requested
// CHECK-NOT: simulation.task.call
// CHECK: simulation.func private @[[INNER]](
// CHECK-SAME: entry_kind = 8 : i32
// CHECK: simulation.ref.store
// CHECK-NOT: simulation.task.call

// CHECK: simulation.func private @calls_unscoped(
// CHECK-NEXT: simulation.task.call @unscoped(
// CHECK: simulation.func private @[[FINISHES]](
// CHECK-SAME: entry_kind = 8 : i32
// CHECK: simulation.finish
// CHECK-NEXT: simulation.return
// CHECK: simulation.func private @[[FAILS_COPY]](
// CHECK-SAME: entry_kind = 8 : i32
// CHECK: simulation.fatal
// CHECK-NEXT: simulation.return
// CHECK: simulation.func private @[[STOPS_COPY]](
// CHECK-SAME: entry_kind = 8 : i32
// CHECK: simulation.stop
// CHECK-NEXT: simulation.return
// CHECK-NOT: exits.__talos_call
// CHECK-DAG: simulation.code_unit.decl [[OUTER_UNIT]] in 0 function hierarchy "[[OUTER]]"
// CHECK-DAG: simulation.code_unit.decl {{[0-9]+}} in 0 function hierarchy "[[INNER]]"

// With VPI a task frame is observable, so every enable stays.
// VPI-LABEL: simulation.func @actor(
// VPI: simulation.task.call @outer(
// VPI-NOT: __talos_call
