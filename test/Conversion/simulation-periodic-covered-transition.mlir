// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=full},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=CHECK --check-prefix=FULL
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.readable_eval_state}"},simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=read},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=CHECK --check-prefix=READ

// Neither clock has a forwarded copy. The aux loop carries a value across
// its wait and needs subscriber delivery. The clk counter runs directly
// and its bootstrap waiter has an indexed row.
// CHECK-LABEL: llvm.func @__talos_aot_schedule_run_v1(
// FULL: llvm.call @talos_rt_v2_scheduler_prepare_periodic_aot(
// READ: llvm.call @talos_rt_v2_prepare_read_periodic(
// CHECK: llvm.call @talos_rt_v1_scheduler_enter_periodic_aot(
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_periodic_routed_transition
// CHECK: %[[AUX:.*]] = llvm.mlir.constant(3 : i32)
// CHECK: llvm.call @talos_rt_v1_scheduler_periodic_transition(%arg1, %[[AUX]],
// READ: llvm.call @talos_rt_v1_publish_read_clock(
// CHECK: %[[CLK:.*]] = llvm.mlir.constant(1 : i32)
// CHECK: llvm.call @talos_rt_v1_scheduler_periodic_routed_transition(%arg1, %[[CLK]],
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_periodic_routed_transition
// READ: llvm.call @talos_rt_v1_publish_read_clock(
!bitref = !simulation.ref<!simulation.logic<1>>
!wordref = !simulation.ref<!simulation.logic<32>>

module attributes {
  native.closed_executable,
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @external_clock {
    simulation.scope.decl 0 hierarchy "external_clock"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "external_clock.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "external_clock.counter"
    simulation.code_unit.decl 3 in 0 always hierarchy "external_clock.clock"
    simulation.code_unit.decl 4 in 0 always hierarchy "external_clock.other"
    simulation.code_unit.decl 5 in 0 initial hierarchy "external_clock.consumer"
    simulation.code_unit.decl 6 in 0 initial hierarchy "external_clock.bootstrap"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design hierarchy "external_clock.clk"
    simulation.storage.decl 1 in 0 : !simulation.logic<32> design hierarchy "external_clock.count"
    simulation.storage.decl 2 in 0 : !simulation.logic<1> design hierarchy "external_clock.aux"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bitref
      %count = simulation.context.storage %ctx[1] : !wordref
      %zero = simulation.logic.constant false, false : !simulation.logic<1>
      %zero32 = simulation.logic.constant 0 : i32, 0 : i32 : !simulation.logic<32>
      simulation.ref.store %zero to %clk : !simulation.logic<1>, !bitref
      simulation.ref.store %zero32 to %count : !simulation.logic<32>, !wordref
      %aux = simulation.context.storage %ctx[2] : !bitref
      simulation.ref.store %zero to %aux : !simulation.logic<1>, !bitref
      %other = simulation.spawn @other_clock(%ctx, %aux) : !simulation.context, !bitref -> !simulation.process
      %process = simulation.spawn @counter(%ctx, %clk) : !simulation.context, !bitref -> !simulation.process
      %boot = simulation.spawn @bootstrap(%ctx, %clk) : !simulation.context, !bitref -> !simulation.process
      %watch = simulation.spawn @consumer(%ctx, %aux) : !simulation.context, !bitref -> !simulation.process
      %osc = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bitref -> !simulation.process
      simulation.return
    }
    simulation.func @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !bitref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^step <{site = #schedule.continuation<id = 1>}> : !bitref
    ^step:
      %count = simulation.context.storage %ctx[1] : !wordref
      %old = simulation.ref.load %count : !wordref -> !simulation.logic<32>
      %one = simulation.logic.constant 1 : i32, 0 : i32 : !simulation.logic<32>
      %next = simulation.logic.binary add %old, %one : !simulation.logic<32>
      simulation.nba.enqueue %next to %count : (!simulation.logic<32>, !wordref) -> ()
      cf.br ^wait
    }
    simulation.func @consumer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %aux: !bitref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %n = arith.constant 5 : i64
      cf.br ^wait(%n : i64)
    ^wait(%a: i64):
      simulation.suspend.edge posedge %aux to ^step(%a : i64)
          {schedule.procedural_event_wait} : !bitref
    ^step(%c: i64):
      %one = arith.constant 1 : i64
      %left = arith.subi %c, %one : i64
      %more = arith.cmpi sgt, %c, %one : i64
      cf.cond_br %more, ^wait(%left : i64), ^done
    ^done:
      simulation.return
    }
    simulation.func @bootstrap(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !bitref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      simulation.suspend.edge negedge %clk to ^done <{site = #schedule.continuation<id = 3>}> : !bitref
    ^done:
      %d = simulation.time.constant 10
      simulation.suspend.delay %d to ^finish
    ^finish:
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !bitref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 2>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !bitref -> !simulation.logic<1>
      %new = simulation.logic.unary bit_not %old : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %new to %clk : !simulation.logic<1>, !bitref
      cf.br ^wait
    }
    simulation.func @other_clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !bitref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 3
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 4>, timing = #schedule.timing_site<id = 1, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !bitref -> !simulation.logic<1>
      %new = simulation.logic.unary bit_not %old : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %new to %clk : !simulation.logic<1>, !bitref
      cf.br ^wait
    }
  }
}
