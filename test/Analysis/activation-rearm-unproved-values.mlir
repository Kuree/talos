// RUN: talos-opt %s -split-input-file '--test-talos-activation-regions=canonical-controls=true functions=first,second rearm-interleaving=true' 2>&1 | FileCheck %s

// Two processes that write a default then final value wake each other forever
// unless one waits late (IEEE 1800-2023 4.7, 9.4.2). A rearm plan is needed
// when write index is dynamic, condition is nonlinear, or values are 4-state.

!c = !simulation.context
!vec = !simulation.packed_array<3 : 0 x i1>
!rv = !simulation.ref<!vec>
!r1 = !simulation.ref<i1>
!r2 = !simulation.ref<i2>
!r8 = !simulation.ref<i8>
!l1 = !simulation.logic<1>
!rl1 = !simulation.ref<!l1>

// Dynamic element index.
// CHECK: rearm plan: handoffs=2
simulation.design @one_hot {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !vec design
  simulation.storage.decl 1 in 0 : !vec design
  simulation.storage.decl 2 in 0 : i2 design
  simulation.code_unit.decl 1 in 0 always_comb hierarchy "a"
  simulation.code_unit.decl 2 in 0 always_comb hierarchy "b"
  simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
    %a = simulation.spawn @first(%c) : !c -> !simulation.process
    %b = simulation.spawn @second(%c) : !c -> !simulation.process
    simulation.return
  }
  simulation.func @first(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 4 : i32}> {
    %out = simulation.context.storage %c[0] : !rv
    %in = simulation.context.storage %c[1] : !rv
    %idx = simulation.context.storage %c[2] : !r2
    %f = arith.constant false
    %t = arith.constant true
    cf.br ^b
  ^b:
    %i = simulation.ref.load %idx : !r2 -> i2
    %bit = simulation.ref.array_element %out[%i] : (!rv, i2) -> !r1
    simulation.ref.store %f to %bit : i1, !r1
    simulation.ref.store %t to %bit : i1, !r1
    simulation.suspend.any %in, %idx edges [0, 0] to ^b : !rv, !r2
  }
  simulation.func @second(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 4 : i32}> {
    %out = simulation.context.storage %c[1] : !rv
    %in = simulation.context.storage %c[0] : !rv
    %idx = simulation.context.storage %c[2] : !r2
    %f = arith.constant false
    %t = arith.constant true
    cf.br ^b
  ^b:
    %i = simulation.ref.load %idx : !r2 -> i2
    %bit = simulation.ref.array_element %out[%i] : (!rv, i2) -> !r1
    simulation.ref.store %f to %bit : i1, !r1
    simulation.ref.store %t to %bit : i1, !r1
    simulation.suspend.any %in, %idx edges [0, 0] to ^b : !rv, !r2
  }
}

// Nonlinear condition on i8.
// CHECK: rearm plan: handoffs=2
simulation.design @condition {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i1 design
  simulation.storage.decl 1 in 0 : i1 design
  simulation.storage.decl 2 in 0 : i8 design
  simulation.code_unit.decl 1 in 0 always_comb hierarchy "a"
  simulation.code_unit.decl 2 in 0 always_comb hierarchy "b"
  simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
    %a = simulation.spawn @first(%c) : !c -> !simulation.process
    %b = simulation.spawn @second(%c) : !c -> !simulation.process
    simulation.return
  }
  simulation.func @first(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 4 : i32}> {
    %x = simulation.context.storage %c[0] : !r1
    %y = simulation.context.storage %c[1] : !r1
    %t = arith.constant true
    cf.br ^b
  ^b:
    simulation.ref.store %t to %x : i1, !r1
    %v = simulation.ref.load %y : !r1 -> i1
    simulation.ref.store %v to %x : i1, !r1
    simulation.suspend.any %y edges [0] to ^b : !r1
  }
  simulation.func @second(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 4 : i32}> {
    %x = simulation.context.storage %c[0] : !r1
    %y = simulation.context.storage %c[1] : !r1
    %a = simulation.context.storage %c[2] : !r8
    %t = arith.constant true
    %f = arith.constant false
    %k3 = arith.constant 3 : i8
    cf.br ^b
  ^b:
    simulation.ref.store %t to %y : i1, !r1
    %v = simulation.ref.load %a : !r8 -> i8
    %sq = arith.muli %v, %v : i8
    %lt = arith.cmpi ult, %sq, %k3 : i8
    cf.cond_br %lt, ^s, ^j
  ^s:
    simulation.ref.store %f to %y : i1, !r1
    cf.br ^j
  ^j:
    simulation.suspend.any %x, %a edges [0, 0] to ^b : !r1, !r8
  }
}

// Four-state values: both change when value is X.
// CHECK: rearm plan: handoffs=2
simulation.design @unknown {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !l1 design
  simulation.storage.decl 1 in 0 : !l1 design
  simulation.storage.decl 2 in 0 : !l1 design
  simulation.code_unit.decl 1 in 0 always_comb hierarchy "a"
  simulation.code_unit.decl 2 in 0 always_comb hierarchy "b"
  simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
    %a = simulation.spawn @first(%c) : !c -> !simulation.process
    %b = simulation.spawn @second(%c) : !c -> !simulation.process
    simulation.return
  }
  simulation.func @first(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 4 : i32}> {
    %x = simulation.context.storage %c[0] : !rl1
    %y = simulation.context.storage %c[1] : !rl1
    %one = simulation.logic.constant true, false : !l1
    cf.br ^b
  ^b:
    simulation.ref.store %one to %x : !l1, !rl1
    %v = simulation.ref.load %y : !rl1 -> !l1
    %not = simulation.logic.unary bit_not %v : (!l1) -> !l1
    simulation.ref.store %not to %x : !l1, !rl1
    simulation.suspend.any %y edges [0] to ^b : !rl1
  }
  simulation.func @second(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 4 : i32}> {
    %x = simulation.context.storage %c[0] : !rl1
    %y = simulation.context.storage %c[1] : !rl1
    %a = simulation.context.storage %c[2] : !rl1
    %one = simulation.logic.constant true, false : !l1
    cf.br ^b
  ^b:
    simulation.ref.store %one to %y : !l1, !rl1
    %v = simulation.ref.load %a : !rl1 -> !l1
    simulation.ref.store %v to %y : !l1, !rl1
    simulation.suspend.any %x, %a edges [0, 0] to ^b : !rl1, !rl1
  }
}
