// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(\
// RUN:   talos-sim-build-compute-graph,\
// RUN:   schedule-plan-combinational-statements{component-sections=true},\
// RUN:   talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,\
// RUN:   talos-sim-verify-compute-graph))' 2>&1 | FileCheck %s

// The reader takes bit zero of a shifted view of x or of y (11.5.1).
// With a = 15 it needs x[15]. The assignment to y also writes s and
// must run only once (4.9.1). Only always_comb reads t. The initial
// watches t and sees the change made by the kernel (9.2.2.2, 9.4.2).
!ctx = !simulation.context
!proc = !simulation.process
!int = !simulation.ref<i32>
!bit = !simulation.ref<i1>
!array = !simulation.ref<!simulation.unpacked_array<0 : 1 x !simulation.event>>
!ref = !simulation.ref<!simulation.event>
module attributes {native.debug_timing} {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 4 in 0 : i32 design
    simulation.storage.decl 5 in 0 : i32 design
    simulation.storage.decl 6 in 0 : i32 design
    simulation.storage.decl 7 in 0 : !simulation.unpacked_array<0 : 1 x
        !simulation.event> design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "set_x"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "set_t"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "use_t"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "set_y"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "use_y"
    simulation.code_unit.decl 6 in 0 initial hierarchy "reader"

    // CHECK: reason=region: additional connection writes at startup
    // CHECK-LABEL: simulation.func @root
    // CHECK: simulation.spawn @set_x
    // CHECK-NEXT: simulation.spawn @set_y
    // CHECK-NEXT: simulation.spawn @reader
    // CHECK-NEXT: simulation.spawn @__talos_region_kernel_
    // CHECK-NEXT: simulation.spawn @use_y
    // CHECK-NEXT: simulation.return
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32}> {
      %x = simulation.spawn @set_x(%ctx) : !ctx -> !proc
      %t = simulation.spawn @set_t(%ctx) : !ctx -> !proc
      %y = simulation.spawn @set_y(%ctx) : !ctx -> !proc
      %r = simulation.spawn @reader(%ctx) : !ctx -> !proc
      %u = simulation.spawn @use_t(%ctx) : !ctx -> !proc
      %v = simulation.spawn @use_y(%ctx) : !ctx -> !proc
      simulation.return
    }

    // CHECK-LABEL: simulation.func @set_x
    // CHECK: simulation.ref.store
    // CHECK-NEXT: simulation.return
    simulation.func @set_x(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !int
      %x = simulation.context.storage %ctx[1] : !int
      %high = simulation.ref.extract %x from 15 : !int -> !bit
      cf.br ^body
    ^body:
      %v = simulation.ref.load %a : !int -> i32
      %b = arith.trunci %v : i32 to i1
      simulation.ref.store %b to %high : i1, !bit
      simulation.suspend.change %a to ^body : !int
    }
    simulation.func @set_t(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[1] : !int
      %t = simulation.context.storage %ctx[2] : !int
      cf.br ^body
    ^body:
      %v = simulation.ref.load %x : !int -> i32
      simulation.ref.store %v to %t : i32, !int
      simulation.suspend.change %x to ^body : !int
    }
    simulation.func @use_t(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.context.storage %ctx[2] : !int
      %out = simulation.context.storage %ctx[3] : !int
      cf.br ^body
    ^body:
      %v = simulation.ref.load %t : !int -> i32
      simulation.ref.store %v to %out : i32, !int
      simulation.suspend.change %t to ^body : !int
    }
    simulation.func @set_y(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      %a = simulation.context.storage %ctx[0] : !int
      %y = simulation.context.storage %ctx[4] : !int
      %s = simulation.context.storage %ctx[5] : !int
      cf.br ^body
    ^body:
      %v = simulation.ref.load %a : !int -> i32
      simulation.ref.store %v to %s : i32, !int
      simulation.ref.store %v to %y : i32, !int
      simulation.suspend.change %a to ^body : !int
    }
    simulation.func @use_y(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      %y = simulation.context.storage %ctx[4] : !int
      %out = simulation.context.storage %ctx[6] : !int
      cf.br ^body
    ^body:
      %v = simulation.ref.load %y : !int -> i32
      simulation.ref.store %v to %out : i32, !int
      simulation.suspend.change %y to ^body : !int
    }
    simulation.func @reader(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      %a = simulation.context.storage %ctx[0] : !int
      %x = simulation.context.storage %ctx[1] : !int
      %y = simulation.context.storage %ctx[4] : !int
      %z = simulation.context.storage %ctx[7] : !array
      %offset = simulation.ref.load %a : !int -> i32
      %shift = simulation.ref.dyn_extract %x from %offset : (!int, i32) -> !int
      %flag = arith.trunci %offset : i32 to i1
      %view = arith.select %flag, %shift, %y : !int
      %bit = simulation.ref.extract %view from 0 : !int -> !bit
      %v = simulation.ref.load %bit : !bit -> i1
      %t = simulation.context.storage %ctx[2] : !int
      simulation.suspend.change %t to ^wait : !int
    ^wait:
      %i = arith.extui %v : i1 to i32
      %r = simulation.ref.array_element %z[%i] : (!array, i32) -> !ref
      %e = simulation.ref.load %r : !ref -> !simulation.event
      %w = simulation.managed.watch event %e : !simulation.event
      simulation.suspend.change %w to ^done : !simulation.managed_watch
    ^done:
      simulation.return
    }
  }
}
