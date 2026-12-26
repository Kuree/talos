// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines,materialize-runtime-byte-globals)' | FileCheck %s --implicit-check-not=__talos_aot_unreported_writes_v1
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.check_wakeups}"},simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines,materialize-runtime-byte-globals)' | FileCheck %s --check-prefix=CHECKED

// The processes that `stop` starts have no place in the plan, so the runtime
// serves their waits. The plan lists each range with its event: ranges of
// changes that overlap are one row, and so are edges of neighbouring bits. An
// edge is one of the least significant bit, and a rise and a fall are different
// events, as is the change of a range that also has edges (IEEE 1800-2023
// 9.4.2). Bit 6, which a condition reads when bit 5 falls, has no row, nor has
// bit 7, for which only a process of the plan waits.
// CHECK: llvm.mlir.global internal constant @__talos_aot_watched_ranges_v1(
// CHECK-SAME: {{\[\[}}[[Q:[0-9]+]] : i32, 0 : i32, 0, 6], [[[Q]] : i32, 1 : i32, 1, 2], [[[Q]] : i32, 2 : i32, 1, 1], [[[Q]] : i32, 2 : i32, 5, 1]])

// With --debug-check-wakeups the plan also lists what compiled code writes
// without a report, with the kind of the writer: here the clock, which the clock
// loop writes (2), and the output of `forward`, a store of a signal for which no
// process waits (1). Nothing that the list above has may be in it.
// CHECKED: llvm.mlir.global internal constant @__talos_aot_unreported_writes_v1({{\[\[}}[[CLOCK:[0-9]+]] : i32, 2 : i32], [[[OUTPUT:[0-9]+]] : i32, 1 : i32]])
// CHECKED: llvm.mlir.global internal constant @__talos_aot_watched_ranges_v1(
// CHECKED-NOT: {{\[}}[[CLOCK]] : i32,
// CHECKED-NOT: {{\[}}[[OUTPUT]] : i32,
// CHECKED-SAME: alignment = 8

!ref = !simulation.ref<i1>
!reg = !simulation.ref<i8>
!part = !simulation.ref<i4>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable, native.debug_timing, schedule.native_scheduler = 3 : i32} {
  simulation.design @watched {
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
    simulation.code_unit.decl 8 in 0 fork hierarchy "low"
    simulation.code_unit.decl 9 in 0 fork hierarchy "middle"
    simulation.code_unit.decl 10 in 0 fork hierarchy "rise"
    simulation.code_unit.decl 11 in 0 fork hierarchy "next"
    simulation.code_unit.decl 12 in 0 fork hierarchy "fall"
    simulation.code_unit.decl 13 in 0 fork hierarchy "guarded"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !reg
      %y = simulation.context.storage %ctx[2] : !ref
      %p = simulation.spawn @clock(%ctx, %c) : !simulation.context, !ref -> !simulation.process
      %r = simulation.spawn @writer(%ctx, %c, %q, %y) : !simulation.context, !ref, !reg, !ref -> !simulation.process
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
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^assign : !ref
    ^assign:
      %v = simulation.ref.load %q : !reg -> i8
      %bit = simulation.ref.load %y : !ref -> i1
      %one = arith.constant 1 : i8
      %up = arith.addi %v, %one : i8
      %carry = arith.extui %bit : i1 to i8
      %n = arith.addi %up, %carry : i8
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
      %f8 = simulation.spawn @low(%ctx, %q) : !simulation.context, !reg -> !simulation.process
      %f9 = simulation.spawn @middle(%ctx, %q) : !simulation.context, !reg -> !simulation.process
      %f10 = simulation.spawn @rise(%ctx, %q) : !simulation.context, !reg -> !simulation.process
      %f11 = simulation.spawn @next(%ctx, %q) : !simulation.context, !reg -> !simulation.process
      %f12 = simulation.spawn @fall(%ctx, %q) : !simulation.context, !reg -> !simulation.process
      %f13 = simulation.spawn @guarded(%ctx, %q) : !simulation.context, !reg -> !simulation.process
      %child = simulation.spawn @completed(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @low(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 8 : i64}> {
      cf.br ^wait
    ^wait:
      %s = simulation.ref.extract %q from 0 : !reg -> !part
      simulation.suspend.change %s to ^done : !part
    ^done:
      simulation.return
    }
    simulation.func private @middle(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 9 : i64}> {
      cf.br ^wait
    ^wait:
      %s = simulation.ref.extract %q from 2 : !reg -> !part
      simulation.suspend.change %s to ^done : !part
    ^done:
      simulation.return
    }
    simulation.func private @rise(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 10 : i64}> {
      cf.br ^wait
    ^wait:
      %s = simulation.ref.extract %q from 1 : !reg -> !part
      simulation.suspend.edge posedge %s to ^done : !part
    ^done:
      simulation.return
    }
    simulation.func private @next(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 11 : i64}> {
      cf.br ^wait
    ^wait:
      %s = simulation.ref.extract %q from 2 : !reg -> !ref
      simulation.suspend.edge posedge %s to ^done : !ref
    ^done:
      simulation.return
    }
    simulation.func private @fall(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 12 : i64}> {
      cf.br ^wait
    ^wait:
      %s = simulation.ref.extract %q from 1 : !reg -> !ref
      simulation.suspend.edge negedge %s to ^done : !ref
    ^done:
      simulation.return
    }
    simulation.func private @guarded(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 13 : i32, code_unit_id = 13 : i64}> {
      cf.br ^wait
    ^wait:
      %s = simulation.ref.extract %q from 5 : !reg -> !ref
      %g = simulation.ref.extract %q from 6 : !reg -> !ref
      simulation.suspend.edge_iff negedge %s iff %g to ^done : !ref, !ref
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
