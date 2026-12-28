// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --implicit-check-not=@reader.__talos_table_body
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{schedule.native_scheduler = 0 : i32}"},simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-native-aot-analysis)' -o /dev/null 2>&1 | FileCheck %s --check-prefix=AUTO

// The runtime delay expires on the falling edge. Only a strictly earlier
// deadline goes to the runtime alone. The edge wakes the generated reader
// and the shared slot drains the deadline before NBA (IEEE 1800-2023
// 4.4.2.2-4, 4.5, 4.7). The reader needs no second native implementation.
// CHECK: schedule.eval.runtime_calendar
// CHECK-NOT: @reader.__talos_native_execute
// CHECK: llvm.mlir.addressof @reader.__talos_bytecode_entry
// CHECK: llvm.mlir.addressof @reader.__talos_start
// CHECK: llvm.call @talos_rt_v2_scheduler_prepare_periodic_aot
// CHECK: llvm.call @talos_rt_v1_scheduler_drain_periodic_aot
// CHECK: llvm.icmp "ult" {{.*}} : i64
// CHECK: llvm.call @talos_rt_v1_scheduler_enter_periodic_aot

// Explicit eval above exercises the shared loop even for a small graph.
// Auto leaves this graph intact for the AOT scheduler.
// AUTO: native-aot eligible=true fully=true selected=true periodic=true
// AUTO: actor 2 @waiter

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32, native.closed_executable} {
  simulation.design @tie {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "reader"
    simulation.code_unit.decl 3 in 0 always hierarchy "waiter"
    simulation.code_unit.decl 4 in 0 always hierarchy "clock"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %out = simulation.context.storage %ctx[1] : !ref
      %r = simulation.spawn @reader(%ctx, %clk, %out) : !ctx, !ref, !ref -> !simulation.process
      %w = simulation.spawn @waiter(%ctx) : !ctx -> !simulation.process
      %c = simulation.spawn @clock(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func private @reader(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge negedge %c to ^body : !ref
    ^body:
      %v = simulation.ref.load %q : !ref -> i1
      %one = arith.constant true
      %inv = arith.xori %v, %one : i1
      simulation.nba.enqueue %inv to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @waiter(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^pause : !ref
    ^pause:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^sample
    ^sample:
      %q = simulation.context.storage %ctx[1] : !ref
      simulation.suspend.change %q to ^wait : !ref
    }
    simulation.func private @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^tick
    ^tick:
      %v = simulation.ref.load %c : !ref -> i1
      %one = arith.constant true
      %next = arith.xori %v, %one : i1
      simulation.ref.store %next to %c : i1, !ref
      cf.br ^wait
    }
  }
}
