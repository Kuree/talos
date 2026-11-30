// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' -o %t.mlir
// RUN: talos-opt %s --mlir-disable-threading --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | diff %t.mlir -
// RUN: FileCheck %s --implicit-check-not=__talos_eval_selected_variant_v1_ --implicit-check-not=__talos_periodic_clock_plan_v1 --implicit-check-not=__talos_eval_function_route_v1_ --implicit-check-not=__talos_eval_variant_dispatch_v1_ < %t.mlir

// The design of simulation-periodic-reset-publication.mlir with unequal clock
// phases, which keep the clockless event-driven wrapper instead of a periodic
// plan. That hot wrapper must not reseed variant selectors or pending proofs
// either; the plan-installation invalidator remains responsible for fresh
// executions. Function routes need no generated variant dispatch.
// CHECK-DAG: llvm.mlir.global internal @__talos_eval_kernel_promotion_latched_v1
// CHECK-DAG: llvm.mlir.global internal @__talos_eval_route_promotion_pending_v1
// CHECK-LABEL: llvm.func @__talos_aot_schedule_run_v1(
// CHECK-NOT: @__talos_eval_selected_variant_v1_
// CHECK-NOT: @__talos_eval_route_promotion_pending_v1
// CHECK: llvm.call @talos_rt_v1_scheduler_run_aot_nodes

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @reset_publication {
    simulation.scope.decl 0
    simulation.scope.decl 1 parent 0
    simulation.scope.decl 2 parent 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 1 continuous hierarchy "first"
    simulation.code_unit.decl 4 in 2 continuous hierarchy "second"
    simulation.code_unit.decl 5 in 0 always hierarchy "sample"
    simulation.code_unit.decl 6 in 0 initial hierarchy "observe"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !simulation.logic<1> design
    simulation.storage.decl 2 in 0 : !simulation.logic<1> design
    simulation.storage.decl 3 in 0 : !simulation.logic<1> design
    simulation.storage.decl 4 in 0 : !simulation.logic<1> design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %s0 = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %s1 = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.logic<1>>
      %s2 = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.logic<1>>
      %s3 = simulation.context.storage %ctx[3] : !simulation.ref<!simulation.logic<1>>
      %s4 = simulation.context.storage %ctx[4] : !simulation.ref<!simulation.logic<1>>
      %bit = arith.constant false
      %zero = simulation.logic.constant false, false : !simulation.logic<1>
      simulation.ref.store %bit to %s0 : i1, !simulation.ref<i1>
      simulation.ref.store %zero to %s1 : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.ref.store %zero to %s2 : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.ref.store %zero to %s3 : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.ref.store %zero to %s4 : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      %clock = simulation.spawn @clock(%ctx, %s0) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %first = simulation.spawn @first(%ctx, %s1, %s2) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      %second = simulation.spawn @second(%ctx, %s2, %s3) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      %sample = simulation.spawn @sample(%ctx, %s0, %s3, %s4) : !simulation.context, !simulation.ref<i1>, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      %observe = simulation.spawn @observe(%ctx, %s1, %s2, %s3, %s4) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %s0: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^high
    ^high:
      %low_delay = simulation.time.constant 4
      simulation.suspend.delay %low_delay to ^fall <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^fall:
      %low = arith.constant false
      simulation.ref.store %low to %s0 : i1, !simulation.ref<i1>
      %high_delay = simulation.time.constant 6
      simulation.suspend.delay %high_delay to ^rise <{site = #schedule.continuation<id = 8>, timing = #schedule.timing_site<id = 3, kind = calendar>}>
    ^rise:
      %high = arith.constant true
      simulation.ref.store %high to %s0 : i1, !simulation.ref<i1>
      cf.br ^high
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %s1: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %s2: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^run
    ^run:
      %old = simulation.ref.load %s1 : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %next = simulation.logic.unary bit_not %old : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %next to %s2 {simulation.continuous_store} : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.suspend.change %s1 to ^run <{site = #schedule.continuation<id = 3>}> : !simulation.ref<!simulation.logic<1>>
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %s2: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %s3: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      cf.br ^run
    ^run:
      %old = simulation.ref.load %s2 : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %next = simulation.logic.unary bit_not %old : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %next to %s3 {simulation.continuous_store} : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.suspend.change %s2 to ^run <{site = #schedule.continuation<id = 4>}> : !simulation.ref<!simulation.logic<1>>
    }
    simulation.func @sample(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %s0: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %s3: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %s4: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %s0 to ^run <{site = #schedule.continuation<id = 5>}> : !simulation.ref<i1>
    ^run:
      %value = simulation.ref.load %s3 : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      simulation.nba.enqueue %value to %s4 : (!simulation.logic<1>, !simulation.ref<!simulation.logic<1>>) -> ()
      cf.br ^wait
    }
    simulation.func @observe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %s1: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %s2: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %s3: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %s4: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      %d0 = simulation.time.constant 4
      simulation.suspend.delay %d0 to ^update <{site = #schedule.continuation<id = 6>, timing = #schedule.timing_site<id = 1, kind = calendar>}>
    ^update:
      %one = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.nba.enqueue %one to %s1 : (!simulation.logic<1>, !simulation.ref<!simulation.logic<1>>) -> ()
      %d1 = simulation.time.constant 10
      simulation.suspend.delay %d1 to ^show <{site = #schedule.continuation<id = 7>, timing = #schedule.timing_site<id = 2, kind = calendar>}>
    ^show:
      %v1 = simulation.ref.load %s1 : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %v2 = simulation.ref.load %s2 : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %v3 = simulation.ref.load %s3 : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %v4 = simulation.ref.load %s4 : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %fmt = simulation.bytes.constant "reset=%b inverted=%b forwarded=%b sampled=%b"
      %channel = arith.constant 1 : i32
      simulation.display %ctx to %channel(%fmt, %v1, %v2, %v3, %v4) newline = true radix = <decimal> flags = [0, 0, 0, 0, 0] : !simulation.bytes, !simulation.logic<1>, !simulation.logic<1>, !simulation.logic<1>, !simulation.logic<1>
      simulation.finish %ctx, %channel
      simulation.return
    }
  }
}

