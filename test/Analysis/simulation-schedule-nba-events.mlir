// RUN: talos-opt %s -o /dev/null \
// RUN:   --pass-pipeline='builtin.module(test-talos-simulation-schedule-analysis)' \
// RUN:   2>&1 | FileCheck %s

// IEEE 1800-2023 4.6(b), 10.4.2: each nonblocking assignment with an event
// control waits in a spawned helper, and those that one event releases take
// effect in the order their statements executed. The helpers take one common
// rank, so ready helpers run in their creation order. Another fork that
// enqueues a nonblocking assignment keeps its own rank.
// CHECK: schedule @nba_events
// CHECK-NEXT: func @other entry=1
// CHECK-NEXT: bb0 rank=1
// CHECK-NEXT: func @p.$nba_event.10 entry=2
// CHECK-NEXT: bb0 rank=2
// CHECK-NEXT: func @p.$nba_event.9 entry=2
// CHECK-NEXT: bb0 rank=2
// CHECK-NEXT: func @root entry=0

module {
  simulation.design @nba_events {
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 fork hierarchy "other"
    simulation.code_unit.decl 3 in 0 fork hierarchy "p.$nba_event.9"
    simulation.code_unit.decl 4 in 0 fork hierarchy "p.$nba_event.10"
    simulation.scope.decl 0

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }

    simulation.func @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64}> {
      %value = arith.constant 0 : i8
      simulation.nba.enqueue %value to %target :
          (i8, !simulation.ref<i8>) -> ()
      simulation.return
    }

    simulation.func @"p.$nba_event.9"(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 3 : i64}> attributes {simulation.nba_event_action} {
      %value = arith.constant 1 : i8
      simulation.nba.enqueue %value to %target :
          (i8, !simulation.ref<i8>) -> ()
      simulation.return
    }

    simulation.func @"p.$nba_event.10"(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 4 : i64}> attributes {simulation.nba_event_action} {
      %value = arith.constant 2 : i8
      simulation.nba.enqueue %value to %target :
          (i8, !simulation.ref<i8>) -> ()
      simulation.return
    }
  }
}
