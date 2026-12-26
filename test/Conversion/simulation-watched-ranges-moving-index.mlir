// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines,materialize-runtime-byte-globals)' | FileCheck %s

// The bits that this wait watches are known only when it begins, and the record
// of the wait no longer tells that they can move (IEEE 1800-2023 9.4.2). So a
// plan with such a wait lists no range and has no static fanout.
// CHECK-NOT: @__talos_aot_watched_ranges_v1
// CHECK: llvm.func @moving
// CHECK-NOT: @__talos_aot_watched_ranges_v1

!ref = !simulation.ref<i1>
!reg = !simulation.ref<i8>
!part = !simulation.ref<i4>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable, native.debug_timing, schedule.native_scheduler = 0 : i32} {
  simulation.design @moving_index {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "writer"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "forward"
    simulation.code_unit.decl 6 in 0 initial hierarchy "stop"
    simulation.code_unit.decl 7 in 0 fork hierarchy "completed"
    simulation.code_unit.decl 8 in 0 fork hierarchy "moving"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !reg
      %y = simulation.context.storage %ctx[2] : !ref
      %p = simulation.spawn @clock(%ctx, %c) : !simulation.context, !ref -> !simulation.process
      %r = simulation.spawn @writer(%ctx, %c, %q) : !simulation.context, !ref, !reg -> !simulation.process
      %s = simulation.spawn @forward(%ctx, %q, %y) : !simulation.context, !reg, !ref -> !simulation.process
      %u = simulation.spawn @stop(%ctx, %q) : !simulation.context, !reg -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^tick
    ^tick:
      %v = simulation.ref.load %c : !ref -> i1
      %one = arith.constant true
      %n = arith.xori %v, %one : i1
      simulation.ref.store %n to %c : i1, !ref
      cf.br ^wait
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^assign : !ref
    ^assign:
      %v = simulation.ref.load %q : !reg -> i8
      %one = arith.constant 1 : i8
      %n = arith.addi %v, %one : i8
      simulation.nba.enqueue %n to %q : (i8, !reg) -> ()
      cf.br ^wait
    }
    simulation.func private @forward(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      cf.br ^copy
    ^copy:
      %bit = simulation.ref.extract %q from 7 : !reg -> !ref
      %v = simulation.ref.load %bit : !ref -> i1
      simulation.ref.store %v to %y : i1, !ref
      simulation.suspend.change %bit to ^copy : !ref
    }
    simulation.func private @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      %d = simulation.time.constant 31
      simulation.suspend.delay %d to ^end
    ^end:
      %f8 = simulation.spawn @moving(%ctx, %q) : !simulation.context, !reg -> !simulation.process
      %child = simulation.spawn @completed(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @moving(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 8 : i64}> {
      cf.br ^wait
    ^wait:
      %index = simulation.ref.load %q : !reg -> i8
      %s = simulation.ref.dyn_extract %q from %index : (!reg, i8) -> !part
      simulation.suspend.change %s to ^done : !part
    ^done:
      simulation.return
    }
    simulation.func private @completed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 13 : i32, code_unit_id = 7 : i64}> {
      %exit = arith.constant 0 : i32
      simulation.finish %ctx, %exit
      simulation.return
    }
  }
}
