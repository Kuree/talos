// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=off}))' | FileCheck %s

// IEEE 1800-2023 10.5. A function that the root calls before a process can run
// stores the initial value of a whole variable. This is no write that a wait
// can see, so the wait has a view for each part that is written on its own. It
// has one view if the function is called again, or after a function whose calls
// are not known.
module {
  simulation.design @initialized {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i200 design
    simulation.storage.decl 3 in 0 : i4 design
    simulation.storage.decl 1 in 0 : i200 design
    simulation.storage.decl 4 in 0 : i4 design
    simulation.storage.decl 2 in 0 : i200 design
    simulation.storage.decl 5 in 0 : i4 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "writer"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "first"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "again"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "late"
    simulation.code_unit.decl 6 in 0 function hierarchy "init_first"
    simulation.code_unit.decl 7 in 0 function hierarchy "init_again"
    simulation.code_unit.decl 8 in 0 function hierarchy "init_late"
    simulation.code_unit.decl 9 in 0 function hierarchy "outer"
    simulation.code_unit.decl 10 in 0 function hierarchy "inner"
    simulation.func private @outer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 9 : i64}> {
      simulation.call @inner(%ctx) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.func private @inner(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 10 : i64}> {
      simulation.return
    }
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.call @init_first(%ctx) : (!simulation.context) -> ()
      simulation.call @init_again(%ctx) : (!simulation.context) -> ()
      simulation.call @outer(%ctx) : (!simulation.context) -> ()
      simulation.call @init_late(%ctx) : (!simulation.context) -> ()
      %w = simulation.spawn @writer(%ctx) : !simulation.context -> !simulation.process
      %p0 = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @again(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @late(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @init_first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %zero = arith.constant 0 : i200
      %o = simulation.context.storage %ctx[0] : !simulation.ref<i200>
      simulation.ref.store %zero to %o : i200, !simulation.ref<i200>
      simulation.return
    }

    simulation.func private @init_again(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 7 : i64}> {
      %zero = arith.constant 0 : i200
      %o = simulation.context.storage %ctx[1] : !simulation.ref<i200>
      simulation.ref.store %zero to %o : i200, !simulation.ref<i200>
      simulation.return
    }

    simulation.func private @init_late(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 8 : i64}> {
      %zero = arith.constant 0 : i200
      %o = simulation.context.storage %ctx[2] : !simulation.ref<i200>
      simulation.ref.store %zero to %o : i200, !simulation.ref<i200>
      simulation.return
    }

    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %one = arith.constant 1 : i4
      %o0 = simulation.context.storage %ctx[0] : !simulation.ref<i200>
      %r0 = simulation.ref.extract %o0 from 64 : !simulation.ref<i200> -> !simulation.ref<i4>
      simulation.ref.store %one to %r0 : i4, !simulation.ref<i4>
      %o1 = simulation.context.storage %ctx[1] : !simulation.ref<i200>
      %r1 = simulation.ref.extract %o1 from 64 : !simulation.ref<i200> -> !simulation.ref<i4>
      simulation.ref.store %one to %r1 : i4, !simulation.ref<i4>
      %o2 = simulation.context.storage %ctx[2] : !simulation.ref<i200>
      %r2 = simulation.ref.extract %o2 from 64 : !simulation.ref<i200> -> !simulation.ref<i4>
      simulation.ref.store %one to %r2 : i4, !simulation.ref<i4>
      simulation.call @init_again(%ctx) : (!simulation.context) -> ()
      simulation.return
    }

    // CHECK-LABEL: simulation.func private @first(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[0]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[A:.*]] = simulation.ref.extract %[[O]] from 4 {{.*}} -> !simulation.ref<i4>
    // CHECK-NEXT: %[[C:.*]] = simulation.ref.extract %[[O]] from 130 {{.*}} -> !simulation.ref<i4>
    // CHECK-NEXT: simulation.suspend.any %[[A]], %[[C]] edges [0, 0] to
    simulation.func private @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      %o = simulation.context.storage %ctx[0] : !simulation.ref<i200>
      %out = simulation.context.storage %ctx[3] : !simulation.ref<i4>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.extract %o from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i4> -> i4
      %r1 = simulation.ref.extract %o from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<i4> -> i4
      %sum = arith.xori %v0, %v1 : i4
      simulation.ref.store %sum to %out : i4, !simulation.ref<i4>
      simulation.suspend.change %o to ^body : !simulation.ref<i200>
    }

    // CHECK-LABEL: simulation.func private @again(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[1]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[V:.*]] = simulation.ref.extract %[[O]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: simulation.suspend.change %[[V]] to
    simulation.func private @again(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      %o = simulation.context.storage %ctx[1] : !simulation.ref<i200>
      %out = simulation.context.storage %ctx[4] : !simulation.ref<i4>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.extract %o from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i4> -> i4
      %r1 = simulation.ref.extract %o from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<i4> -> i4
      %sum = arith.xori %v0, %v1 : i4
      simulation.ref.store %sum to %out : i4, !simulation.ref<i4>
      simulation.suspend.change %o to ^body : !simulation.ref<i200>
    }

    // CHECK-LABEL: simulation.func private @late(
    // CHECK: %[[O:.*]] = simulation.context.storage %arg0[2]
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[V:.*]] = simulation.ref.extract %[[O]] from 4 {{.*}} -> !simulation.ref<i130>
    // CHECK-NEXT: simulation.suspend.change %[[V]] to
    simulation.func private @late(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      %o = simulation.context.storage %ctx[2] : !simulation.ref<i200>
      %out = simulation.context.storage %ctx[5] : !simulation.ref<i4>
      cf.br ^body
    ^body:
      %r0 = simulation.ref.extract %o from 4 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v0 = simulation.ref.load %r0 : !simulation.ref<i4> -> i4
      %r1 = simulation.ref.extract %o from 130 : !simulation.ref<i200> -> !simulation.ref<i4>
      %v1 = simulation.ref.load %r1 : !simulation.ref<i4> -> i4
      %sum = arith.xori %v0, %v1 : i4
      simulation.ref.store %sum to %out : i4, !simulation.ref<i4>
      simulation.suspend.change %o to ^body : !simulation.ref<i200>
    }
  }
}
