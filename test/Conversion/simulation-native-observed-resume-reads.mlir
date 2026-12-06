// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.readable_eval_state}"},simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-fuse-observed-processes,talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=read},convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2> %t.read
// RUN: FileCheck %s --check-prefix=READ < %t.read
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-fuse-observed-processes,talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=full},convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2> %t.full
// RUN: FileCheck %s --check-prefix=FULL --implicit-check-not=schedule.fused_observed_resume < %t.full

// Two concurrent assertions on one clock edge fuse into one Observed process
// under --vpi=read (IEEE 1800-2023 4.4.2.5, 16.5). Its resume runs only as
// that process's own activation, never inside an observer evaluation, so a
// current read of a fixed root takes the plane in place, both planes of a
// four-state reset included (16.12: disable iff reads current values). Start-up
// code, which the root spawn runs, and the disable observer keep the checked
// runtime loads. A sampled value of a fixed net slice comes from the Preponed
// snapshot in place, as a variable's does (16.5.1); the slice straddles a
// 64-bit word. A dynamically selected sampled value keeps the runtime read.
// READ-LABEL: func.func private @low(
// READ: schedule.state.load_handle @__talos_state_value
// READ-NEXT: schedule.state.load_handle @__talos_state_unknown
// READ-LABEL: simulation.func private @twice(
// READ: schedule.suspend.edge posedge
// READ-NOT: schedule.fused_observed_resume
// READ: schedule.state.load_handle @__talos_state_value
// READ-LABEL: simulation.func private @__talos_observed_
// READ: schedule.state.load_handle @__talos_state_value
// READ-NEXT: schedule.state.load_handle @__talos_state_unknown
// READ-NOT: llvm.call @talos_rt_v1_sampled_plane(
// READ: llvm.call @talos_rt_v1_sampled_read(
// READ-NOT: llvm.call @talos_rt_v1_sampled_plane(
// READ: schedule.suspend.edge posedge {{.*}}schedule.fused_observed_resume
// READ-NOT: schedule.state.load_handle
// READ: schedule.state.load @__talos_state_value[0]
// READ-NEXT: llvm.trunc
// READ-NEXT: schedule.state.load @__talos_state_unknown[0]
// READ-NOT: schedule.state.load_handle
// READ: schedule.handle.guard
// READ-NEXT: llvm.mlir.constant(1 : i64)
// READ-NEXT: schedule.context
// READ-NEXT: llvm.call @talos_rt_v1_sampled_read(
// READ: arith.constant 60 : i64
// READ-NEXT: %[[SLICE:[a-z0-9_]+]] = arith.constant {{[0-9]+}} : i64
// READ: %[[VALUE:[0-9]+]] = llvm.call @talos_rt_v1_sampled_plane(
// READ: %[[UNKNOWN:[0-9]+]] = llvm.call @talos_rt_v1_sampled_plane(
// READ: llvm.getelementptr %[[VALUE]][7] : (!llvm.ptr) -> !llvm.ptr, i8
// READ-NEXT: llvm.load {{.*}} -> i16
// READ-NEXT: llvm.mlir.constant(4 : i16)
// READ: llvm.getelementptr %[[UNKNOWN]][7] : (!llvm.ptr) -> !llvm.ptr, i8
// READ-NEXT: llvm.load {{.*}} -> i16
// READ-NEXT: llvm.mlir.constant(4 : i16)
// READ: llvm.call @talos_rt_v1_sampled_read(%{{.*}}, %[[SLICE]],
// READ-NOT: schedule.state.load_handle
// READ: runtime.display
// READ-NOT: schedule.state.load_handle
// READ: schedule.state.load @__talos_state_value[0]
// READ-NEXT: llvm.trunc
// READ-NEXT: schedule.state.load @__talos_state_unknown[0]
// READ-NOT: schedule.state.load_handle
// READ: llvm.call @talos_rt_v1_sampled_plane(
// READ-NOT: schedule.state.load_handle
// READ: runtime.display
// A selected capture's handle is a process argument: its read stays checked.
// READ: schedule.state.load_handle @__talos_state_value[%arg{{[0-9]+}}]
// READ-NEXT: schedule.state.load_handle @__talos_state_unknown[%arg{{[0-9]+}}]
// READ-NEXT: runtime.bytes.constant "third %b"
// With write access the resume keeps its checked loads.
// FULL-LABEL: simulation.func private @__talos_observed_
// FULL: schedule.suspend.edge posedge
// FULL: schedule.state.load_handle @__talos_state_value
// FULL-NEXT: schedule.state.load_handle @__talos_state_unknown

!b = !simulation.logic<1>
!w = !simulation.logic<96>
!s = !simulation.logic<8>
!ref = !simulation.ref<!b>
!net = !simulation.net<!b>
!bus = !simulation.net<!w>
!wide = !simulation.ref<!s>
!sel = !simulation.ref<!simulation.logic<2>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable} {
  simulation.design @resume {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !b design
    simulation.net.decl 1 in 0 : !w design
    simulation.storage.decl 0 in 0 : !b design
    simulation.storage.decl 1 in 0 : !s design
    simulation.storage.decl 2 in 0 : !simulation.logic<2> design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "first"
    simulation.code_unit.decl 4 in 0 always hierarchy "second"
    simulation.code_unit.decl 5 in 0 observer hierarchy "low"
    simulation.code_unit.decl 6 in 0 initial hierarchy "watch"
    simulation.code_unit.decl 7 in 0 always hierarchy "twice"
    simulation.code_unit.decl 8 in 0 always hierarchy "third"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %rst = simulation.context.net %ctx[0] : !net
      %bus = simulation.context.net %ctx[1] : !bus
      %clk = simulation.context.storage %ctx[0] : !ref
      %wide = simulation.context.storage %ctx[1] : !wide
      %index = simulation.context.storage %ctx[2] : !sel
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %f = simulation.spawn @first(%ctx, %clk, %rst, %bus, %wide, %index) : !simulation.context, !ref, !net, !bus, !wide, !sel -> !simulation.process
      %s = simulation.spawn @second(%ctx, %clk, %rst, %bus) : !simulation.context, !ref, !net, !bus -> !simulation.process
      %w = simulation.spawn @watch(%ctx, %rst) : !simulation.context, !net -> !simulation.process
      %t = simulation.spawn @twice(%ctx, %clk, %rst) : !simulation.context, !ref, !net -> !simulation.process
      %bit3 = simulation.ref.extract %wide from 3 : !wide -> !ref
      %h = simulation.spawn @third(%ctx, %clk, %bit3) : !simulation.context, !ref, !ref -> !simulation.process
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
    // assert property (@(posedge clk) disable iff (rst === 0) ...) whose
    // start-up reads rst and a bus slice before the first wait.
    simulation.func private @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %bus: !bus {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}, %wide: !wide {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %index: !sel {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 3 : i64}> {
      %fd = arith.constant 1 : i32
      %level0 = simulation.net.read %rst : !net -> !b
      %slice0 = simulation.net.extract %bus from 60 : !bus -> !simulation.net<!s>
      %sampled0 = simulation.assert.sampled_read %ctx from %slice0 : (!simulation.context, !simulation.net<!s>) -> !s
      %text = simulation.bytes.constant "start %b %b"
      simulation.display %ctx to %fd(%text, %level0, %sampled0) newline = true radix = <decimal> flags = [0, 0, 0] : !simulation.bytes, !b, !s
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> : !ref
    ^body:
      %level = simulation.net.read %rst : !net -> !b
      %at = simulation.assert.sampled_read %ctx from %index : (!simulation.context, !sel) -> !simulation.logic<2>
      %bit = simulation.ref.dyn_extract %wide from %at : (!wide, !simulation.logic<2>) -> !ref
      %chosen = simulation.assert.sampled_read %ctx from %bit : (!simulation.context, !ref) -> !b
      %slice = simulation.net.extract %bus from 60 : !bus -> !simulation.net<!s>
      %sampled = simulation.assert.sampled_read %ctx from %slice : (!simulation.context, !simulation.net<!s>) -> !s
      %body = simulation.bytes.constant "first %b %b %b"
      simulation.display %ctx to %fd(%body, %level, %chosen, %sampled) newline = true radix = <decimal> flags = [0, 0, 0, 0] : !simulation.bytes, !b, !b, !s
      cf.br ^wait
    }
    simulation.func private @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %bus: !bus {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> : !ref
    ^body:
      %fd = arith.constant 1 : i32
      %level = simulation.net.read %rst : !net -> !b
      %sampled = simulation.assert.sampled_read %ctx from %bus : (!simulation.context, !bus) -> !w
      %body = simulation.bytes.constant "second %b %b"
      simulation.display %ctx to %fd(%body, %level, %sampled) newline = true radix = <decimal> flags = [0, 0, 0] : !simulation.bytes, !b, !w
      cf.br ^wait
    }
    simulation.func private @low(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %rst: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64}> attributes {schedule.observer_four_state = false, schedule.observer_width = 1 : i32} {
      %zero = simulation.logic.constant false, false : !b
      %level = simulation.net.read %rst : !net -> !b
      %low = simulation.logic.compare case_eq %level, %zero : (!b, !b) -> i1
      simulation.return %low : i1
    }
    simulation.func private @watch(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %rst: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      %initial = arith.constant false
      %observer = simulation.observer.bind @low values(%rst : !net) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %observer, %initial conditions 0 edges [1] indices [-1] to ^done : !simulation.observer<i1>, i1
    ^done:
      %fd = arith.constant 1 : i32
      %text = simulation.bytes.constant "reset"
      simulation.display %ctx to %fd(%text) newline = true radix = <decimal> flags = [0] : !simulation.bytes
      simulation.return
    }
    // A selected capture is not rebuilt in the fused process; its handle stays
    // a process argument.
    simulation.func private @third(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %bit: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64, simulation.descriptor_root_type = !s, simulation.descriptor_low = 3 : i64, simulation.descriptor_packed_low = 3 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 8 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> : !ref
    ^body:
      %fd = arith.constant 1 : i32
      %value = simulation.ref.load %bit : !ref -> !b
      %body = simulation.bytes.constant "third %b"
      simulation.display %ctx to %fd(%body, %value) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !b
      cf.br ^wait
    }
    // An Observed process with a second wait is not fused.
    simulation.func private @twice(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 7 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> : !ref
    ^body:
      %fd = arith.constant 1 : i32
      %level = simulation.net.read %rst : !net -> !b
      %text = simulation.bytes.constant "twice %b"
      simulation.display %ctx to %fd(%text, %level) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !b
      simulation.suspend.edge negedge %clk to ^wait <{resume_region = 8 : i32}> : !ref
    }
  }
}
