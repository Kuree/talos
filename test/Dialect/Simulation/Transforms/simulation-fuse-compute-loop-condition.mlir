// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-fuse-compute-fragments{body-fusion=true},talos-sim-materialize-compute-fusion))' | FileCheck %s

// Two branches of a loop in a fused activation test the loop counter in the
// same way. The condition is not shared at the start of the activation, where
// the counter does not exist yet.

// CHECK-LABEL: simulation.func private @__talos_fused_0_0(
// CHECK-NOT: arith.cmpi
// CHECK: ^[[LOOP:bb[0-9]+]](%[[INDEX:.*]]: i32):
// CHECK: %[[FIRST:.*]] = arith.cmpi ult, %[[INDEX]],
// CHECK-NEXT: cf.cond_br %[[FIRST]],
// CHECK: arith.cmpi ult, %[[INDEX]],

module {
  simulation.design @loop_condition {
    simulation.code_unit.decl 1 in 0 always hierarchy "loop_condition.a"
    simulation.code_unit.decl 2 in 0 always hierarchy "loop_condition.b"
    simulation.code_unit.decl 3 in 0 initial hierarchy "loop_condition.sink"
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design

    simulation.func @root(
        %ctx: !simulation.context
          {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32}> {
      %clock = simulation.context.storage %ctx[0] :
        !simulation.ref<!simulation.logic<1>>
      %data = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %sink = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %reader = simulation.spawn @sink(%ctx, %sink) :
        !simulation.context, !simulation.ref<i32> -> !simulation.process
      %a = simulation.spawn @a(%ctx, %clock, %data, %sink) :
        !simulation.context, !simulation.ref<!simulation.logic<1>>,
        !simulation.ref<i32>, !simulation.ref<i32> -> !simulation.process
      %b = simulation.spawn @b(%ctx, %clock, %sink) :
        !simulation.context, !simulation.ref<!simulation.logic<1>>,
        !simulation.ref<i32> -> !simulation.process
      simulation.return
    }

    simulation.func private @sink(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %sink: !simulation.ref<i32>
          {simulation.capture_kind = 3 : i32,
           simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %value = simulation.ref.load %sink : !simulation.ref<i32> -> i32
      simulation.return
    }

    simulation.func private @a(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<!simulation.logic<1>>
          {simulation.capture_kind = 3 : i32,
           simulation.descriptor_id = 0 : i64},
        %data: !simulation.ref<i32>
          {simulation.capture_kind = 3 : i32,
           simulation.descriptor_id = 1 : i64},
        %sink: !simulation.ref<i32>
          {simulation.capture_kind = 3 : i32,
           simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clock to ^body :
        !simulation.ref<!simulation.logic<1>>
    ^body:
      %zero = arith.constant 0 : i32
      cf.br ^loop(%zero : i32)
    ^loop(%index: i32):
      %limit = arith.constant 3 : i32
      %first = arith.cmpi ult, %index, %limit : i32
      cf.cond_br %first, ^store, ^again
    ^store:
      %value = simulation.ref.load %data : !simulation.ref<i32> -> i32
      simulation.ref.store %value to %sink : i32, !simulation.ref<i32>
      cf.br ^again
    ^again:
      %limit2 = arith.constant 3 : i32
      %second = arith.cmpi ult, %index, %limit2 : i32
      %one = arith.constant 1 : i32
      %next = arith.addi %index, %one : i32
      cf.cond_br %second, ^loop(%next : i32), ^done
    ^done:
      cf.br ^wait
    }

    simulation.func private @b(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<!simulation.logic<1>>
          {simulation.capture_kind = 3 : i32,
           simulation.descriptor_id = 0 : i64},
        %sink: !simulation.ref<i32>
          {simulation.capture_kind = 3 : i32,
           simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clock to ^body :
        !simulation.ref<!simulation.logic<1>>
    ^body:
      %zero = arith.constant 0 : i32
      simulation.ref.store %zero to %sink : i32, !simulation.ref<i32>
      cf.br ^wait
    }
  }
}
