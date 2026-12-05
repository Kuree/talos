// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=OFF --implicit-check-not=__talos_state_slow_roots_v1

// A clean procedural store must include its publication in the fast path.
// Checking only direct plane stores misses capability-only generic fanout.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 2 : i32
} {
  simulation.design @guarded_store {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "guarded_store.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "guarded_store.initial"
    simulation.code_unit.decl 3 in 0 always hierarchy "guarded_store.watcher"
    simulation.code_unit.decl 4 in 0 function hierarchy "guarded_store.write_q"
    simulation.storage.decl 0 in 0 : !simulation.logic<32> design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<32>>
      %w = simulation.spawn @watcher(%ctx, %q) : !simulation.context, !simulation.ref<!simulation.logic<32>> -> !simulation.process
      %p = simulation.spawn @initial(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @initial(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %zero = simulation.logic.constant 0 : i32, 0 : i32 : !simulation.logic<32>
      simulation.call @write_q(%ctx, %zero) : (!simulation.context, !simulation.logic<32>) -> ()
      simulation.return
    }
    simulation.func @watcher(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<!simulation.logic<32>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %q to ^resume <{site = #schedule.continuation<id = 1>}> : !simulation.ref<!simulation.logic<32>>
    ^resume:
      cf.br ^wait
    }
    simulation.func @write_q(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: !simulation.logic<32> {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<32>>
      simulation.ref.store %value to %q : !simulation.logic<32>, !simulation.ref<!simulation.logic<32>>
      simulation.return
    }
  }
}

// Every guarded root starts slow; main binds the bitset to the installed plan.
// CHECK: llvm.mlir.global internal @__talos_state_slow_roots_v1(dense<-1> : tensor<1xi64>)
// CHECK-LABEL: llvm.func @write_q(
// CHECK: llvm.mlir.addressof @__talos_state_specialization_fast_v1
// CHECK: llvm.cond_br
// CHECK-NOT: llvm.call @talos_rt_v1_static_specialization_guard
// CHECK-NOT: llvm.call @talos_rt_v1_native_state_{{.*}}_plane
// CHECK: llvm.mlir.addressof @__talos_state_value
// CHECK: llvm.store
// CHECK-NOT: llvm.call @talos_rt_v1_native_state_{{.*}}_plane
// CHECK: llvm.call @talos_rt_v1_scheduler_static_transition
// Without the clean flag, root 1's slow bit decides; only a set bit asks the
// runtime guard.
// CHECK: llvm.mlir.addressof @__talos_state_specialization_fast_v1
// CHECK: llvm.cond_br
// CHECK: %[[SLOW:.*]] = llvm.mlir.addressof @__talos_state_slow_roots_v1
// CHECK-NEXT: %[[WORD:.*]] = llvm.getelementptr %[[SLOW]][0]
// CHECK-NEXT: %[[BITS:.*]] = llvm.load %[[WORD]]
// CHECK-NEXT: %[[MASK:.*]] = llvm.mlir.constant(2 : i64)
// CHECK-NEXT: %[[BIT:.*]] = llvm.and %[[BITS]], %[[MASK]]
// CHECK-NEXT: %[[ZERO:.*]] = llvm.mlir.constant(0 : i64)
// CHECK-NEXT: %[[CLEAR:.*]] = llvm.icmp "eq" %[[BIT]], %[[ZERO]]
// CHECK-NEXT: llvm.cond_br %[[CLEAR]] weights([1048575, 1]), ^{{bb[0-9]+}}(%{{.*}} : i1), ^[[ASK:bb[0-9]+]]
// CHECK: ^[[ASK]]:
// CHECK: llvm.call @talos_rt_v1_static_specialization_guard
// CHECK: llvm.call @talos_rt_v1_native_state_store_plane
// CHECK: llvm.call @talos_rt_v1_scheduler_signal_transition
// CHECK-LABEL: llvm.func @main(
// CHECK: llvm.call @talos_rt_v1_scheduler_install_aot
// CHECK: %[[TABLE:.*]] = llvm.mlir.addressof @__talos_state_slow_roots_v1
// CHECK-NEXT: %[[WORDS:.*]] = llvm.mlir.constant(1 : i32)
// CHECK-NEXT: %[[BOUND:.*]] = llvm.call @talos_rt_v1_native_state_bind_slow_roots(%{{.*}}, %[[TABLE]], %[[WORDS]])
// CHECK-NEXT: llvm.call @talos_rt_v1_scheduler_fail(%{{.*}}, %[[BOUND]])
// OFF-LABEL: llvm.func @write_q(
// OFF-NOT: llvm.mlir.addressof @__talos_state_specialization_fast_v1
// OFF-NOT: llvm.call @talos_rt_v1_native_state_{{.*}}_plane
// OFF: llvm.call @talos_rt_v1_scheduler_static_transition
// OFF: llvm.return
