// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-fuse-compute-fragments{body-fusion=true},talos-sim-materialize-compute-fusion))' | FileCheck %s

// In @a, the block that uses %value precedes the block that defines it. The
// fused body keeps that block order, and the use must name the fused copy of
// the definition, not the value of the erased source process.

// CHECK-LABEL: simulation.func private @__talos_fused_0_0(
// CHECK: %[[SUM:[0-9]+]] = arith.addi %[[VALUE:[0-9]+]], %[[VALUE]] {
// CHECK-NEXT: simulation.ref.store %[[SUM]] to %arg3
// CHECK: %[[VALUE]] = simulation.ref.load %arg2
// CHECK-NOT: simulation.func private @a
// CHECK-NOT: simulation.func private @b

module {
  simulation.design @block_order {
    simulation.code_unit.decl 1 in 0 always hierarchy "block_order.a"
    simulation.code_unit.decl 2 in 0 always hierarchy "block_order.b"
    simulation.code_unit.decl 3 in 0 initial hierarchy "block_order.sink"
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
      cf.br ^define
    ^use:
      %sum = arith.addi %value, %value : i32
      simulation.ref.store %sum to %sink : i32, !simulation.ref<i32>
      cf.br ^wait
    ^define:
      %value = simulation.ref.load %data : !simulation.ref<i32> -> i32
      cf.br ^use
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
