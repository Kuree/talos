// RUN: talos-opt %s -o /dev/null \
// RUN:   --pass-pipeline='builtin.module(test-talos-simulation-schedule-analysis)' \
// RUN:   2>&1 | FileCheck %s

// IEEE 1800-2023 4.6(b), 14.16.2: each synchronous drive runs in a spawned
// helper, and the last drive executed is the value driven. Without a compute
// graph the fallback ranks follow IR order, but every drive helper takes one
// common rank, so ready helpers run in their creation order. A fork that
// makes no clocking drive keeps its own rank.
// CHECK: schedule @clocking_drives
// CHECK-NEXT: func @other entry=1
// CHECK-NEXT: bb0 rank=1
// CHECK-NEXT: func @p.$clocking_output.10 entry=2
// CHECK-NEXT: bb0 rank=2
// CHECK-NEXT: func @p.$clocking_output.9 entry=2
// CHECK-NEXT: bb0 rank=2
// CHECK-NEXT: func @root entry=0

module {
  simulation.design @clocking_drives {
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 fork hierarchy "other"
    simulation.code_unit.decl 3 in 0 fork hierarchy "p.$clocking_output.9"
    simulation.code_unit.decl 4 in 0 fork hierarchy "p.$clocking_output.10"
    simulation.scope.decl 0

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      simulation.return
    }

    simulation.func @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 13 : i32, code_unit_id = 2 : i64} {
      simulation.return
    }

    simulation.func @"p.$clocking_output.9"(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 13 : i32, code_unit_id = 3 : i64} {
      %value = arith.constant 1 : i8
      simulation.nba.enqueue %value to %target {clocking_output = 7 : i64} :
          (i8, !simulation.ref<i8>) -> ()
      simulation.return
    }

    simulation.func @"p.$clocking_output.10"(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 13 : i32, code_unit_id = 4 : i64} {
      %value = arith.constant 2 : i8
      simulation.nba.enqueue %value to %target {clocking_output = 7 : i64} :
          (i8, !simulation.ref<i8>) -> ()
      simulation.return
    }
  }
}
