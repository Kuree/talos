// RUN: talos-opt %s --test-talos-process-writes -o /dev/null 2>&1 | FileCheck %s

// Which process makes each update of a variable (IEEE 1800-2023 9.3.2, 13.3,
// 13.4): that of its own body, of what it calls and of what it forks. Code that
// several processes run, or foreign code, may run in each of them.

// CHECK: @comb: runs in comb
// @shared drives the net.
// CHECK-NEXT: drives nets
// Bits 0 to 3 are the process's own, and another process writes bit 4.
// CHECK-NEXT: 0: own [0+4] others [4+1]
// The initial value and a store before the first wait of an initial procedure
// are over before the process starts (9.2.2.2). A nonblocking assignment there
// and a store after that wait are not.
// CHECK-NEXT: 1: own none others none
// CHECK-NEXT: 2: own none others [0+8]
// CHECK-NEXT: 3: own none others [0+8]
// A function, a task and a forked process that belong to the process alone.
// CHECK-NEXT: 4: own [0+8] others none
// CHECK-NEXT: 5: own [0+8] others none
// CHECK-NEXT: 6: own [0+8] others none
// A formal that is not bound to one variable can name any part of it.
// CHECK-NEXT: 7: own [0] others none
// A function that another process calls too, and an exported one, which foreign
// code can call at any time (35.7).
// CHECK-NEXT: 8: own [0+8] others [0+8]
// CHECK-NEXT: 9: own [0+8] others [0+8]
// Its own force and clocking drive (10.6.2, 14.16) go on without it.
// CHECK-NEXT: 10: own [0+8] others [0+8]
// CHECK-NEXT: 11: own [0+8] others [0+8]
// CHECK-NEXT: @function: runs in comb
// CHECK-NEXT: @task: runs in comb
// CHECK-NEXT: @fork: runs in comb
// CHECK-NEXT: @shared: runs in unknown
// CHECK-NEXT: @exported: runs in unknown
// Two spawns are two processes.
// CHECK-NEXT: @twice: runs in unknown

!ref = !simulation.ref<i8>
module {
  simulation.design @process_writes {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.storage.decl 4 in 0 : i8 design
    simulation.storage.decl 5 in 0 : i8 design
    simulation.storage.decl 6 in 0 : i8 design
    simulation.storage.decl 7 in 0 : i8 design
    simulation.storage.decl 8 in 0 : i8 design
    simulation.storage.decl 9 in 0 : i8 design
    simulation.storage.decl 10 in 0 : i8 design
    simulation.storage.decl 11 in 0 : i8 design
    simulation.net.decl 0 in 0 : i8 design
    simulation.driver.decl 0 in 0 drives 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "before"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "comb"
    simulation.code_unit.decl 4 in 0 function hierarchy "function"
    simulation.code_unit.decl 5 in 0 task hierarchy "task"
    simulation.code_unit.decl 6 in 0 fork hierarchy "fork"
    simulation.code_unit.decl 7 in 0 function hierarchy "shared"
    simulation.code_unit.decl 8 in 0 function hierarchy "exported"
    simulation.code_unit.decl 9 in 0 always hierarchy "twice"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %one = arith.constant 1 : i8
      %s1 = simulation.context.storage %ctx[1] : !ref
      simulation.ref.store %one to %s1 : i8, !ref
      %p0 = simulation.spawn @before(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @comb(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @twice(%ctx) : !simulation.context -> !simulation.process
      %p3 = simulation.spawn @twice(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @before(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %one = arith.constant 1 : i8
      %delay = simulation.time.constant 1
      %s1 = simulation.context.storage %ctx[1] : !ref
      %s2 = simulation.context.storage %ctx[2] : !ref
      %s3 = simulation.context.storage %ctx[3] : !ref
      simulation.ref.store %one to %s1 : i8, !ref
      simulation.nba.enqueue %one to %s2 : (i8, !ref) -> ()
      simulation.suspend.delay %delay to ^later
    ^later:
      %bit = arith.constant true
      %s0 = simulation.context.storage %ctx[0] : !ref
      %fifth = simulation.ref.extract %s0 from 4 : !ref -> !simulation.ref<i1>
      simulation.nba.enqueue %bit to %fifth : (i1, !simulation.ref<i1>) -> ()
      simulation.ref.store %one to %s3 : i8, !ref
      simulation.return
    }
    simulation.func private @comb(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %one = arith.constant 1 : i8
      %nibble = arith.constant 1 : i4
      %s0 = simulation.context.storage %ctx[0] : !ref
      %low = simulation.ref.extract %s0 from 0 : !ref -> !simulation.ref<i4>
      %s7 = simulation.context.storage %ctx[7] : !ref
      %s10 = simulation.context.storage %ctx[10] : !ref
      %s11 = simulation.context.storage %ctx[11] : !ref
      simulation.nba.enqueue %nibble to %low : (i4, !simulation.ref<i4>) -> ()
      simulation.override %s10 = %one assign false : !ref, i8
      simulation.nba.enqueue %one to %s11 {clocking_output = 1 : i64} : (i8, !ref) -> ()
      simulation.call @function(%ctx, %s7) : (!simulation.context, !ref) -> ()
      simulation.call @shared(%ctx) : (!simulation.context) -> ()
      %p = simulation.spawn @fork(%ctx) : !simulation.context -> !simulation.process
      simulation.task.call @task(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }
    simulation.func private @function(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %formal: !ref {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %one = arith.constant 1 : i8
      %s4 = simulation.context.storage %ctx[4] : !ref
      simulation.nba.enqueue %one to %s4 : (i8, !ref) -> ()
      simulation.nba.enqueue %one to %formal : (i8, !ref) -> ()
      simulation.return
    }
    simulation.func private @task(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 5 : i64}> {
      %one = arith.constant 1 : i8
      %s5 = simulation.context.storage %ctx[5] : !ref
      simulation.nba.enqueue %one to %s5 : (i8, !ref) -> ()
      simulation.return
    }
    simulation.func private @fork(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 13 : i32, code_unit_id = 6 : i64}> {
      %one = arith.constant 1 : i8
      %s6 = simulation.context.storage %ctx[6] : !ref
      simulation.nba.enqueue %one to %s6 : (i8, !ref) -> ()
      simulation.return
    }
    simulation.func private @shared(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 7 : i64}> {
      %one = arith.constant 1 : i8
      %s8 = simulation.context.storage %ctx[8] : !ref
      simulation.nba.enqueue %one to %s8 : (i8, !ref) -> ()
      %driver = simulation.context.driver %ctx[0] : !simulation.driver<i8>
      simulation.nba.enqueue %one to %driver : (i8, !simulation.driver<i8>) -> ()
      simulation.return
    }
    simulation.func private @exported(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 8 : i64}> attributes {dpi.export} {
      %one = arith.constant 1 : i8
      %s9 = simulation.context.storage %ctx[9] : !ref
      simulation.nba.enqueue %one to %s9 : (i8, !ref) -> ()
      simulation.return
    }
    simulation.func private @twice(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 9 : i64}> {
      simulation.call @shared(%ctx) : (!simulation.context) -> ()
      simulation.return
    }
  }
}
