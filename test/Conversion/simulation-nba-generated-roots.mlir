// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --implicit-check-not=static_nba_check_batch
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.check_wakeups}"},simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=CHECK --check-prefix=DEBUG

// The child assigns %t in bytecode. The clocked process captures %q
// in an accumulator and the overlapping writes of %w in the ordered
// queue. A batch that included the child's variable would consume its
// dirty bit before the runtime commits the assignment (4.6(b), 10.4.2).
// CHECK-DAG: llvm.mlir.global internal constant @__talos_aot_nba_generated_roots_v1(dense<[0, 1, 1]>
// CHECK-DAG: llvm.mlir.addressof @__talos_aot_nba_generated_roots_v1
// CHECK-DAG: llvm.mlir.global internal constant @__talos_eval_nba_runtime_roots_v1
// CHECK: llvm.call @talos_rt_v1_static_nba_direct_commit_guard
// CHECK: llvm.call @talos_rt_v1_static_nba_batch_word_guard
// DEBUG: llvm.call @talos_rt_v1_static_nba_check_batch
// CHECK: llvm.call @talos_rt_v1_static_nba_commit_roots

!wide = !simulation.ref<i128>
!ref = !simulation.ref<i1>
!reg = !simulation.ref<i8>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable, schedule.native_scheduler = 3 : i32} {
  simulation.design @pending {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i128 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "writer"
    simulation.code_unit.decl 4 in 0 initial hierarchy "start"
    simulation.code_unit.decl 5 in 0 fork hierarchy "child"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      %t = simulation.context.storage %ctx[1] : !reg
      %q = simulation.context.storage %ctx[2] : !reg
      %w = simulation.context.storage %ctx[3] : !wide
      %p = simulation.spawn @clock(%ctx, %c) : !simulation.context, !ref -> !simulation.process
      %r = simulation.spawn @writer(%ctx, %c, %q, %w) : !simulation.context, !ref, !reg, !wide -> !simulation.process
      %s = simulation.spawn @start(%ctx, %t, %w) : !simulation.context, !reg, !wide -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^tick
    ^tick:
      %v = simulation.ref.load %c : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.ref.store %n to %c : i1, !ref
      cf.br ^wait
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %w: !wide {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^assign : !ref
    ^assign:
      %v = simulation.ref.load %q : !reg -> i8
      %one = arith.constant 1 : i8
      %n = arith.addi %v, %one : i8
      simulation.nba.enqueue %n to %q : (i8, !reg) -> ()
      %a = simulation.ref.extract %w from 62 : !wide -> !reg
      %b = simulation.ref.extract %w from 65 : !wide -> !reg
      simulation.nba.enqueue %n to %a : (i8, !reg) -> ()
      simulation.nba.enqueue %v to %b : (i8, !reg) -> ()
      cf.br ^wait
    }
    simulation.func private @start(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %t: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %w: !wide {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^spawn
    ^spawn:
      %child = simulation.spawn @child(%ctx, %t, %w) : !simulation.context, !reg, !wide -> !simulation.process
      simulation.return
    }
    simulation.func private @child(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %t: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %w: !wide {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 13 : i32, code_unit_id = 5 : i64}> {
      %v = arith.constant 3 : i8
      simulation.nba.enqueue %v to %t : (i8, !reg) -> ()
      %first = simulation.ref.extract %w from 65 : !wide -> !ref
      simulation.suspend.edge posedge %first to ^done : !ref
    ^done:
      simulation.return
    }
  }
}
