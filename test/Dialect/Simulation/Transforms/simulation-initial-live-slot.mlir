// RUN: talos-opt %s --talos-sim-materialize-clocked-control | FileCheck %s --check-prefix=STATE
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-materialize-clocked-control,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion))' | FileCheck %s --check-prefix=EVAL

// IEEE 1800-2023 9.2.1: an initial procedure executes once. A procedure that
// can finish after its one signal wait gets a private live bit, set before the
// wait and cleared where it finishes, and its continuation runs only while the
// bit is set. The eval scheduler may wake its body after it finished; the bit
// makes that wake do nothing. The bit is internal state, which neither VPI nor
// a waveform dump sees. SystemVerilog shapes and their eval owners are
// checked in test/Conversion/simulation-initial-*.sv.

// STATE: simulation.storage.decl [[LIVE:[0-9]+]] in 0 : i1 design {observability = 0 : i32, simulation.internal_state}
// STATE-LABEL: simulation.func @once(
// STATE-SAME: schedule.initial_live_slot = [[LIVE]] : i64
// STATE: %[[TRUE:.+]] = arith.constant true
// STATE: %[[SET:.+]] = simulation.context.storage %arg0[[[LIVE]]]
// STATE: simulation.ref.store %[[TRUE]] to %[[SET]]
// STATE: simulation.suspend.change %arg1 to ^[[GUARD:bb[0-9]+]]
// STATE: ^[[GUARD]]:
// STATE: %[[READ:.+]] = simulation.context.storage %arg0[[[LIVE]]]
// STATE: %[[ALIVE:.+]] = simulation.ref.load %[[READ]]
// STATE: cf.cond_br %[[ALIVE]], ^[[BODY:bb[0-9]+]], ^[[DONE:bb[0-9]+]]
// STATE: ^[[BODY]]:
// STATE: simulation.ref.store %{{.+}} to %arg2
// STATE: %[[FALSE:.+]] = arith.constant false
// STATE: %[[CLEAR:.+]] = simulation.context.storage %arg0[[[LIVE]]]
// STATE: simulation.ref.store %[[FALSE]] to %[[CLEAR]]
// STATE-NEXT: simulation.return
// STATE: ^[[DONE]]:
// STATE-NEXT: simulation.return

// A process whose handle is used gets no live bit: through the handle another
// process could kill it while it waits, leaving the bit set, or query a status
// that an eval activation does not update (IEEE 1800-2023 9.7).
// STATE-LABEL: simulation.func @watched(
// STATE-NOT: schedule.initial_live_slot
// STATE-NOT: simulation.context.storage %arg0[[[LIVE]]]
// STATE: simulation.return
// STATE: simulation.storage.decl [[EARLY:[0-9]+]] in 0 : i1 design {observability = 0 : i32, simulation.internal_state}

// A procedure that can finish without reaching its wait clears the bit on that
// path too. The guard passes the continuation's operands on, and the other
// predecessor still enters the continuation directly.
// STATE-LABEL: simulation.func @early(
// STATE-SAME: schedule.initial_live_slot = [[EARLY]] : i64
// STATE: cf.cond_br %{{.+}}, ^[[WAIT:bb[0-9]+]], ^[[CONT:bb[0-9]+]](%[[ONE:.+]] : !simulation.logic<1>)
// STATE: ^[[WAIT]]:
// STATE: simulation.context.storage %arg0[[[EARLY]]]
// STATE: simulation.suspend.change %arg1 to ^[[EGUARD:bb[0-9]+]](%[[ONE]] : !simulation.logic<1>)
// STATE: ^[[EGUARD]](%[[CARRIED:.+]]: !simulation.logic<1>):
// STATE: %[[EREAD:.+]] = simulation.context.storage %arg0[[[EARLY]]]
// STATE: %[[EALIVE:.+]] = simulation.ref.load %[[EREAD]]
// STATE: cf.cond_br %[[EALIVE]], ^[[CONT]](%[[CARRIED]] : !simulation.logic<1>), ^[[EDONE:bb[0-9]+]]
// STATE: ^[[CONT]](%[[VALUE:.+]]: !simulation.logic<1>):
// STATE: simulation.ref.store %[[VALUE]] to %arg2
// STATE: %[[EFALSE:.+]] = arith.constant false
// STATE: %[[ECLEAR:.+]] = simulation.context.storage %arg0[[[EARLY]]]
// STATE: simulation.ref.store %[[EFALSE]] to %[[ECLEAR]]
// STATE-NEXT: simulation.return
// STATE: ^[[EDONE]]:
// STATE-NEXT: simulation.return

// A loop never ends, and a procedure with two waits is not a one-wait shape.
// STATE-LABEL: simulation.func @loop(
// STATE-NOT: schedule.initial_live_slot
// STATE-NOT: simulation.storage.decl
// STATE-LABEL: simulation.func @twice(
// STATE-NOT: schedule.initial_live_slot
// STATE-NOT: simulation.context.storage %arg0[[[LIVE]]]
// STATE: simulation.return

// A procedure that can finish gets an eval body only if a wake after it
// finished is inert: through its live bit, or as an arming copy, which only
// sets a bit that is never cleared (IEEE 1800-2023 9.4.2). @watched gets none.
// EVAL-NOT: @watched.__talos_eval_body
// EVAL-LABEL: simulation.func private @once.__talos_eval_body_0(
// EVAL: %[[READ:.+]] = simulation.context.storage %arg0[2]
// EVAL: %[[ALIVE:.+]] = simulation.ref.load %[[READ]]
// EVAL: cf.cond_br %[[ALIVE]], ^[[BODY:bb[0-9]+]], ^[[DONE:bb[0-9]+]]
// EVAL: ^[[DONE]]:
// EVAL-NEXT: simulation.return
// EVAL: ^[[BODY]]:
// EVAL: simulation.ref.store %{{.+}} to %arg2
// EVAL-NOT: @watched.__talos_eval_body
// EVAL-LABEL: simulation.func private @early.__talos_eval_body_0(
// EVAL: simulation.context.storage %arg0[3]
// EVAL-NOT: @watched.__talos_eval_body
// EVAL-LABEL: simulation.func private @armed.__talos_eval_body_0(
// EVAL-NOT: @watched.__talos_eval_body
// EVAL-LABEL: simulation.func private @loop.__talos_eval_body_0(
// EVAL-NOT: @watched.__talos_eval_body

!v = !simulation.logic<8>
!b = !simulation.logic<1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @initial_live {
    simulation.scope.decl 0 hierarchy "initial_live"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "initial_live.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "initial_live.once"
    simulation.code_unit.decl 3 in 0 initial hierarchy "initial_live.loop"
    simulation.code_unit.decl 4 in 0 initial hierarchy "initial_live.twice"
    simulation.code_unit.decl 5 in 0 initial hierarchy "initial_live.watched"
    simulation.code_unit.decl 6 in 0 initial hierarchy "initial_live.early"
    simulation.code_unit.decl 7 in 0 initial hierarchy "initial_live.armed"
    simulation.storage.decl 0 in 0 : !v design
    simulation.storage.decl 1 in 0 : !b design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<!v>
      %x = simulation.context.storage %ctx[1] : !simulation.ref<!b>
      %a = simulation.spawn @once(%ctx, %q, %x) : !simulation.context, !simulation.ref<!v>, !simulation.ref<!b> -> !simulation.process
      %l = simulation.spawn @loop(%ctx, %q, %x) : !simulation.context, !simulation.ref<!v>, !simulation.ref<!b> -> !simulation.process
      %t = simulation.spawn @twice(%ctx, %q, %x) : !simulation.context, !simulation.ref<!v>, !simulation.ref<!b> -> !simulation.process
      %w = simulation.spawn @watched(%ctx, %q, %x) : !simulation.context, !simulation.ref<!v>, !simulation.ref<!b> -> !simulation.process
      %s = simulation.process.status %w
      %e = simulation.spawn @early(%ctx, %q, %x) : !simulation.context, !simulation.ref<!v>, !simulation.ref<!b> -> !simulation.process
      %r = simulation.spawn @armed(%ctx, %q, %x) : !simulation.context, !simulation.ref<!v>, !simulation.ref<!b> -> !simulation.process
      %rs = simulation.process.status %r
      simulation.return
    }
    simulation.func @once(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<!v> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %x: !simulation.ref<!b> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        attributes {entry_kind = 1 : i32, code_unit_id = 2 : i64} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %q to ^set {site = #schedule.continuation<id = 1>} : !simulation.ref<!v>
    ^set:
      %one = simulation.logic.constant true, false : !b
      simulation.ref.store %one to %x : !b, !simulation.ref<!b>
      simulation.return
    }
    simulation.func @watched(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<!v> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %x: !simulation.ref<!b> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        attributes {entry_kind = 1 : i32, code_unit_id = 5 : i64} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %q to ^set {site = #schedule.continuation<id = 5>} : !simulation.ref<!v>
    ^set:
      %one = simulation.logic.constant true, false : !b
      simulation.ref.store %one to %x : !b, !simulation.ref<!b>
      simulation.return
    }
    simulation.func @early(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<!v> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %x: !simulation.ref<!b> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        attributes {entry_kind = 1 : i32, code_unit_id = 6 : i64} {
      %wait = arith.constant false
      %one = simulation.logic.constant true, false : !b
      cf.cond_br %wait, ^wait, ^set(%one : !b)
    ^wait:
      simulation.suspend.change %q to ^set(%one : !b) {site = #schedule.continuation<id = 6>} : !simulation.ref<!v>
    ^set(%value: !b):
      simulation.ref.store %value to %x : !b, !simulation.ref<!b>
      simulation.return
    }
    simulation.func @armed(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<!v> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %x: !simulation.ref<!b> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        attributes {entry_kind = 1 : i32, code_unit_id = 7 : i64, schedule.arming_copy} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %q to ^set {site = #schedule.continuation<id = 7>} : !simulation.ref<!v>
    ^set:
      %one = simulation.logic.constant true, false : !b
      simulation.ref.store %one to %x : !b, !simulation.ref<!b>
      simulation.return
    }
    simulation.func @loop(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<!v> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %x: !simulation.ref<!b> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        attributes {entry_kind = 1 : i32, code_unit_id = 3 : i64} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %q to ^set {site = #schedule.continuation<id = 2>} : !simulation.ref<!v>
    ^set:
      %one = simulation.logic.constant true, false : !b
      simulation.ref.store %one to %x : !b, !simulation.ref<!b>
      cf.br ^wait
    }
    simulation.func @twice(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<!v> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %x: !simulation.ref<!b> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        attributes {entry_kind = 1 : i32, code_unit_id = 4 : i64} {
      cf.br ^first
    ^first:
      simulation.suspend.change %q to ^second {site = #schedule.continuation<id = 3>} : !simulation.ref<!v>
    ^second:
      simulation.suspend.change %q to ^set {site = #schedule.continuation<id = 4>} : !simulation.ref<!v>
    ^set:
      %one = simulation.logic.constant true, false : !b
      simulation.ref.store %one to %x : !b, !simulation.ref<!b>
      simulation.return
    }
  }
}
