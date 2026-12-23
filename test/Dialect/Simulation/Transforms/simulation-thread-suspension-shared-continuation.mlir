// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

// The compute graph gives an observer capture bridge the continuation ID of the
// block it leads to. Where another suspension resumes in that block itself, the
// ID would name two blocks, so the block that owns the captures is an ordinary
// one there.

module {
  simulation.design @threading {
    simulation.code_unit.decl 1 in 0 observer hierarchy "observer"
    simulation.code_unit.decl 2 in 0 initial hierarchy "shared"
    simulation.code_unit.decl 3 in 0 initial hierarchy "single"
    simulation.scope.decl 0
    simulation.func private @observer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %ref: !simulation.ref<i1> {simulation.capture_kind = 2 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 1 : i64}> {
      %value = simulation.ref.load %ref : !simulation.ref<i1> -> i1
      simulation.return %value : i1
    }

    // CHECK-LABEL: simulation.func @shared
    // CHECK: simulation.suspend.observe {{.*}} to ^[[BRIDGE:bb[0-9]+]]
    // CHECK: simulation.suspend.edge {{.*}}^[[RESUME:bb[0-9]+]]
    // CHECK: ^[[BRIDGE]](%{{.*}}: !simulation.ref<i1>):
    // CHECK-NEXT: cf.br ^[[RESUME]]{{$}}
    simulation.func @shared(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %false = arith.constant false
      %local = simulation.ref.alloc %false : i1 -> !simulation.ref<i1>
      cf.cond_br %false, ^pending, ^next
    ^pending:
      %bound = simulation.observer.bind @observer values(%local, %local : !simulation.ref<i1>, !simulation.ref<i1>) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %bound, %false conditions 0 edges [1] indices [-1] to ^resume : !simulation.observer<i1>, i1
    ^next:
      simulation.suspend.edge posedge %local to ^resume : !simulation.ref<i1>
    ^resume:
      simulation.return
    }

    // CHECK-LABEL: simulation.func @single
    // CHECK: simulation.suspend.observe {{.*}} to ^[[BRIDGE:bb[0-9]+]]
    // CHECK: ^[[BRIDGE]](%{{.*}}: !simulation.ref<i1>):
    // CHECK-NEXT: cf.br ^{{bb[0-9]+}} {schedule.observer_capture_bridge}
    simulation.func @single(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %false = arith.constant false
      %local = simulation.ref.alloc %false : i1 -> !simulation.ref<i1>
      %bound = simulation.observer.bind @observer values(%local, %local : !simulation.ref<i1>, !simulation.ref<i1>) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %bound, %false conditions 0 edges [1] indices [-1] to ^resume : !simulation.observer<i1>, i1
    ^resume:
      simulation.return
    }
  }
}
