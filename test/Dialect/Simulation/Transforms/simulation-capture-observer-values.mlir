// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-capture-observer-values))' | FileCheck %s

// IEEE 1800-2023 13.3.1: automatic task items cannot be accessed by
// hierarchical references. A cell whose every use is a whole load, a store
// into it or an observer binding whose evaluator only loads it is written
// only by its own process, which is suspended while the observer is bound:
// the binding takes its value and drops the dependency, and the evaluator
// reads the formal directly.

// CHECK-LABEL: simulation.func private @equal(
// CHECK-SAME: %[[STATE:[^:]+]]: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
// CHECK-SAME: %[[GOAL:[^:]+]]: i8 {simulation.capture_kind = 2 : i32}) -> i1
// CHECK-NEXT: %[[LOADED:.+]] = simulation.ref.load %[[STATE]]
// CHECK-NEXT: %[[EQUAL:.+]] = arith.cmpi eq, %[[LOADED]], %[[GOAL]] : i8
// CHECK-NEXT: simulation.return %[[EQUAL]] : i1
// CHECK-LABEL: simulation.func @process(
// CHECK-SAME: %{{[^:]+}}: !simulation.context {{.*}}, %[[ARG:[^:]+]]: !simulation.ref<i8>
// CHECK: %[[CELL:.+]] = simulation.ref.alloc
// CHECK: %[[VALUE:.+]] = simulation.ref.load %[[CELL]] : !simulation.ref<i8> -> i8
// CHECK-NEXT: simulation.observer.bind @equal values(%[[ARG]], %[[VALUE]], %[[ARG]] : !simulation.ref<i8>, i8, !simulation.ref<i8>) captures 2
// CHECK-NEXT: simulation.suspend.observe
simulation.design @value {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "value.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "value.process"
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
    %1 = simulation.ref.load %goal : !simulation.ref<i8> -> i8
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    simulation.ref.store %base to %goal : i8, !simulation.ref<i8>
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %observer, %false conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    %0 = simulation.ref.load %goal : !simulation.ref<i8> -> i8
    simulation.ref.store %0 to %state : i8, !simulation.ref<i8>
    simulation.return
  }
}

// -----

// A cell passed to a call may be written by the callee: keep the reference.

// CHECK-LABEL: simulation.design @escape
// CHECK: %{{[^:]+}}: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
// CHECK: simulation.observer.bind @equal values({{.*}} : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2
simulation.design @escape {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "escape.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "escape.process"
  simulation.code_unit.decl 3 in 0 function hierarchy "escape.touch"
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
    %1 = simulation.ref.load %goal : !simulation.ref<i8> -> i8
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func private @touch(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %cell: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
    simulation.return
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    simulation.call @touch(%ctx, %goal) : (!simulation.context, !simulation.ref<i8>) -> ()
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %observer, %false conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    simulation.return
  }
}

// -----

// A store between the binding and the suspension changes the value the
// observer must see.

// CHECK-LABEL: simulation.design @late_store
// CHECK: simulation.observer.bind @equal values({{.*}} : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2
simulation.design @late_store {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "late_store.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "late_store.process"
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
    %1 = simulation.ref.load %goal : !simulation.ref<i8> -> i8
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.ref.store %base to %goal : i8, !simulation.ref<i8>
    simulation.suspend.observe %observer, %false conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    simulation.return
  }
}

// -----

// The suspension is in another block: code may run in between.

// CHECK-LABEL: simulation.design @other_block
// CHECK: simulation.observer.bind @equal values({{.*}} : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2
simulation.design @other_block {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "other_block.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "other_block.process"
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
    %1 = simulation.ref.load %goal : !simulation.ref<i8> -> i8
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    cf.br ^wait
  ^wait:
    simulation.suspend.observe %observer, %false conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    simulation.return
  }
}

// -----

// Every binding of an evaluator must qualify: the second one captures a
// reference argument, so neither binding changes.

// CHECK-LABEL: simulation.design @mixed_sites
// CHECK: %{{[^:]+}}: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
// CHECK-COUNT-2: simulation.observer.bind @equal values({{.*}} : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2
simulation.design @mixed_sites {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "mixed_sites.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "mixed_sites.process"
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
    %1 = simulation.ref.load %goal : !simulation.ref<i8> -> i8
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %observer, %false conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    %again = simulation.observer.bind @equal values(%state, %state, %state, %state : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %again, %false conditions 0 edges [0] indices [-1] to ^done : !simulation.observer<i1>, i1
  ^done:
    simulation.return
  }
}

// -----

// A direct call of the evaluator keeps its formals.

// CHECK-LABEL: simulation.design @called
// CHECK: simulation.observer.bind @equal values({{.*}} : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2
simulation.design @called {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "called.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "called.process"
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
    %1 = simulation.ref.load %goal : !simulation.ref<i8> -> i8
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %now = simulation.call @equal(%ctx, %state, %state) : (!simulation.context, !simulation.ref<i8>, !simulation.ref<i8>) -> i1
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %observer, %now conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    simulation.return
  }
}

// -----

// Four-state cells do not fit a value capture word.

// CHECK-LABEL: simulation.design @four_state
// CHECK: simulation.observer.bind @equal values({{.*}} : !simulation.ref<!simulation.logic<8>>, !simulation.ref<!simulation.logic<8>>, !simulation.ref<!simulation.logic<8>>, !simulation.ref<!simulation.logic<8>>) captures 2
simulation.design @four_state {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "four_state.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "four_state.process"
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<!simulation.logic<8>> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<!simulation.logic<8>> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
    %1 = simulation.ref.load %goal : !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
    %2 = simulation.logic.compare eq %0, %1 : (!simulation.logic<8>, !simulation.logic<8>) -> !simulation.logic<1>
    %3 = simulation.logic.is_true %2 : !simulation.logic<1>
    simulation.return %3 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<!simulation.logic<8>> {simulation.capture_kind = 1 : i32},
      %base: !simulation.logic<8> {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : !simulation.logic<8> -> !simulation.ref<!simulation.logic<8>>
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<!simulation.logic<8>>, !simulation.ref<!simulation.logic<8>>, !simulation.ref<!simulation.logic<8>>, !simulation.ref<!simulation.logic<8>>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %observer, %false conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    simulation.return
  }
}

// -----

// The evaluator passes the formal on instead of loading it whole.

// CHECK-LABEL: simulation.design @formal_escape
// CHECK: simulation.observer.bind @equal values({{.*}} : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2
simulation.design @formal_escape {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "formal_escape.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "formal_escape.process"
  simulation.code_unit.decl 3 in 0 function hierarchy "formal_escape.peek"
  simulation.func private @peek(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %cell: !simulation.ref<i8> {simulation.capture_kind = 1 : i32}) -> i8
      <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
    %0 = simulation.ref.load %cell : !simulation.ref<i8> -> i8
    simulation.return %0 : i8
  }
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
    %1 = simulation.call @peek(%ctx, %goal) : (!simulation.context, !simulation.ref<i8>) -> i8
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %observer, %false conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    simulation.return
  }
}

// -----

// Both bindings of the evaluator qualify, as after inlining a task that waits
// twice: each takes its own cell's value.

// CHECK-LABEL: simulation.design @two_sites
// CHECK: %{{[^:]+}}: i8 {simulation.capture_kind = 2 : i32}) -> i1
// CHECK: simulation.func @process(
// CHECK: %[[FIRST:.+]] = simulation.ref.load %{{.+}} : !simulation.ref<i8> -> i8
// CHECK-NEXT: simulation.observer.bind @equal values(%{{.+}}, %[[FIRST]], %{{.+}} : !simulation.ref<i8>, i8, !simulation.ref<i8>) captures 2
// CHECK: %[[SECOND:.+]] = simulation.ref.load %{{.+}} : !simulation.ref<i8> -> i8
// CHECK-NEXT: simulation.observer.bind @equal values(%{{.+}}, %[[SECOND]], %{{.+}} : !simulation.ref<i8>, i8, !simulation.ref<i8>) captures 2
simulation.design @two_sites {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "two_sites.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "two_sites.process"
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
    %1 = simulation.ref.load %goal : !simulation.ref<i8> -> i8
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %observer, %false conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    %other = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %again = simulation.observer.bind @equal values(%state, %other, %state, %other : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %again, %false conditions 0 edges [0] indices [-1] to ^done : !simulation.observer<i1>, i1
  ^done:
    simulation.return
  }
}

// -----

// The wait carries the observer past itself as a continuation operand, so it
// may be evaluated after the process stores into the cell again.

// CHECK-LABEL: simulation.design @carried
// CHECK: simulation.observer.bind @equal values({{.*}} : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2
simulation.design @carried {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "carried.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "carried.process"
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
    %1 = simulation.ref.load %goal : !simulation.ref<i8> -> i8
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %observer, %false, %observer conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1, !simulation.observer<i1>
  ^next(%carried: !simulation.observer<i1>):
    simulation.return
  }
}

// -----

// Another binding passes the cell to an evaluator that stores through it.

// CHECK-LABEL: simulation.design @writer
// CHECK: simulation.observer.bind @equal values({{.*}} : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2
simulation.design @writer {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "writer.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "writer.process"
  simulation.code_unit.decl 3 in 0 observer hierarchy "writer.bump"
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
    %1 = simulation.ref.load %goal : !simulation.ref<i8> -> i8
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func private @bump(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %cell: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 3 : i64, entry_kind = 14 : i32}> {
    %true = arith.constant true
    %c1 = arith.constant 1 : i8
    simulation.ref.store %c1 to %cell : i8, !simulation.ref<i8>
    simulation.return %true : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %bumped = simulation.observer.bind @bump values(%goal, %state : !simulation.ref<i8>, !simulation.ref<i8>) captures 1 : !simulation.observer<i1>
    simulation.suspend.observe %bumped, %false conditions 0 edges [0] indices [-1] to ^wait : !simulation.observer<i1>, i1
  ^wait:
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %observer, %false conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    simulation.return
  }
}

// -----

// A value wider than 64 bits does not fit a capture word.

// CHECK-LABEL: simulation.design @wide
// CHECK: simulation.observer.bind @equal values({{.*}} : !simulation.ref<i8>, !simulation.ref<i65>, !simulation.ref<i8>, !simulation.ref<i65>) captures 2
simulation.design @wide {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "wide.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "wide.process"
  simulation.func private @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i65> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %goal : !simulation.ref<i65> -> i65
    %1 = arith.trunci %0 : i65 to i1
    simulation.return %1 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %zero = arith.constant 0 : i65
    %goal = simulation.ref.alloc %zero : i65 -> !simulation.ref<i65>
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i65>, !simulation.ref<i8>, !simulation.ref<i65>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %observer, %false conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    simulation.return
  }
}

// -----

// A public evaluator may be bound or called where the pass cannot see it.

// CHECK-LABEL: simulation.design @public
// CHECK: simulation.observer.bind @equal values({{.*}} : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2
simulation.design @public {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 observer hierarchy "public.equal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "public.process"
  simulation.func @equal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
      %goal: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
      <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> {
    %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
    %1 = simulation.ref.load %goal : !simulation.ref<i8> -> i8
    %2 = arith.cmpi eq, %0, %1 : i8
    simulation.return %2 : i1
  }
  simulation.func @process(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %false = arith.constant false
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %observer = simulation.observer.bind @equal values(%state, %goal, %state, %goal : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>) captures 2 : !simulation.observer<i1>
    simulation.suspend.observe %observer, %false conditions 0 edges [0] indices [-1] to ^next : !simulation.observer<i1>, i1
  ^next:
    simulation.return
  }
}

// -----

// IEEE 1800-2023 9.4.3: a wait statement that tests its condition in place
// does not watch a cell that only its suspended process writes. A wait on such
// cells alone keeps them, and so does an event control.

// CHECK-LABEL: simulation.func @own_goal(
// CHECK-SAME: %[[STATE:[^:]+]]: !simulation.ref<i8>
// CHECK: simulation.suspend.any %[[STATE]], %{{.+}} edges [0] to ^{{.+}} {schedule.condition_wait} : !simulation.ref<i8>, i8
// CHECK-LABEL: simulation.func @own_goals_alone(
// CHECK: simulation.suspend.any %{{.+}}, %{{.+}} edges [0, 0] to
// CHECK-LABEL: simulation.func @event_control(
// CHECK: simulation.suspend.any %{{.+}}, %{{.+}} edges [0, 0] to
// CHECK-LABEL: simulation.func @shared_goal(
// CHECK: simulation.suspend.any %{{.+}}, %{{.+}} edges [0, 0] to
simulation.design @own {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 initial hierarchy "own.goal"
  simulation.code_unit.decl 2 in 0 initial hierarchy "own.alone"
  simulation.code_unit.decl 3 in 0 initial hierarchy "own.event"
  simulation.code_unit.decl 4 in 0 initial hierarchy "own.shared"
  simulation.code_unit.decl 5 in 0 function hierarchy "own.touch"
  simulation.func @own_goal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    simulation.suspend.any %goal, %state, %base edges [0, 0] to ^next {schedule.condition_wait} : !simulation.ref<i8>, !simulation.ref<i8>, i8
  ^next(%kept: i8):
    simulation.ref.store %kept to %goal : i8, !simulation.ref<i8>
    simulation.return
  }
  simulation.func @own_goals_alone(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    %other = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    simulation.suspend.any %goal, %other edges [0, 0] to ^next {schedule.condition_wait} : !simulation.ref<i8>, !simulation.ref<i8>
  ^next:
    simulation.return
  }
  simulation.func @event_control(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    simulation.suspend.any %goal, %state edges [0, 0] to ^next : !simulation.ref<i8>, !simulation.ref<i8>
  ^next:
    simulation.return
  }
  simulation.func private @touch(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %cell: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 5 : i64, entry_kind = 8 : i32}> {
    simulation.return
  }
  simulation.func @shared_goal(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
      %base: i8 {simulation.capture_kind = 1 : i32})
      <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
    %goal = simulation.ref.alloc %base : i8 -> !simulation.ref<i8>
    simulation.call @touch(%ctx, %goal) : (!simulation.context, !simulation.ref<i8>) -> ()
    simulation.suspend.any %goal, %state edges [0, 0] to ^next {schedule.condition_wait} : !simulation.ref<i8>, !simulation.ref<i8>
  ^next:
    simulation.return
  }
}
