// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-sampled-calls))' | FileCheck %s

// A function cannot advance time. Its loop, recursive calls and method
// calls all use the same time-zero test, including reads by ref (16.5.1).
!ctx = !simulation.context
!h = !simulation.class_handle<@C>
!f = !simulation.managed_ref<i32, @C>
module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 always hierarchy "top"
    simulation.code_unit.decl 2 in 0 function hierarchy "walk"
    simulation.code_unit.decl 3 in 0 function hierarchy "read"
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @x of @C at 0 : i32 <{is_static = false, is_weak = false}>
    // CHECK-LABEL: simulation.func @top(
    // CHECK: simulation.time.now
    // CHECK: %[[ZERO:.*]] = arith.cmpi eq
    // CHECK: simulation.call @walk.$sampled(%arg0, %{{.*}}, %[[ZERO]])
    // CHECK: simulation.suspend.delay
    // CHECK: simulation.time.now
    // CHECK: %[[LATER:.*]] = arith.cmpi eq
    // CHECK: simulation.call @walk.$sampled(%arg0, %{{.*}}, %[[LATER]])
    simulation.func @top(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %h = simulation.class.null : !h
      simulation.call @walk(%ctx, %h) {simulation.reads_sampled_values} : (!ctx, !h) -> ()
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume
    ^resume:
      simulation.call @walk(%ctx, %h) {simulation.reads_sampled_values} : (!ctx, !h) -> ()
      simulation.return
    }
    simulation.func @walk(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                          %h: !h {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      cf.br ^loop
    ^loop:
      %x = simulation.class.field_ref %h[@x] : !h -> !f
      %v = simulation.managed.load %x : !f -> i32
      simulation.class.direct_call @read %h() : (!h) -> ()
      %more = arith.trunci %v : i32 to i1
      cf.cond_br %more, ^loop, ^end
    ^end:
      simulation.call @walk(%ctx, %h) : (!ctx, !h) -> ()
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @walk.$sampled(
    // CHECK-NOT: simulation.time.now
    // CHECK: cf.cond_br %arg2
    // CHECK: simulation.class.direct_call @read.$sampled %arg1(%arg2)
    // CHECK: simulation.call @walk.$sampled(%arg0, %arg1, %arg2)
    simulation.func @read(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                          %h: !h {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.class.field_ref %h[@x] : !h -> !f
      %r = simulation.argument_ref.from_managed %x : !f -> !simulation.argument_ref<i32>
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @read.$sampled(
    // CHECK-NOT: simulation.time.now
    // CHECK: cf.cond_br %arg2
    // CHECK: simulation.argument_ref.from_ref
  }
}
