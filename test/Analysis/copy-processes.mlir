// RUN: talos-opt %s --test-talos-copy-processes -o /dev/null 2>&1 | FileCheck %s

// CHECK: @plain_copy copy src=1 dst=2
// CHECK: @modified_copy none

!c = !simulation.context
!r8 = !simulation.ref<i8>
module {
  simulation.design @copy_procs {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "plain_copy"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "modified_copy"

    simulation.func @plain_copy(
        %ctx: !c {simulation.capture_kind = 0 : i32},
        %src: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %dst: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %v = simulation.ref.load %src : !r8 -> i8
      simulation.ref.store %v to %dst : i8, !r8
      simulation.suspend.change %src to ^body : !r8
    }

    simulation.func @modified_copy(
        %ctx: !c {simulation.capture_kind = 0 : i32},
        %src: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %dst: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      %one = arith.constant 1 : i8
      cf.br ^body
    ^body:
      %v = simulation.ref.load %src : !r8 -> i8
      %inc = arith.addi %v, %one : i8
      simulation.ref.store %inc to %dst : i8, !r8
      simulation.suspend.change %src to ^body : !r8
    }
  }
}
