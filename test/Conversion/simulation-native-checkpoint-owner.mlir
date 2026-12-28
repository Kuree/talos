// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off})' -o %t.mlir
// RUN: talos-opt %t.mlir --convert-talos-sim-processes-to-llvm-coroutines -o %t.llvm.mlir
// RUN: FileCheck %s --check-prefix=GUARDED < %t.llvm.mlir
// RUN: FileCheck %s --check-prefix=FLOP < %t.llvm.mlir

// Both processes are created already waiting for their edge. The generated
// body of @guarded hands the path that extends a queue to its source process,
// which also assigns q there. So that process keeps its native code and stages
// the assignment as the generated body does. Nothing hands an edge to @flop,
// which keeps only its bytecode.
// GUARDED-DAG: llvm.func @guarded.__talos_coro_ramp(
// GUARDED-DAG: llvm.func @guarded.__talos_native_execute(
// GUARDED-DAG: llvm.mlir.addressof @guarded.__talos_start :
// FLOP-NOT: @flop.__talos_{{table_body|coro_ramp|native_execute}}
// FLOP: llvm.mlir.addressof @flop.__talos_start :
// FLOP-NOT: @flop.__talos_{{table_body|coro_ramp|native_execute}}

!ctx = !simulation.context
!ref = !simulation.ref<i1>
!queue = !simulation.queue<i1, 0>
!qref = !simulation.ref<!queue>
module attributes {
  simulation.gc_polled,
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32,
  native.closed_executable
} {
  simulation.design @checkpoint_owner {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : !queue design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "flop"
    simulation.code_unit.decl 4 in 0 always hierarchy "guarded"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %p = simulation.context.storage %ctx[1] : !ref
      %q = simulation.context.storage %ctx[2] : !ref
      %items = simulation.context.storage %ctx[3] : !qref
      %a = simulation.spawn @clock(%ctx, %clk) : !ctx, !ref -> !simulation.process
      %b = simulation.spawn @flop(%ctx, %clk, %p) : !ctx, !ref, !ref -> !simulation.process
      %d = simulation.spawn @guarded(%ctx, %clk, %p, %q, %items)
          : !ctx, !ref, !ref, !ref, !qref -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^tick
    ^tick:
      %v = simulation.ref.load %clk : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.ref.store %n to %clk : i1, !ref
      cf.br ^wait
    }
    simulation.func @flop(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %p: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %v = simulation.ref.load %p : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.nba.enqueue %n to %p : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func @guarded(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %p: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %items: !qref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %test = simulation.ref.load %p : !ref -> i1
      cf.cond_br %test, ^push, ^wait
    ^push:
      %queue = simulation.ref.load %items : !qref -> !queue
      simulation.queue.push_back %test into %queue : !queue, i1
      simulation.nba.enqueue %test to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
  }
}
