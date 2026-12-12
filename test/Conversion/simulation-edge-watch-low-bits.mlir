// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// An edge event is detected only on the least significant bit of its
// expression (IEEE 1800-2023 9.4.2), and either operand of an event `or`
// resumes the process (9.4.2.1). Edge watches of neighboring bits therefore
// keep one wake each, while change watches of neighboring bits share one
// range. Watches of different widths with the same low bit are one wake.
// Rows are [state, actor, continuation, edge (0 = change, 1 = posedge,
// 2 = negedge), node, route, low bit, width, kernel, owner]. Storage N of the
// design is state N + 1 here.
// CHECK: llvm.mlir.global internal constant @__talos_aot_static_fanout_v1(
// CHECK-SAME: [2 : i32, [[A:[0-9]+]] : i32, {{[0-9]+}} : i32, 1 : i32, {{[0-9]+}} : i32, {{[0-9]+}} : i32, 3, 1,
// CHECK-SAME: [2 : i32, [[A]] : i32, {{[0-9]+}} : i32, 1 : i32, {{[0-9]+}} : i32, {{[0-9]+}} : i32, 4, 1,
// CHECK-SAME: [3 : i32, [[B:[0-9]+]] : i32, {{[0-9]+}} : i32, 0 : i32, {{[0-9]+}} : i32, {{[0-9]+}} : i32, 3, 2,
// CHECK-SAME: [4 : i32, [[C:[0-9]+]] : i32, {{[0-9]+}} : i32, 1 : i32, {{[0-9]+}} : i32, {{[0-9]+}} : i32, 0, 1,
// CHECK-SAME: [4 : i32, [[C]] : i32, {{[0-9]+}} : i32, 2 : i32, {{[0-9]+}} : i32, {{[0-9]+}} : i32, 0, 1,
// CHECK-SAME: !llvm.array<5 x

!vref = !simulation.ref<i8>
!bit = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32} {
  simulation.design @edge_watches {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.storage.decl 4 in 0 : i8 design
    simulation.storage.decl 5 in 0 : i8 design
    simulation.storage.decl 6 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "neighbors"
    simulation.code_unit.decl 4 in 0 always hierarchy "changes"
    simulation.code_unit.decl 5 in 0 always hierarchy "same_low_bit"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %s1 = simulation.context.storage %ctx[1] : !vref
      %s2 = simulation.context.storage %ctx[2] : !vref
      %s3 = simulation.context.storage %ctx[3] : !vref
      %s4 = simulation.context.storage %ctx[4] : !vref
      %s5 = simulation.context.storage %ctx[5] : !vref
      %s6 = simulation.context.storage %ctx[6] : !vref
      %p0 = simulation.spawn @clock(%ctx, %clk, %s1, %s2, %s3) : !simulation.context, !bit, !vref, !vref, !vref -> !simulation.process
      %p1 = simulation.spawn @neighbors(%ctx, %s1, %s4) : !simulation.context, !vref, !vref -> !simulation.process
      %p2 = simulation.spawn @changes(%ctx, %s2, %s5) : !simulation.context, !vref, !vref -> !simulation.process
      %p3 = simulation.spawn @same_low_bit(%ctx, %s3, %s6) : !simulation.context, !vref, !vref -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %b: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %c: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 2
      simulation.suspend.delay %delay to ^count <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^count:
      %one = arith.constant 1 : i8
      %old = simulation.ref.load %a : !vref -> i8
      %new = arith.addi %old, %one : i8
      simulation.ref.store %new to %a : i8, !vref
      simulation.ref.store %new to %b : i8, !vref
      simulation.ref.store %new to %c : i8, !vref
      cf.br ^wait
    }
    simulation.func @neighbors(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %count: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      %b3 = simulation.ref.extract %v from 3 : !vref -> !bit
      %b4 = simulation.ref.extract %v from 4 : !vref -> !bit
      simulation.suspend.any %b4, %b3 edges [1, 1] to ^body <{site = #schedule.continuation<id = 2>}> : !bit, !bit
    ^body:
      %one = arith.constant 1 : i8
      %old = simulation.ref.load %count : !vref -> i8
      %new = arith.addi %old, %one : i8
      simulation.ref.store %new to %count : i8, !vref
      cf.br ^wait
    }
    simulation.func @changes(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %count: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      %b3 = simulation.ref.extract %v from 3 : !vref -> !bit
      %b4 = simulation.ref.extract %v from 4 : !vref -> !bit
      simulation.suspend.any %b4, %b3 edges [0, 0] to ^body <{site = #schedule.continuation<id = 3>}> : !bit, !bit
    ^body:
      %one = arith.constant 1 : i8
      %old = simulation.ref.load %count : !vref -> i8
      %new = arith.addi %old, %one : i8
      simulation.ref.store %new to %count : i8, !vref
      cf.br ^wait
    }
    simulation.func @same_low_bit(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %count: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      %b0 = simulation.ref.extract %v from 0 : !vref -> !bit
      simulation.suspend.any %v, %b0, %b0 edges [1, 1, 2] to ^body <{site = #schedule.continuation<id = 4>}> : !vref, !bit, !bit
    ^body:
      %one = arith.constant 1 : i8
      %old = simulation.ref.load %count : !vref -> i8
      %new = arith.addi %old, %one : i8
      simulation.ref.store %new to %count : i8, !vref
      cf.br ^wait
    }
  }
}
