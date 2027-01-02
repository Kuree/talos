// RUN: talos-opt %s --test-talos-source-memory -o /dev/null 2>&1 | FileCheck %s

// CHECK: @direct_and_slice
// CHECK-NEXT: load %{{.*}} tag=direct forwarded=%{{.*}}
// CHECK-NEXT: load %{{.*}} tag=slice slice=%{{.*}}
// CHECK: @killed_by_suspend
// CHECK-NEXT: load %{{.*}} tag=after_wait none

!c = !simulation.context
!r16 = !simulation.ref<!simulation.logic<16>>
!r8 = !simulation.ref<!simulation.logic<8>>
module {
  simulation.design @source_memory {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<16> design
    simulation.code_unit.decl 1 in 0 function hierarchy "direct_and_slice"
    simulation.code_unit.decl 2 in 0 initial hierarchy "killed_by_suspend"

    simulation.func @direct_and_slice(%ctx: !c {simulation.capture_kind = 0 : i32}) -> !simulation.logic<8> <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r16
      %val = simulation.logic.constant 42 : i16, 0 : i16 : !simulation.logic<16>
      simulation.ref.store %val to %s : !simulation.logic<16>, !r16
      %whole = simulation.ref.load %s {test.tag = "direct"} : !r16 -> !simulation.logic<16>
      %sub = simulation.ref.extract %s from 4 : !r16 -> !r8
      %part = simulation.ref.load %sub {test.tag = "slice"} : !r8 -> !simulation.logic<8>
      simulation.return %part : !simulation.logic<8>
    }

    simulation.func @killed_by_suspend(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r16
      %val = simulation.logic.constant 1 : i16, 0 : i16 : !simulation.logic<16>
      simulation.ref.store %val to %s : !simulation.logic<16>, !r16
      %d = simulation.time.constant 1
      simulation.suspend.delay %d to ^resume
    ^resume:
      %after = simulation.ref.load %s {test.tag = "after_wait"} : !r16 -> !simulation.logic<16>
      simulation.return
    }
  }
}
