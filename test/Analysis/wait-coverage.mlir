// RUN: talos-opt %s --test-talos-wait-coverage -o /dev/null 2>&1 | FileCheck %s

// CHECK: @complete_wait watched=1 carries_state=false covers_reads=true
// CHECK: @missing_read watched=1 carries_state=false covers_reads=false
// CHECK: @edge_wait none

!c = !simulation.context
!r8 = !simulation.ref<i8>
module {
  simulation.design @wait_cov {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "complete_wait"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "missing_read"
    simulation.code_unit.decl 3 in 0 always hierarchy "edge_wait"

    simulation.func @complete_wait(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %s0 = simulation.context.storage %ctx[0] : !r8
      %s1 = simulation.context.storage %ctx[1] : !r8
      cf.br ^body
    ^body:
      %v = simulation.ref.load %s0 : !r8 -> i8
      simulation.ref.store %v to %s1 : i8, !r8
      simulation.suspend.any %s0 edges [0] to ^body : !r8
    }

    simulation.func @missing_read(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %s0 = simulation.context.storage %ctx[0] : !r8
      %s1 = simulation.context.storage %ctx[1] : !r8
      cf.br ^body
    ^body:
      %v0 = simulation.ref.load %s0 : !r8 -> i8
      %v1 = simulation.ref.load %s1 : !r8 -> i8
      %sum = arith.addi %v0, %v1 : i8
      simulation.ref.store %sum to %s1 : i8, !r8
      simulation.suspend.any %s0 edges [0] to ^body : !r8
    }

    simulation.func @edge_wait(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %s0 = simulation.context.storage %ctx[0] : !r8
      cf.br ^body
    ^body:
      simulation.suspend.edge posedge %s0 to ^body : !r8
    }
  }
}
