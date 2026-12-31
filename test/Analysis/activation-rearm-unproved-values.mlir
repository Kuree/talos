// RUN: talos-opt %s -split-input-file '--test-talos-activation-regions=canonical-controls=true functions=first,second rearm-interleaving=true' 2>&1 | FileCheck %s

// Two processes that write a default and then the final value wake each other
// for ever unless one waits late (IEEE 1800-2023 4.7, 9.4.2). Where it cannot
// be shown that no value changes in between, a plan is needed.

// The place of the writes is known only at run time.
// CHECK: rearm plan: handoffs=2
!vec = !simulation.packed_array<3 : 0 x i1>
!vref = !simulation.ref<!vec>
!bref = !simulation.ref<i1>
!iref = !simulation.ref<i2>
module {
  simulation.design @one_hot {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !vec design
    simulation.storage.decl 1 in 0 : !vec design
    simulation.storage.decl 2 in 0 : i2 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.first"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %out = simulation.context.storage %ctx[0] : !vref
      %in = simulation.context.storage %ctx[1] : !vref
      %index = simulation.context.storage %ctx[2] : !iref
      %none = arith.constant false
      %one = arith.constant true
      cf.br ^body
    ^body:
      %i = simulation.ref.load %index : !iref -> i2
      %bit = simulation.ref.array_element %out[%i] : (!vref, i2) -> !bref
      simulation.ref.store %none to %bit : i1, !bref
      simulation.ref.store %one to %bit : i1, !bref
      simulation.suspend.any %in, %index edges [0, 0] to ^body : !vref, !iref
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %out = simulation.context.storage %ctx[1] : !vref
      %in = simulation.context.storage %ctx[0] : !vref
      %index = simulation.context.storage %ctx[2] : !iref
      %none = arith.constant false
      %one = arith.constant true
      cf.br ^body
    ^body:
      %i = simulation.ref.load %index : !iref -> i2
      %bit = simulation.ref.array_element %out[%i] : (!vref, i2) -> !bref
      simulation.ref.store %none to %bit : i1, !bref
      simulation.ref.store %one to %bit : i1, !bref
      simulation.suspend.any %in, %index edges [0, 0] to ^body : !vref, !iref
    }
  }
}

// -----

// The final value of y depends on a condition that the analysis cannot express.
// CHECK: rearm plan: handoffs=2
!bref = !simulation.ref<i1>
!aref = !simulation.ref<i8>
module {
  simulation.design @condition {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.first"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !bref
      %y = simulation.context.storage %ctx[1] : !bref
      %one = arith.constant true
      cf.br ^body
    ^body:
      simulation.ref.store %one to %x : i1, !bref
      %value = simulation.ref.load %y : !bref -> i1
      simulation.ref.store %value to %x : i1, !bref
      simulation.suspend.any %y edges [0] to ^body : !bref
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !bref
      %y = simulation.context.storage %ctx[1] : !bref
      %a = simulation.context.storage %ctx[2] : !aref
      %one = arith.constant true
      %none = arith.constant false
      %three = arith.constant 3 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %one to %y : i1, !bref
      %value = simulation.ref.load %a : !aref -> i8
      %square = arith.muli %value, %value : i8
      %less = arith.cmpi ult, %square, %three : i8
      cf.cond_br %less, ^set, ^join
    ^set:
      simulation.ref.store %none to %y : i1, !bref
      cf.br ^join
    ^join:
      simulation.suspend.any %x, %a edges [0, 0] to ^body : !bref, !aref
    }
  }
}

// -----

// With 0 and 1 only one of the two values changes, but with x both do.
// CHECK: rearm plan: handoffs=2
!logic = !simulation.logic<1>
!lref = !simulation.ref<!logic>
module {
  simulation.design @unknown {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !logic design
    simulation.storage.decl 1 in 0 : !logic design
    simulation.storage.decl 2 in 0 : !logic design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.first"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !lref
      %y = simulation.context.storage %ctx[1] : !lref
      %one = simulation.logic.constant true, false : !logic
      cf.br ^body
    ^body:
      simulation.ref.store %one to %x : !logic, !lref
      %value = simulation.ref.load %y : !lref -> !logic
      %not = simulation.logic.unary bit_not %value : (!logic) -> !logic
      simulation.ref.store %not to %x : !logic, !lref
      simulation.suspend.any %y edges [0] to ^body : !lref
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !lref
      %y = simulation.context.storage %ctx[1] : !lref
      %a = simulation.context.storage %ctx[2] : !lref
      %one = simulation.logic.constant true, false : !logic
      cf.br ^body
    ^body:
      simulation.ref.store %one to %y : !logic, !lref
      %value = simulation.ref.load %a : !lref -> !logic
      simulation.ref.store %value to %y : !logic, !lref
      simulation.suspend.any %x, %a edges [0, 0] to ^body : !lref, !lref
    }
  }
}
