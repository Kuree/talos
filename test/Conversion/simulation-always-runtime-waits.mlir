// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-native-aot-analysis)' -o /dev/null 2>&1 | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=PLAN

// Even when every fragment can run natively, only the current event control
// of an always procedure is armed (IEEE 1800-2023 9.2.2.1, 9.4.2). The
// runtime subscribes to both the clock and the generated writer in turn.
// CHECK: native-aot eligible=true fully=false selected=true periodic=true
// CHECK-NEXT: actor 0 @root
// CHECK-NEXT: actor 1 @clock
// CHECK-NEXT: actor 2 @writer
// CHECK-NOT: actor {{[0-9]+}} @waiter
// PLAN: llvm.func @__talos_eval_dispatch_v1

!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32} {
  simulation.design @waits {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "writer"
    simulation.code_unit.decl 4 in 0 always hierarchy "waiter"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %c = simulation.spawn @clock(%ctx) : !simulation.context -> !simulation.process
      %w = simulation.spawn @waiter(%ctx) : !simulation.context -> !simulation.process
      %p = simulation.spawn @writer(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !ref -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %clk : i1, !ref
      cf.br ^wait
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clk to ^body : !ref
    ^body:
      %v = simulation.ref.load %clk : !ref -> i1
      simulation.nba.enqueue %v to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @waiter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      cf.br ^first
    ^first:
      simulation.suspend.edge posedge %clk to ^second : !ref
    ^second:
      simulation.suspend.change %q to ^first : !ref
    }
  }
}
