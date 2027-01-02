// RUN: talos-opt %s --test-talos-reference-writes -o /dev/null 2>&1 | FileCheck %s

// CHECK: design @ref_writes
// CHECK-NEXT: @caller
// CHECK-NEXT: tag=ro may_write=false
// CHECK-NEXT: tag=rw may_write=true
// CHECK-NEXT: @callee_read
// CHECK-NEXT: arg 1 may_write=false bound=false
// CHECK-NEXT: @callee_write
// CHECK-NEXT: arg 1 may_write=true bound=false

!c = !simulation.context
!r8 = !simulation.ref<i8>
module {
  simulation.design @ref_writes {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "caller"
    simulation.code_unit.decl 2 in 0 function hierarchy "callee_read"
    simulation.code_unit.decl 3 in 0 function hierarchy "callee_write"

    simulation.func @caller(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s0 = simulation.context.storage %ctx[0] {test.tag = "ro"} : !r8
      %s1 = simulation.context.storage %ctx[1] {test.tag = "rw"} : !r8
      %v = simulation.call @callee_read(%ctx, %s0) : (!c, !r8) -> i8
      simulation.call @callee_write(%ctx, %s1, %v) : (!c, !r8, i8) -> ()
      simulation.return
    }

    simulation.func @callee_read(%ctx: !c {simulation.capture_kind = 0 : i32}, %r: !r8 {simulation.capture_kind = 1 : i32}) -> i8 <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %v = simulation.ref.load %r : !r8 -> i8
      simulation.return %v : i8
    }

    simulation.func @callee_write(%ctx: !c {simulation.capture_kind = 0 : i32}, %r: !r8 {simulation.capture_kind = 1 : i32}, %v: i8 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      simulation.ref.store %v to %r : i8, !r8
      simulation.return
    }
  }
}
