// RUN: talos-opt %s -o /dev/null --pass-pipeline='builtin.module(test-talos-sim-state-domain{guarded=true})' 2>&1 | FileCheck %s

// A two-state copy runs once its guard has found the listed state free of X
// and Z. A read is known only where that list holds every bit it can reach; an
// element that nothing wrote still holds X (IEEE 1800-2023 6.8). A list entry
// is (1 = storage, descriptor, low bit, width).

// The facts are listed by function name.
// CHECK-LABEL: func @caller
// CHECK-NEXT: bb0.op3.result0: may-four-state (ref-load)
// CHECK-NEXT: bb0.op4.result0: two-state (inductive-root-read)
// CHECK-LABEL: func @canonical
// CHECK-NEXT: bb0.op1.result0: may-four-state (ref-load)
// CHECK-LABEL: func @index
// CHECK-NEXT: bb0.op2.result0: two-state (inductive-root-read)
// CHECK: bb0.op7.result0: may-four-state (ref-load)
// CHECK-LABEL: func @part
// CHECK-NEXT: bb0.op3.result0: two-state (inductive-root-read)
// CHECK-NEXT: bb0.op4.result0: may-four-state (ref-load)
// CHECK-LABEL: func @path
// CHECK-NEXT: bb0.op1.result0: two-state (inductive-root-read)
// CHECK-LABEL: func @path_writes_known
// CHECK: bb1.op1.result0: two-state (inductive-root-read)
// CHECK: bb2.op0.result0: two-state (inductive-root-read)
// CHECK-LABEL: func @path_writes_x
// CHECK: bb0.op2.result0: two-state (inductive-root-read)
// CHECK: bb1.op1.result0: two-state (inductive-root-read)
// CHECK: bb2.op0.result0: may-four-state (ref-load)
// CHECK-LABEL: func @stages_x
// CHECK: bb0.op3.result0: two-state (inductive-root-read)
// CHECK-LABEL: func @unlisted
// CHECK-NEXT: bb0.op1.result0: may-four-state (ref-load)
// CHECK-LABEL: func @whole
// CHECK: bb0.op7.result0: two-state (inductive-root-read)
// CHECK-LABEL: func @writes_x
// CHECK: bb0.op3.result0: may-four-state (ref-load)

!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
!mem = !simulation.unpacked_array<0 : 3 x !l8>
!rmem = !simulation.ref<!mem>
module {
  simulation.design @guarded {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !mem design
    simulation.storage.decl 2 in 0 : !l8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "index"
    simulation.code_unit.decl 2 in 0 function hierarchy "whole"
    simulation.code_unit.decl 3 in 0 function hierarchy "part"
    simulation.code_unit.decl 4 in 0 function hierarchy "unlisted"
    simulation.code_unit.decl 5 in 0 function hierarchy "canonical"
    simulation.code_unit.decl 6 in 0 function hierarchy "writes_x"
    simulation.code_unit.decl 7 in 0 function hierarchy "stages_x"
    simulation.code_unit.decl 8 in 0 function hierarchy "caller"
    simulation.code_unit.decl 9 in 0 function hierarchy "callee"
    simulation.code_unit.decl 10 in 0 function hierarchy "path"
    simulation.code_unit.decl 11 in 0 function hierarchy "path_writes_known"
    simulation.code_unit.decl 12 in 0 function hierarchy "path_writes_x"

    // The guard tested the index alone. The remainder keeps it in range.
    simulation.func private @index(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}>
        attributes {schedule.eval.inductive_two_state, schedule.eval.known_state = array<i64: 1, 0, 0, 8>} {
      %i = simulation.context.storage %ctx[0] : !r8
      %m = simulation.context.storage %ctx[1] : !rmem
      %index = simulation.ref.load %i : !r8 -> !l8
      %bits = simulation.logic.to_bits %index : !l8 -> i8
      %four = arith.constant 4 : i8
      %rem = arith.remui %bits, %four : i8
      %element = simulation.ref.array_element %m[%rem] : (!rmem, i8) -> !r8
      %value = simulation.ref.load %element : !r8 -> !l8
      simulation.return
    }
    simulation.func private @whole(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}>
        attributes {schedule.eval.inductive_two_state, schedule.eval.known_state = array<i64: 1, 0, 0, 8, 1, 1, 0, 16, 1, 1, 16, 16>} {
      %i = simulation.context.storage %ctx[0] : !r8
      %m = simulation.context.storage %ctx[1] : !rmem
      %index = simulation.ref.load %i : !r8 -> !l8
      %bits = simulation.logic.to_bits %index : !l8 -> i8
      %four = arith.constant 4 : i8
      %rem = arith.remui %bits, %four : i8
      %element = simulation.ref.array_element %m[%rem] : (!rmem, i8) -> !r8
      %value = simulation.ref.load %element : !r8 -> !l8
      simulation.return
    }
    // Elements 0 to 2 are listed.
    simulation.func private @part(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}>
        attributes {schedule.eval.inductive_two_state, schedule.eval.known_state = array<i64: 1, 1, 0, 24>} {
      %m = simulation.context.storage %ctx[1] : !rmem
      %two = simulation.ref.subelement %m[[2]] : !rmem -> !r8
      %three = simulation.ref.subelement %m[[3]] : !rmem -> !r8
      %value2 = simulation.ref.load %two : !r8 -> !l8
      %value3 = simulation.ref.load %three : !r8 -> !l8
      simulation.return
    }
    // A copy without a list covers nothing, and a list covers no other body.
    simulation.func private @unlisted(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}>
        attributes {schedule.eval.inductive_two_state} {
      %i = simulation.context.storage %ctx[0] : !r8
      %value = simulation.ref.load %i : !r8 -> !l8
      simulation.return
    }
    simulation.func private @canonical(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 5 : i64}>
        attributes {schedule.eval.known_state = array<i64: 1, 0, 0, 8>} {
      %i = simulation.context.storage %ctx[0] : !r8
      %value = simulation.ref.load %i : !r8 -> !l8
      simulation.return
    }

    // A store of X ends the cover of its root; an NBA of X changes nothing
    // that this activation reads (IEEE 1800-2023 10.4.2).
    simulation.func private @writes_x(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 6 : i64}>
        attributes {schedule.eval.inductive_two_state, schedule.eval.known_state = array<i64: 1, 2, 0, 8>} {
      %r = simulation.context.storage %ctx[2] : !r8
      %x = simulation.logic.constant -1 : i8, -1 : i8 : !l8
      simulation.ref.store %x to %r : !l8, !r8
      %value = simulation.ref.load %r : !r8 -> !l8
      simulation.return
    }
    simulation.func private @stages_x(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 7 : i64}>
        attributes {schedule.eval.inductive_two_state, schedule.eval.known_state = array<i64: 1, 2, 0, 8>} {
      %r = simulation.context.storage %ctx[2] : !r8
      %x = simulation.logic.constant -1 : i8, -1 : i8 : !l8
      simulation.nba.enqueue %x to %r : (!l8, !r8) -> ()
      %value = simulation.ref.load %r : !r8 -> !l8
      simulation.return
    }
    // The guard of a caller admits its callees too: X that one writes ends the
    // cover of the other.
    simulation.func private @caller(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 8 : i64}>
        attributes {schedule.eval.inductive_two_state, schedule.eval.known_state = array<i64: 1, 0, 0, 8, 1, 2, 0, 8>} {
      %i = simulation.context.storage %ctx[0] : !r8
      %r = simulation.context.storage %ctx[2] : !r8
      simulation.call @callee(%ctx) : (!c) -> ()
      %value = simulation.ref.load %r : !r8 -> !l8
      %other = simulation.ref.load %i : !r8 -> !l8
      simulation.return
    }
    simulation.func private @callee(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 9 : i64}>
        attributes {schedule.eval.inductive_two_state} {
      %r = simulation.context.storage %ctx[2] : !r8
      %x = simulation.logic.constant -1 : i8, -1 : i8 : !l8
      simulation.ref.store %x to %r : !l8, !r8
      simulation.return
    }
    simulation.func private @path(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 10 : i64}>
        attributes {schedule.eval.inductive_two_state, schedule.eval.known_path_state = array<i64: 1, 0, 0, 8>} {
      %i = simulation.context.storage %ctx[0] : !r8
      %value = simulation.ref.load %i : !r8 -> !l8
      simulation.return
    }
    // The predicate of a path tests what the state holds on entry. A known value
    // written later keeps the cover.
    simulation.func private @path_writes_known(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 11 : i64}>
        attributes {schedule.eval.inductive_two_state, schedule.eval.known_path_state = array<i64: 1, 0, 0, 8, 1, 2, 0, 8>} {
      %i = simulation.context.storage %ctx[0] : !r8
      %r = simulation.context.storage %ctx[2] : !r8
      %first = simulation.ref.load %i : !r8 -> !l8
      %bits = simulation.logic.to_bits %first : !l8 -> i8
      %taken = arith.trunci %bits : i8 to i1
      cf.cond_br %taken, ^write, ^read
    ^write:
      %x = simulation.logic.constant -1 : i8, -1 : i8 : !l8
      %other = simulation.ref.load %i : !r8 -> !l8
      simulation.ref.store %other to %r : !l8, !r8
      cf.br ^read
    ^read:
      %value = simulation.ref.load %r : !r8 -> !l8
      simulation.return
    }
    // X written on one of the paths to the read ends it, here for storage 2 and
    // not for storage 0 (IEEE 1800-2023 11.4.3: a division by zero gives X).
    simulation.func private @path_writes_x(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 12 : i64}>
        attributes {schedule.eval.inductive_two_state, schedule.eval.known_path_state = array<i64: 1, 0, 0, 8, 1, 2, 0, 8>} {
      %i = simulation.context.storage %ctx[0] : !r8
      %r = simulation.context.storage %ctx[2] : !r8
      %first = simulation.ref.load %i : !r8 -> !l8
      %bits = simulation.logic.to_bits %first : !l8 -> i8
      %taken = arith.trunci %bits : i8 to i1
      cf.cond_br %taken, ^write, ^read
    ^write:
      %x = simulation.logic.constant -1 : i8, -1 : i8 : !l8
      %other = simulation.ref.load %i : !r8 -> !l8
      simulation.ref.store %x to %r : !l8, !r8
      cf.br ^read
    ^read:
      %value = simulation.ref.load %r : !r8 -> !l8
      simulation.return
    }
  }
}
