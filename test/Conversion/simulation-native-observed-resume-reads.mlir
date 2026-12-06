// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.readable_eval_state}"},simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-fuse-observed-processes,talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=read},convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2> %t.read
// RUN: FileCheck %s --check-prefix=MARK < %t.read
// RUN: FileCheck %s --check-prefix=CURRENT < %t.read
// RUN: FileCheck %s --check-prefix=SAMPLED < %t.read
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.readable_eval_state, schedule.native_scheduler = 1 : i32}"},simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-fuse-observed-processes,talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=read},convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2> %t.generic
// RUN: FileCheck %s --check-prefix=GENERIC < %t.generic
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-fuse-observed-processes,talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=full},convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after=prepare-native-fragments -o /dev/null 2> %t.full
// RUN: FileCheck %s --check-prefix=FULL --implicit-check-not=schedule.fused_observed_resume < %t.full

// Four concurrent assertions on one clock edge fuse into one Observed process
// under --vpi=read (IEEE 1800-2023 4.4.2.5, lrm-2023.txt:3553-3557; 16.5),
// which the generated plan runs (schedule.native_scheduler = aot). Its resume
// runs only as that process's own activation, never inside an observer
// evaluation, so a current read of a fixed range of a projected root takes
// the plane in place, both planes of a four-state net included (16.12,
// lrm-2023.txt:28829-28830: disable iff reads current values), and so does a
// whole guarded variable. A dynamically selected current read keeps its
// publication guard, and a selected capture, a process argument, its checked
// load. Start-up code, which the root spawn runs, and the observer keep the
// checked runtime loads.
// MARK-LABEL: simulation.func private @__talos_observed_
// MARK: schedule.suspend.edge posedge {{.*}}schedule.fused_observed_resume
// CURRENT-LABEL: func.func private @low(
// CURRENT: schedule.state.load_handle @__talos_state_value
// CURRENT-NEXT: schedule.state.load_handle @__talos_state_unknown
// CURRENT-LABEL: simulation.func private @twice(
// CURRENT: schedule.state.load_handle @__talos_state_value
// CURRENT-LABEL: simulation.func private @__talos_observed_
// CURRENT: schedule.state.load_handle @__talos_state_value
// CURRENT-NEXT: schedule.state.load_handle @__talos_state_unknown
// CURRENT: schedule.suspend.edge posedge
// CURRENT-NOT: schedule.state.load_handle
// CURRENT: schedule.state.load @__talos_state_value[0]
// CURRENT-NEXT: llvm.trunc
// CURRENT-NEXT: schedule.state.load @__talos_state_unknown[0]
// CURRENT: llvm.call @talos_rt_v1_static_specialization_guard(
// CURRENT: schedule.state.load @__talos_state_value[%{{[0-9]+}}] {{.*}}window
// CURRENT: llvm.call @talos_rt_v1_static_specialization_guard(
// CURRENT: schedule.state.load @__talos_state_unknown[%{{[0-9]+}}] {{.*}}window
// CURRENT: schedule.state.load @__talos_state_value{{\[}}[[WIDE:[0-9]+]]]
// CURRENT-NEXT: schedule.state.load @__talos_state_unknown{{\[}}[[WIDE]]]
// CURRENT-NEXT: runtime.bytes.constant "first
// CURRENT-NOT: schedule.state.load_handle
// CURRENT: schedule.state.load @__talos_state_value[0]
// CURRENT-NEXT: llvm.trunc
// CURRENT-NEXT: schedule.state.load @__talos_state_unknown[0]
// CURRENT-NOT: schedule.state.load_handle
// CURRENT: runtime.bytes.constant "second
// CURRENT: schedule.state.load_handle @__talos_state_value[%arg{{[0-9]+}}]
// CURRENT-NEXT: schedule.state.load_handle @__talos_state_unknown[%arg{{[0-9]+}}]
// CURRENT-NEXT: runtime.bytes.constant "third %b"
// A sampled value of a fixed slice of a projected net comes from the Preponed
// snapshot in place, as a variable's does (16.5.1, lrm-2023.txt:25485-25491);
// the slice straddles a 64-bit word. A dynamically selected sampled value
// keeps the runtime read, and so does a captured net whose metadata names a
// bus the root may not pass: only the checked read follows the net passed.
// Start-up samples stay checked.
// SAMPLED-LABEL: simulation.func private @__talos_observed_
// SAMPLED-NOT: llvm.call @talos_rt_v1_sampled_plane(
// SAMPLED: llvm.call @talos_rt_v1_sampled_read(
// SAMPLED-NOT: llvm.call @talos_rt_v1_sampled_plane(
// SAMPLED: schedule.suspend.edge posedge
// SAMPLED: schedule.handle.guard
// SAMPLED-NEXT: llvm.mlir.constant(1 : i64)
// SAMPLED-NEXT: schedule.context
// SAMPLED-NEXT: llvm.call @talos_rt_v1_sampled_read(
// SAMPLED: arith.constant 60 : i64
// SAMPLED-NEXT: %[[SLICE:[a-z0-9_]+]] = arith.constant {{[0-9]+}} : i64
// SAMPLED: %[[VALUE:[0-9]+]] = llvm.call @talos_rt_v1_sampled_plane(
// SAMPLED: %[[UNKNOWN:[0-9]+]] = llvm.call @talos_rt_v1_sampled_plane(
// SAMPLED: llvm.getelementptr %[[VALUE]][7] : (!llvm.ptr) -> !llvm.ptr, i8
// SAMPLED-NEXT: llvm.load {{.*}} -> i16
// SAMPLED-NEXT: llvm.mlir.constant(4 : i16)
// SAMPLED: llvm.getelementptr %[[UNKNOWN]][7] : (!llvm.ptr) -> !llvm.ptr, i8
// SAMPLED-NEXT: llvm.load {{.*}} -> i16
// SAMPLED-NEXT: llvm.mlir.constant(4 : i16)
// SAMPLED: llvm.call @talos_rt_v1_sampled_read(%{{.*}}, %[[SLICE]],
// SAMPLED: runtime.bytes.constant "first
// SAMPLED: llvm.call @talos_rt_v1_sampled_plane(
// SAMPLED: runtime.bytes.constant "second
// SAMPLED: llvm.call @talos_rt_v1_sampled_plane(
// SAMPLED: llvm.call @talos_rt_v1_sampled_plane(
// SAMPLED: llvm.call @talos_rt_v1_sampled_read(
// SAMPLED: llvm.call @talos_rt_v1_sampled_plane(
// SAMPLED: llvm.call @talos_rt_v1_sampled_plane(
// SAMPLED: llvm.call @talos_rt_v1_sampled_read(
// SAMPLED-NOT: llvm.call @talos_rt_v1_sampled_plane(
// SAMPLED: llvm.call @talos_rt_v1_sampled_read(%{{[0-9]+}}, %arg{{[0-9]+}},
// SAMPLED-NOT: llvm.call @talos_rt_v1_sampled_plane(
// SAMPLED: runtime.bytes.constant "fifth
// Without a generated plan the checked load can read the canonical image, so
// the generic scheduler's resume keeps every checked load; the snapshot reads
// do not depend on it.
// GENERIC-LABEL: simulation.func private @__talos_observed_
// GENERIC: schedule.suspend.edge posedge {{.*}}schedule.fused_observed_resume
// GENERIC-NOT: schedule.state.load @__talos_state_value[0]
// GENERIC: schedule.state.load_handle @__talos_state_value[%c
// GENERIC-NEXT: schedule.state.load_handle @__talos_state_unknown[%c
// GENERIC: llvm.call @talos_rt_v1_sampled_plane(
// GENERIC: llvm.call @talos_rt_v1_static_specialization_guard(
// GENERIC: llvm.call @talos_rt_v1_static_specialization_guard(
// GENERIC: schedule.state.load @__talos_state_value{{\[}}[[WIDE:[0-9]+]]]
// GENERIC-NEXT: cf.br
// GENERIC-NEXT: ^bb{{[0-9]+}}:
// GENERIC-NEXT: schedule.state.load_handle @__talos_state_value
// GENERIC-NOT: schedule.state.load @__talos_state_value[0]
// GENERIC: runtime.bytes.constant "first
// GENERIC-NOT: schedule.state.load @__talos_state_value[0]
// GENERIC: schedule.state.load_handle @__talos_state_value[%c
// GENERIC-NOT: schedule.state.load @__talos_state_value[0]
// GENERIC: runtime.bytes.constant "second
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
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable, schedule.native_scheduler = 2 : i32} {
  simulation.design @resume {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !b design
    simulation.net.decl 1 in 0 : !w design
    simulation.net.decl 2 in 0 : !w design
    simulation.net.decl 3 in 0 : !w design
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
    simulation.code_unit.decl 9 in 0 always hierarchy "fifth"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %rst = simulation.context.net %ctx[0] : !net
      %bus = simulation.context.net %ctx[1] : !bus
      %clk = simulation.context.storage %ctx[0] : !ref
      %wide = simulation.context.storage %ctx[1] : !wide
      %index = simulation.context.storage %ctx[2] : !sel
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %f = simulation.spawn @first(%ctx, %clk, %rst, %bus, %wide, %index) : !simulation.context, !ref, !net, !bus, !wide, !sel -> !simulation.process
      %s = simulation.spawn @second(%ctx, %clk, %rst, %bus) : !simulation.context, !ref, !net, !bus -> !simulation.process
      %t = simulation.spawn @twice(%ctx, %clk, %rst) : !simulation.context, !ref, !net -> !simulation.process
      %bit3 = simulation.ref.extract %wide from 3 : !wide -> !ref
      %h = simulation.spawn @third(%ctx, %clk, %bit3) : !simulation.context, !ref, !ref -> !simulation.process
      %busA = simulation.context.net %ctx[2] : !bus
      %busB = simulation.context.net %ctx[3] : !bus
      %now = simulation.ref.load %clk : !ref -> !b
      %low = simulation.logic.constant false, false : !b
      %pickA = simulation.logic.compare case_eq %now, %low : (!b, !b) -> i1
      %pick = arith.select %pickA, %busA, %busB : !bus
      %v = simulation.spawn @fifth(%ctx, %clk, %pick, %busA, %busB) : !simulation.context, !ref, !bus, !bus, !bus -> !simulation.process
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
      %current = simulation.ref.load %bit : !ref -> !b
      %whole = simulation.ref.load %wide : !wide -> !s
      %body = simulation.bytes.constant "first %b %b %b %b %b"
      simulation.display %ctx to %fd(%body, %level, %chosen, %sampled, %current, %whole) newline = true radix = <decimal> flags = [0, 0, 0, 0, 0, 0] : !simulation.bytes, !b, !b, !s, !b, !s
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
    // The root passes either of two nets for a capture whose metadata names
    // the first bus: only the checked read follows the net actually passed.
    simulation.func private @fifth(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %pick: !bus {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}, %busA: !bus {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 2 : i64}, %busB: !bus {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 9 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> : !ref
    ^body:
      %fd = arith.constant 1 : i32
      %a = simulation.assert.sampled_read %ctx from %busA : (!simulation.context, !bus) -> !w
      %b = simulation.assert.sampled_read %ctx from %busB : (!simulation.context, !bus) -> !w
      %picked = simulation.assert.sampled_read %ctx from %pick : (!simulation.context, !bus) -> !w
      %body = simulation.bytes.constant "fifth %b %b %b"
      simulation.display %ctx to %fd(%body, %a, %b, %picked) newline = true radix = <decimal> flags = [0, 0, 0, 0] : !simulation.bytes, !w, !w, !w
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
