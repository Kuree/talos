// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-fuse-observed-processes))' | FileCheck %s --check-prefix=READ
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph,talos-sim-fuse-observed-processes))' | FileCheck %s --check-prefix=OTHER --implicit-check-not=schedule.fused_observed_resume
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-fuse-observed-processes))' | FileCheck %s --check-prefix=OTHER --implicit-check-not=schedule.fused_observed_resume

// Concurrent assertions are evaluated in the Observed region (IEEE 1800-2023
// 4.4.2.5, 16.5). Under --vpi=read the fused process names its one shared wait
// as the resume of the fused members, for the native read-mode access proof.
// The members' own waits, and the waits fused in other modes, are unmarked.
// READ-LABEL: simulation.func private @__talos_observed_
// READ-NOT: simulation.suspend
// READ: simulation.suspend.edge posedge {{.*}} {schedule.fused_observed_resume}
// READ-NOT: simulation.suspend
// READ: "first %b"
// READ-NOT: simulation.suspend
// READ: "second %b"
// READ-NOT: simulation.suspend
// OTHER-LABEL: simulation.func private @__talos_observed_
// OTHER: simulation.suspend.edge posedge

!b = !simulation.logic<1>
!ref = !simulation.ref<!b>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable} {
  simulation.design @marker {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !b design
    simulation.storage.decl 1 in 0 : !b design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "first"
    simulation.code_unit.decl 4 in 0 always hierarchy "second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %a = simulation.context.storage %ctx[1] : !ref
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %f = simulation.spawn @first(%ctx, %clk, %a) : !simulation.context, !ref, !ref -> !simulation.process
      %s = simulation.spawn @second(%ctx, %clk, %a) : !simulation.context, !ref, !ref -> !simulation.process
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
    simulation.func private @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> : !ref
    ^body:
      %fd = arith.constant 1 : i32
      %held = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> !b
      %text = simulation.bytes.constant "first %b"
      simulation.display %ctx to %fd(%text, %held) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !b
      cf.br ^wait
    }
    simulation.func private @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> : !ref
    ^body:
      %fd = arith.constant 1 : i32
      %held = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> !b
      %text = simulation.bytes.constant "second %b"
      simulation.display %ctx to %fd(%text, %held) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !b
      cf.br ^wait
    }
  }
}
