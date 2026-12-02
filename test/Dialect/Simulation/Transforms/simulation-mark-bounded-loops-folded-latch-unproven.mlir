// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-mark-bounded-loops)))' -o %t.after
// RUN: talos-opt %s -o %t.before
// RUN: diff %t.before %t.after

// Marking restores a latch for every conditional backedge, then removes each
// one whose loop it does not prove. In these functions no loop is proven, so
// every branch keeps its original successor and operands, including a case
// arm's operand segment, and no block is added. A four-state inner loop whose
// bound has an unknown bit is not proven, so the four-state triangular nest,
// whose outer latch is folded into the inner exit edge, also stays unmarked.
module {
  simulation.design @loops {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "switch_unproven"
    simulation.code_unit.decl 2 in 0 initial hierarchy "both_same_header"
    simulation.code_unit.decl 3 in 0 initial hierarchy "unreachable_pred"
    simulation.code_unit.decl 4 in 0 initial hierarchy "inverted_sense"
    simulation.code_unit.decl 5 in 0 initial hierarchy "four_state_triangular"
    // A case arm is the backedge, carrying two operands; the bound is reloaded.
    simulation.func @switch_unproven(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %count: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}, %selref: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %two = arith.constant 2 : i32
      %sel = simulation.ref.load %selref : !simulation.ref<i32> -> i32
      cf.br ^outer(%zero, %one : i32, i32)
    ^outer(%i: i32, %acc: i32):
      %bound = simulation.ref.load %count : !simulation.ref<i32> -> i32
      %more = arith.cmpi slt, %i, %bound : i32
      cf.cond_br %more, ^body, ^exit
    ^body:
      simulation.ref.store %acc to %out : i32, !simulation.ref<i32>
      %next = arith.addi %i, %one : i32
      %acc2 = arith.addi %acc, %two : i32
      cf.switch %sel : i32, [
        default: ^exit,
        5: ^outer(%next, %acc2 : i32, i32),
        7: ^exit
      ]
    ^exit:
      simulation.return
    }
    // Both successors are backedges: two latches, which the recognizer refuses.
    simulation.func @both_same_header(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}, %cref: !simulation.ref<i1> {simulation.capture_kind = 1 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %two = arith.constant 2 : i32
      %limit = arith.constant 8 : i32
      %c = simulation.ref.load %cref : !simulation.ref<i1> -> i1
      cf.br ^h(%zero : i32)
    ^h(%i: i32):
      %more = arith.cmpi slt, %i, %limit : i32
      cf.cond_br %more, ^body, ^exit
    ^body:
      simulation.ref.store %i to %out : i32, !simulation.ref<i32>
      %a = arith.addi %i, %one : i32
      %b = arith.addi %i, %two : i32
      cf.cond_br %c, ^h(%a : i32), ^h(%b : i32)
    ^exit:
      simulation.return
    }
    // An unreachable predecessor counts as a backedge (every block dominates
    // it) next to a loop with a reloaded bound.
    simulation.func @unreachable_pred(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}, %cref: !simulation.ref<i1> {simulation.capture_kind = 1 : i32}, %count: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %c = simulation.ref.load %cref : !simulation.ref<i1> -> i1
      cf.br ^h(%zero : i32)
    ^h(%i: i32):
      %bound = simulation.ref.load %count : !simulation.ref<i32> -> i32
      %more = arith.cmpi slt, %i, %bound : i32
      cf.cond_br %more, ^body, ^exit
    ^body:
      %next = arith.addi %i, %one : i32
      cf.br ^h(%next : i32)
    ^dead:
      cf.cond_br %c, ^h(%zero : i32), ^exit
    ^exit:
      simulation.return
    }
    // The test continues on its false edge, which the recognizer refuses.
    simulation.func @inverted_sense(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %limit = arith.constant 8 : i32
      cf.br ^head(%zero : i32)
    ^head(%i: i32):
      simulation.ref.store %i to %out : i32, !simulation.ref<i32>
      %next = arith.addi %i, %one : i32
      %more = arith.cmpi slt, %i, %limit : i32
      cf.cond_br %more, ^exit, ^head(%next : i32)
    ^exit:
      simulation.return
    }
    simulation.func @four_state_triangular(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !simulation.ref<!simulation.logic<8>> {simulation.capture_kind = 1 : i32}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %zero = simulation.logic.constant 0 : i8, 0 : i8 : !simulation.logic<8>
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !simulation.logic<8>
      %limit = simulation.logic.constant 3 : i8, 0 : i8 : !simulation.logic<8>
      %unknown_limit = simulation.logic.constant 3 : i8, 4 : i8 : !simulation.logic<8>
      cf.br ^outer(%zero : !simulation.logic<8>)
    ^outer(%i: !simulation.logic<8>):
      %more = simulation.logic.compare slt %i, %limit : (!simulation.logic<8>, !simulation.logic<8>) -> !simulation.logic<1>
      %test = simulation.logic.is_true %more : !simulation.logic<1>
      cf.cond_br %test, ^enter, ^exit
    ^enter:
      %next = simulation.logic.binary add %i, %one : !simulation.logic<8>
      cf.br ^inner(%next : !simulation.logic<8>)
    ^inner(%j: !simulation.logic<8>):
      %again = simulation.logic.compare slt %j, %unknown_limit : (!simulation.logic<8>, !simulation.logic<8>) -> !simulation.logic<1>
      %stay = simulation.logic.is_true %again : !simulation.logic<1>
      cf.cond_br %stay, ^body, ^outer(%next : !simulation.logic<8>)
    ^body:
      simulation.ref.store %j to %out : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      %jnext = simulation.logic.binary add %j, %one : !simulation.logic<8>
      cf.br ^inner(%jnext : !simulation.logic<8>)
    ^exit:
      simulation.return
    }
  }
}
