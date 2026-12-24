// RUN: not talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' --mlir-print-ir-after-failure --mlir-print-op-generic=false 2>&1 | FileCheck %s
// RUN: not talos-opt %s --pass-pipeline='builtin.module(test-talos-edit-attributes{op=builtin.module remove=schedule.eval.closure_retry_allowed set={schedule.native_scheduler = 3 : i32}},simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' 2>&1 | FileCheck %s --check-prefix=FORCED

// IEEE 1800-2023 4.3: every process reads what the others wrote. The initial
// procedure keeps this design's eval plan partial, and the helper that stages
// through a variable index makes that plan decline only after the native bodies
// are lowered to stores in the plan's planes. The legacy hybrid would run the
// actors in bytecode, which reads other planes, so the pass gives up and marks
// the module for a second compile with the generic scheduler.

// CHECK: module attributes {{{.*}}schedule.eval.ownership_rejected
// CHECK-NOT: @__talos_aot_schedule_plan_v1

// An eval scheduler that the user asked for by name is not replaced: the
// compile ends with the reason.
// FORCED: error: the design cannot run on the eval scheduler: a nonblocking assignment in a subroutine that several calls can reach; use --native-scheduler=auto or generic

!bits3 = !simulation.packed_array<2 : 0 x !simulation.logic<1>>
!bits7 = !simulation.packed_array<6 : 0 x !simulation.logic<1>>
!bits64 = !simulation.packed_array<63 : 0 x !simulation.logic<1>>
!cells = !simulation.unpacked_array<0 : 5 x !simulation.logic<1>, #simulation.storage_layout<size = 6, alignment = 1, stride = 1, offsets = []>>
module attributes {llvm.data_layout = "e-m:e-i8:8:32-i16:16:32-i64:64-i128:128-n32:64-S128", native.closed_executable, native.optimization_level = 1 : i32, schedule.eval.closure_retry_allowed, schedule.native_scheduler = 0 : i32} {
  simulation.design @late_decline {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !bits3 design
    simulation.storage.decl 2 in 0 : !cells design
    simulation.storage.decl 3 in 0 : !bits64 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design {simulation.internal_state}
    simulation.code_unit.decl 10 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 11 in 0 always hierarchy "clock"
    simulation.code_unit.decl 12 in 0 always hierarchy "clocked"
    simulation.code_unit.decl 13 in 0 function hierarchy "helper"
    simulation.code_unit.decl 14 in 0 always hierarchy "slice"
    simulation.code_unit.decl 15 in 0 initial hierarchy "stimulus"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 10 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %idx = simulation.context.storage %ctx[1] : !simulation.ref<!bits3>
      %wide = simulation.context.storage %ctx[3] : !simulation.ref<!bits64>
      %go = simulation.context.storage %ctx[4] : !simulation.ref<i1>
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %p1 = simulation.spawn @clocked(%ctx, %clk) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %p2 = simulation.spawn @slice(%ctx, %idx, %wide, %go) : !simulation.context, !simulation.ref<!bits3>, !simulation.ref<!bits64>, !simulation.ref<i1> -> !simulation.process
      %p3 = simulation.spawn @stimulus(%ctx, %clk, %idx) : !simulation.context, !simulation.ref<i1>, !simulation.ref<!bits3> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 11 : i64}> {
      cf.br ^wait
    ^wait:
      %five = simulation.time.constant 5
      simulation.suspend.delay %five to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<i1> -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func private @clocked(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 12 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !simulation.ref<i1>
    ^body:
      simulation.call @helper(%ctx) : (!simulation.context) -> ()
      cf.br ^wait
    }
    simulation.func private @helper(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 13 : i64}> {
      %zero = simulation.logic.constant false, false : !simulation.logic<1>
      %idx = simulation.context.storage %ctx[1] : !simulation.ref<!bits3>
      %cells = simulation.context.storage %ctx[2] : !simulation.ref<!cells>
      %packed = simulation.ref.load %idx : !simulation.ref<!bits3> -> !bits3
      %flat = simulation.packed.flatten %packed : (!bits3) -> !simulation.logic<3>
      %index = simulation.logic.resize %flat signed = false : !simulation.logic<3> -> !simulation.logic<65>
      %cell = simulation.ref.array_element %cells[%index] : (!simulation.ref<!cells>, !simulation.logic<65>) -> !simulation.ref<!simulation.logic<1>>
      simulation.nba.enqueue %zero to %cell : (!simulation.logic<1>, !simulation.ref<!simulation.logic<1>>) -> ()
      simulation.return
    }
    simulation.func private @slice(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %idx: !simulation.ref<!bits3> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %wide: !simulation.ref<!bits64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %go: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 14 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %go to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !simulation.ref<i1>
    ^body:
      %fifteen = simulation.logic.constant 15 : i7, 0 : i7 : !simulation.logic<7>
      %value = simulation.packed.unflatten %fifteen : (!simulation.logic<7>) -> !bits7
      %packed = simulation.ref.load %idx : !simulation.ref<!bits3> -> !bits3
      %flat = simulation.packed.flatten %packed : (!bits3) -> !simulation.logic<3>
      %index = simulation.logic.resize %flat signed = false : !simulation.logic<3> -> !simulation.logic<66>
      %part = simulation.ref.dyn_extract %wide from %index : (!simulation.ref<!bits64>, !simulation.logic<66>) -> !simulation.ref<!bits7>
      simulation.nba.enqueue %value to %part : (!bits7, !simulation.ref<!bits7>) -> ()
      cf.br ^wait
    }
    simulation.func private @stimulus(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %idx: !simulation.ref<!bits3> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 15 : i64}> {
      %zero = simulation.logic.constant 0 : i3, 0 : i3 : !simulation.logic<3>
      %value = simulation.packed.unflatten %zero : (!simulation.logic<3>) -> !bits3
      simulation.ref.store %value to %idx : !bits3, !simulation.ref<!bits3>
      %live = simulation.context.storage %ctx[5] : !simulation.ref<i1>
      %true = arith.constant true
      simulation.ref.store %true to %live : i1, !simulation.ref<i1>
      simulation.suspend.edge negedge %clk to ^resume {schedule.procedural_event_wait} : !simulation.ref<i1>
    ^resume:
      %state = simulation.context.storage %ctx[5] : !simulation.ref<i1>
      %running = simulation.ref.load %state : !simulation.ref<i1> -> i1
      cf.cond_br %running, ^done, ^exit
    ^done:
      %cells = simulation.context.storage %ctx[2] : !simulation.ref<!cells>
      %wide = simulation.context.storage %ctx[3] : !simulation.ref<!bits64>
      %cell = simulation.ref.subelement %cells[[0]] : !simulation.ref<!cells> -> !simulation.ref<!simulation.logic<1>>
      %first = simulation.ref.load %cell : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %bit = simulation.ref.subelement %wide[[0]] : !simulation.ref<!bits64> -> !simulation.ref<!simulation.logic<1>>
      %second = simulation.ref.load %bit : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %format = simulation.bytes.constant "%b %b"
      %one = arith.constant 1 : i32
      simulation.display %ctx to %one(%format, %first, %second) newline = true radix = <decimal> flags = [0, 0, 0] : !simulation.bytes, !simulation.logic<1>, !simulation.logic<1>
      simulation.finish %ctx, %one
      %false = arith.constant false
      simulation.ref.store %false to %state : i1, !simulation.ref<i1>
      simulation.return
    ^exit:
      simulation.return
    }
  }
}
