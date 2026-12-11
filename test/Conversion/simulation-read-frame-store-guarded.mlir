// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.readable_eval_state}"},simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=read},convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2> %t.read
// RUN: FileCheck %s < %t.read

// A framed writer under read VPI stores a guarded root the way full VPI
// does: a clean store is a plain plane store with its static transition,
// selected by the specialization flag, and only the slow side calls the
// runtime. Every watch or lease clears the flag before the next store, so
// each change a callback can observe is still published (IEEE 1800-2023
// 38.36.1, lrm-2023.txt:74046).
// CHECK-LABEL: simulation.func private @clock(
// CHECK: schedule.suspend.delay
// CHECK-NOT: schedule.state.frame_store
// CHECK: llvm.mlir.addressof @__talos_state_specialization_fast_v1
// CHECK: cf.cond_br %{{.*}} weights([1048575, 1]), ^{{bb[0-9]+}}, ^[[SLOW:bb[0-9]+]]
// CHECK: schedule.state.store %{{.*}}, @__talos_state_value[0]
// CHECK: schedule.state.store %{{.*}}, @__talos_state_unknown[0]
// CHECK: schedule.transition {{.*}}static_state = 1 : i64
// CHECK: ^[[SLOW]]:
// CHECK-NEXT: schedule.state.frame_store
// CHECK-LABEL: simulation.func private @follow(

!b = !simulation.logic<1>
!ref = !simulation.ref<!b>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable} {
  simulation.design @framed {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !b design
    simulation.storage.decl 1 in 0 : !b design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "follow"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %f = simulation.spawn @follow(%ctx, %clk, %q) : !simulation.context, !ref, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^tick
    ^tick:
      %old = simulation.ref.load %clk : !ref -> !b
      %next = simulation.logic.unary bit_not %old : (!b) -> !b
      simulation.ref.store %next to %clk : !b, !ref
      cf.br ^wait
    }
    simulation.func private @follow(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %v = simulation.ref.load %q : !ref -> !b
      %n = simulation.logic.unary bit_not %v : (!b) -> !b
      simulation.ref.store %n to %q : !b, !ref
      cf.br ^wait
    }
  }
}
