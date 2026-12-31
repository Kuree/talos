// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-sampled-calls))' | FileCheck %s

// A marked call goes to a copy of its function that reads sampled values: from
// the Preponed region, or from the declarations. A variable that nothing
// writes keeps its plain read (IEEE 1800-2023 16.5.1, 16.9.3).
!ctx = !simulation.context
!ref = !simulation.ref<i32>

module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.x"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.fixed" {simulation.never_written}
    simulation.storage.decl 2 in 0 : i32 design hierarchy "top.out"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "top"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 4 in 0 function hierarchy "init"
    simulation.code_unit.decl 5 in 0 function hierarchy "make"

    // The declared value is not a constant, so it is kept right after the
    // initializer.
    // CHECK: simulation.storage.decl [[KEPT:[0-9]+]] in 0 : i32 design hierarchy "top.x.$sample_default"
    // CHECK-NOT: $sample_default"
    // CHECK-LABEL: simulation.func @root
    // CHECK: simulation.call @init
    // CHECK-DAG: %[[FROM:.*]] = simulation.context.storage %arg0[0]
    // CHECK-DAG: %[[TO:.*]] = simulation.context.storage %arg0{{\[}}[[KEPT]]]
    // CHECK: %[[VALUE:.*]] = simulation.ref.load %[[FROM]]
    // CHECK: simulation.ref.store %[[VALUE]] to %[[TO]]
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.call @init(%ctx) : (!ctx) -> ()
      simulation.return
    }
    simulation.func @init(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %v = simulation.call @make(%ctx) : (!ctx) -> i32
      simulation.ref.store %v to %x : i32, !ref
      simulation.return
    }
    simulation.func @make(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %v = arith.constant 7 : i32
      simulation.return %v : i32
    }

    // CHECK-LABEL: simulation.func @top
    // CHECK: simulation.call @f(%arg0)
    // CHECK: simulation.call @f.$sampled(%arg0)
    // CHECK: simulation.call @f.$sample_default(%arg0)
    simulation.func @top(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %out = simulation.context.storage %ctx[2] : !ref
      %now = simulation.call @f(%ctx) : (!ctx) -> i32
      %sampled = simulation.call @f(%ctx) {simulation.reads_sampled_values} : (!ctx) -> i32
      %default = simulation.call @f(%ctx) {simulation.reads_sampled_defaults} : (!ctx) -> i32
      %a = arith.addi %now, %sampled : i32
      %b = arith.addi %a, %default : i32
      simulation.ref.store %b to %out : i32, !ref
      simulation.return
    }

    // CHECK-LABEL: simulation.func @f(
    // CHECK-COUNT-2: simulation.ref.load
    simulation.func @f(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> attributes {simulation.hierarchical_name = "top.f"} {
      %x = simulation.context.storage %ctx[0] : !ref
      %fixed = simulation.context.storage %ctx[1] : !ref
      %a = simulation.ref.load %x : !ref -> i32
      %b = simulation.ref.load %fixed : !ref -> i32
      %sum = arith.addi %a, %b : i32
      simulation.return %sum : i32
    }
    // CHECK-DAG: simulation.func private @f.$sampled(
    // CHECK-DAG: simulation.assert.sampled_read
    // CHECK-DAG: simulation.func private @f.$sample_default(
    // CHECK-DAG: simulation.context.storage %arg0{{\[}}[[KEPT]]]
  }
}
