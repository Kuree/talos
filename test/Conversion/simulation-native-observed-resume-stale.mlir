// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.readable_eval_state, native.debug_timing}"},simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=read},convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2> %t.read
// RUN: FileCheck %s --check-prefix=READ < %t.read
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2> %t.off
// RUN: FileCheck %s --check-prefix=RETAINED --implicit-check-not='llvm.call @talos_rt_v1_sampled_plane' < %t.off
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=full},convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2> %t.full
// RUN: FileCheck %s --check-prefix=RETAINED --implicit-check-not='llvm.call @talos_rt_v1_sampled_plane' < %t.full

// The fused Observed resume marker is consumed only where its proof still
// holds. Its producer runs no fusion here, so each marker below was left by
// an earlier pipeline. Under --vpi=read, a single-wait Observed process that
// only the root spawns, once, resumes only as its own activation, so its
// sampled bus comes from the Preponed snapshot in place (IEEE 1800-2023
// 16.5.1, lrm-2023.txt:25485-25491) as a fused kernel's does. A process that
// the root spawns twice, and one that waits and resumes in Active, keep the
// checked read: their markers are stale. Without a generated plan owning the
// planes (this design runs on the generic scheduler) no resumed load reads in
// place. Off and full VPI, where the producer marks nothing, ignore a
// retained marker.
// READ: talos fused Observed resume: loads=1 in_place=0 sampled=1 in_snapshot=1 stale_markers=2
// READ-LABEL: simulation.func private @single(
// READ: schedule.state.load_handle @__talos_state_value
// READ: llvm.call @talos_rt_v1_sampled_plane(
// READ: llvm.call @talos_rt_v1_sampled_plane(
// READ: llvm.call @talos_rt_v1_sampled_read(
// READ: runtime.bytes.constant "single %b %b"
// READ-LABEL: simulation.func private @twin(
// READ-NOT: llvm.call @talos_rt_v1_sampled_plane(
// READ: llvm.call @talos_rt_v1_sampled_read(
// READ-NOT: llvm.call @talos_rt_v1_sampled_plane(
// READ: runtime.bytes.constant "twin %b %b"
// READ-LABEL: simulation.func private @active(
// READ-NOT: llvm.call @talos_rt_v1_sampled_plane(
// READ: llvm.call @talos_rt_v1_sampled_read(
// READ-NOT: llvm.call @talos_rt_v1_sampled_plane(
// READ: runtime.bytes.constant "active %b %b"
// RETAINED-LABEL: simulation.func private @single(
// RETAINED: schedule.suspend.edge posedge {{.*}}schedule.fused_observed_resume
// RETAINED: llvm.call @talos_rt_v1_sampled_read(
// RETAINED: runtime.bytes.constant "single %b %b"

!b = !simulation.logic<1>
!w = !simulation.logic<96>
!ref = !simulation.ref<!b>
!net = !simulation.net<!b>
!bus = !simulation.net<!w>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable} {
  simulation.design @stale {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !b design
    simulation.net.decl 1 in 0 : !w design
    simulation.storage.decl 0 in 0 : !b design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "single"
    simulation.code_unit.decl 4 in 0 always hierarchy "twin"
    simulation.code_unit.decl 5 in 0 always hierarchy "active"
    simulation.code_unit.decl 6 in 0 observer hierarchy "low"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %rst = simulation.context.net %ctx[0] : !net
      %bus = simulation.context.net %ctx[1] : !bus
      %clk = simulation.context.storage %ctx[0] : !ref
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %s = simulation.spawn @single(%ctx, %clk, %rst, %bus) : !simulation.context, !ref, !net, !bus -> !simulation.process
      %t0 = simulation.spawn @twin(%ctx, %clk, %rst, %bus) : !simulation.context, !ref, !net, !bus -> !simulation.process
      %t1 = simulation.spawn @twin(%ctx, %clk, %rst, %bus) : !simulation.context, !ref, !net, !bus -> !simulation.process
      %a = simulation.spawn @active(%ctx, %clk, %rst, %bus) : !simulation.context, !ref, !net, !bus -> !simulation.process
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
    // An unfused Observed process, spawned once by the root: its resume runs
    // only as its own activation, so the marker's proof holds for it too.
    simulation.func private @single(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %bus: !bus {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> {schedule.fused_observed_resume} : !ref
    ^body:
      %fd = arith.constant 1 : i32
      %level = simulation.net.read %rst : !net -> !b
      %sampled = simulation.assert.sampled_read %ctx from %bus : (!simulation.context, !bus) -> !w
      %text = simulation.bytes.constant "single %b %b"
      simulation.display %ctx to %fd(%text, %level, %sampled) newline = true radix = <decimal> flags = [0, 0, 0] : !simulation.bytes, !b, !w
      cf.br ^wait
    }
    // Spawned twice.
    simulation.func private @twin(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %bus: !bus {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> {schedule.fused_observed_resume} : !ref
    ^body:
      %fd = arith.constant 1 : i32
      %level = simulation.net.read %rst : !net -> !b
      %sampled = simulation.assert.sampled_read %ctx from %bus : (!simulation.context, !bus) -> !w
      %text = simulation.bytes.constant "twin %b %b"
      simulation.display %ctx to %fd(%text, %level, %sampled) newline = true radix = <decimal> flags = [0, 0, 0] : !simulation.bytes, !b, !w
      cf.br ^wait
    }
    // An Active process.
    simulation.func private @active(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %bus: !bus {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, home_region = 2 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 2 : i32}> {schedule.fused_observed_resume} : !ref
    ^body:
      %fd = arith.constant 1 : i32
      %level = simulation.net.read %rst : !net -> !b
      %sampled = simulation.assert.sampled_read %ctx from %bus : (!simulation.context, !bus) -> !w
      %text = simulation.bytes.constant "active %b %b"
      simulation.display %ctx to %fd(%text, %level, %sampled) newline = true radix = <decimal> flags = [0, 0, 0] : !simulation.bytes, !b, !w
      cf.br ^wait
    }
    // A language observer: loads outside a process activation may run inside
    // an observer's scoped publication view.
    simulation.func private @low(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %rst: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 6 : i64}> attributes {schedule.observer_four_state = false, schedule.observer_width = 1 : i32} {
      %zero = simulation.logic.constant false, false : !b
      %level = simulation.net.read %rst : !net -> !b
      %low = simulation.logic.compare case_eq %level, %zero : (!b, !b) -> i1
      simulation.return %low : i1
    }
  }
}
