// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1: any NBA targeting a storage root watched by an
// own_updates_ignored_wait must use dynamic_frontier so per-process ownership
// is preserved across all writers sharing that root, while unrelated roots
// keep static NBA storage.

// CHECK-LABEL: simulation.func @comb(
// CHECK: simulation.nba.enqueue {{.*}} <{site = #schedule.nba_site<id = {{[0-9]+}}, commit = {{[0-9]+}}, storage = dynamic_frontier>}>
// CHECK: simulation.suspend.change {{.*}} {schedule.own_updates_ignored_wait

// CHECK-LABEL: simulation.func @shared_writer(
// CHECK: simulation.nba.enqueue {{.*}} <{site = #schedule.nba_site<id = {{[0-9]+}}, commit = {{[0-9]+}}, storage = dynamic_frontier>}>

// CHECK-LABEL: simulation.func @unrelated_writer(
// CHECK: simulation.nba.enqueue {{.*}} <{site = #schedule.nba_site<id = {{[0-9]+}}, commit = {{[0-9]+}}, storage = fixed_slot>}>

!ref = !simulation.ref<!simulation.packed_array<1 : 0 x i1>>
module {
  simulation.design @own_updates_ignored_nba {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.storage.decl 1 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.comb"
    simulation.code_unit.decl 2 in 0 always hierarchy "top.shared_writer"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.unrelated_writer"

    simulation.func @comb(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %b: !ref {simulation.capture_kind = 3 : i32,
                  simulation.descriptor_id = 0 : i64})
        <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %bit0 = simulation.ref.extract %b from 0 : !ref -> !simulation.ref<i1>
      %val = simulation.ref.load %bit0 : !simulation.ref<i1> -> i1
      %true = arith.constant true
      %inv = arith.xori %val, %true : i1
      simulation.nba.enqueue %inv to %bit0 : (i1, !simulation.ref<i1>) -> ()
      simulation.suspend.change %bit0 to ^body
          {schedule.own_updates_ignored_wait, schedule.procedural_event_wait} : !simulation.ref<i1>
    }

    simulation.func @shared_writer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %b: !ref {simulation.capture_kind = 3 : i32,
                  simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %bit0 = simulation.ref.extract %b from 0 : !ref -> !simulation.ref<i1>
      %one = arith.constant true
      simulation.nba.enqueue %one to %bit0 : (i1, !simulation.ref<i1>) -> ()
      simulation.return
    }

    simulation.func @unrelated_writer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %u: !ref {simulation.capture_kind = 3 : i32,
                  simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %bit0 = simulation.ref.extract %u from 0 : !ref -> !simulation.ref<i1>
      %one = arith.constant true
      simulation.nba.enqueue %one to %bit0 : (i1, !simulation.ref<i1>) -> ()
      simulation.return
    }
  }
}
