// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode,convert-talos-sim-processes-to-llvm-coroutines)' -o - | FileCheck %s

// A plan has the flag of private ready stores (524288) only if nothing but the
// generated schedule sets its ready bits: the runtime then doesn't look at them
// after a process that it has run. Here @drive sets the bit of the reader, and
// @post, which the clock kernel and the coroutine of the stimulus share, only
// calls it. The wake of the reader would be lost (IEEE 1800-2023 9.2.2.2.1).
// CHECK-LABEL: llvm.mlir.global internal constant @__talos_aot_schedule_plan_v1
// CHECK: %[[SHARED:[0-9]+]] = llvm.mlir.constant(1631 : i32)
// CHECK-NEXT: llvm.insertvalue %[[SHARED]], %{{[0-9]+}}[5]

// The coroutine calls its own copy of a function without the mark.
// CHECK-LABEL: llvm.mlir.global internal constant @__talos_aot_schedule_plan_v1
// CHECK: %[[PRIVATE:[0-9]+]] = llvm.mlir.constant(525919 : i32)
// CHECK-NEXT: llvm.insertvalue %[[PRIVATE]], %{{[0-9]+}}[5]

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @shared {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "top.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "top.kernel"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "top.reader"
    simulation.code_unit.decl 5 in 0 initial hierarchy "top.stimulus"
    simulation.code_unit.decl 6 in 0 function hierarchy "top.drive"
    simulation.code_unit.decl 7 in 0 function hierarchy "top.post"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.spawn @clock(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @kernel(%ctx) : !ctx -> !simulation.process
      %c = simulation.spawn @reader(%ctx) : !ctx -> !simulation.process
      %d = simulation.spawn @stimulus(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func private @drive(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %value: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %req = simulation.context.storage %ctx[1] : !ref
      simulation.ref.store %value to %req : i1, !ref
      simulation.return
    }
    simulation.func private @post(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %value: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 7 : i64}> attributes {schedule.eval.raw_captures} {
      simulation.call @drive(%ctx, %value) : (!ctx, i1) -> ()
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %half = simulation.time.constant 5
      %one = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %half to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !ref -> i1
      %new = arith.xori %old, %one : i1
      simulation.ref.store %new to %clk : i1, !ref
      cf.br ^wait
    }
    simulation.func @kernel(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %zero = arith.constant false
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      simulation.call @post(%ctx, %zero) : (!ctx, i1) -> ()
      cf.br ^wait
    }
    simulation.func @reader(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %req = simulation.context.storage %ctx[1] : !ref
      %seen = simulation.context.storage %ctx[2] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %req : !ref -> i1
      simulation.ref.store %value to %seen : i1, !ref
      simulation.suspend.change %req to ^body : !ref
    }
    simulation.func @stimulus(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %now = simulation.time.constant 1
      %one = arith.constant true
      simulation.suspend.delay %now to ^body
    ^body:
      simulation.call @post(%ctx, %one) : (!ctx, i1) -> ()
      simulation.return
    }
  }
}

// -----

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @private {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "top.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "top.kernel"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "top.reader"
    simulation.code_unit.decl 5 in 0 initial hierarchy "top.stimulus"
    simulation.code_unit.decl 6 in 0 function hierarchy "top.drive"
    simulation.code_unit.decl 7 in 0 function hierarchy "top.post"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.spawn @clock(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @kernel(%ctx) : !ctx -> !simulation.process
      %c = simulation.spawn @reader(%ctx) : !ctx -> !simulation.process
      %d = simulation.spawn @stimulus(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func private @drive(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %value: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %req = simulation.context.storage %ctx[1] : !ref
      simulation.ref.store %value to %req : i1, !ref
      simulation.return
    }
    simulation.func private @post(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %value: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 7 : i64}> {
      simulation.call @drive(%ctx, %value) : (!ctx, i1) -> ()
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %half = simulation.time.constant 5
      %one = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %half to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !ref -> i1
      %new = arith.xori %old, %one : i1
      simulation.ref.store %new to %clk : i1, !ref
      cf.br ^wait
    }
    simulation.func @kernel(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %zero = arith.constant false
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      simulation.call @post(%ctx, %zero) : (!ctx, i1) -> ()
      cf.br ^wait
    }
    simulation.func @reader(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %req = simulation.context.storage %ctx[1] : !ref
      %seen = simulation.context.storage %ctx[2] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %req : !ref -> i1
      simulation.ref.store %value to %seen : i1, !ref
      simulation.suspend.change %req to ^body : !ref
    }
    simulation.func @stimulus(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %now = simulation.time.constant 1
      %one = arith.constant true
      simulation.suspend.delay %now to ^body
    ^body:
      simulation.call @post(%ctx, %one) : (!ctx, i1) -> ()
      simulation.return
    }
  }
}
