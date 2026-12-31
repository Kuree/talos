// RUN: talos-opt %s --test-talos-simulation-to-native -o %t.mlir 2> %t.trace
// RUN: FileCheck %s --check-prefix=TRACE < %t.trace
// RUN: FileCheck %s < %t.mlir

// When the LLVM-level eval eligibility proof declines a fully-eligible design
// (here a helper subroutine writing a signal with an active-self-suppressed
// wait), the compiler falls back to the legacy AOT scheduler. Actors that
// started-owner admission had marked before the decline must not remain
// virtual/bytecode-only owners: they must keep their native executors so the
// legacy scheduler runs them in native code (IEEE 1800-2023 4.9.1, 9.2).
// TRACE: talos started owners: admitted=3 time_zero=1
// TRACE: eval LLVM rejection: unowned active-self transition
// TRACE: generated eval disabled: LLVM eligibility proof
// TRACE: talos virtual owners without native bodies: 0
// CHECK-NOT: @comb.__talos_start
// CHECK-NOT: @writer.__talos_start
// CHECK-NOT: @watch.__talos_start
// CHECK-LABEL: llvm.mlir.global external constant @comb.__talos_process_descriptor(
// CHECK: llvm.insertvalue %{{.*}}, %{{.*}}[2] : !llvm.struct<(struct<
// CHECK-NEXT: %[[TIERS:.*]] = llvm.mlir.constant(3 : i32) : i32
// CHECK-NEXT: llvm.insertvalue %[[TIERS]], %{{.*}}[3]
// CHECK: llvm.mlir.addressof @talos_rt_v1_table_process_execute
// CHECK: llvm.mlir.addressof @comb.__talos_table.plan
// CHECK-LABEL: llvm.func @comb.__talos_table_body(

!i1ref = !simulation.ref<i1>
!i8ref = !simulation.ref<i8>

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32, native.debug_timing} {
  simulation.design @declined_eval {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "declined_eval.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "declined_eval.stim"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "declined_eval.writer"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "declined_eval.comb"
    simulation.code_unit.decl 5 in 0 always hierarchy "declined_eval.watch"
    simulation.code_unit.decl 6 in 0 function hierarchy "declined_eval.write_sig"
    simulation.func private @write_sig(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %val: i8 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %sig = simulation.context.storage %ctx[1] : !i8ref
      simulation.ref.store %val to %sig : i8, !i8ref
      simulation.return
    }
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !i1ref
      %sig = simulation.context.storage %ctx[1] : !i8ref
      %out = simulation.context.storage %ctx[2] : !i8ref
      %zero = arith.constant false
      simulation.ref.store %zero to %clk : i1, !i1ref
      %p0 = simulation.spawn @stim(%ctx, %clk, %out) : !simulation.context, !i1ref, !i8ref -> !simulation.process
      %p1 = simulation.spawn @writer(%ctx, %clk) : !simulation.context, !i1ref -> !simulation.process
      %p2 = simulation.spawn @comb(%ctx, %sig, %out) : !simulation.context, !i8ref, !i8ref -> !simulation.process
      %p3 = simulation.spawn @watch(%ctx, %sig, %out) : !simulation.context, !i8ref, !i8ref -> !simulation.process
      simulation.return
    }
    simulation.func @stim(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !i1ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %out: !i8ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %d = simulation.time.constant 4
      simulation.suspend.delay %d to ^s1 <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^s1:
      %one = arith.constant true
      simulation.ref.store %one to %clk : i1, !i1ref
      simulation.suspend.delay %d to ^s2 <{site = #schedule.continuation<id = 2>, timing = #schedule.timing_site<id = 1, kind = calendar>}>
    ^s2:
      %r = simulation.ref.load %out : !i8ref -> i8
      %code = arith.extui %r : i8 to i32
      simulation.finish %ctx, %code
      simulation.return
    }
    simulation.func @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !i1ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{site = #schedule.continuation<id = 3>}> : !i1ref
    ^body:
      %v = arith.constant 5 : i8
      simulation.call @write_sig(%ctx, %v) : (!simulation.context, i8) -> ()
      cf.br ^wait
    }
    simulation.func @comb(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %sig: !i8ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %out: !i8ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      cf.br ^body
    ^wait:
      simulation.suspend.change %sig to ^body <{site = #schedule.continuation<id = 4>}> : !i8ref
    ^body:
      %v = simulation.ref.load %sig : !i8ref -> i8
      %one = arith.constant 1 : i8
      %next = arith.addi %v, %one : i8
      simulation.ref.store %next to %out : i8, !i8ref
      cf.br ^wait
    }
    simulation.func @watch(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %sig: !i8ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %out: !i8ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %sig to ^body <{site = #schedule.continuation<id = 5>}> {schedule.procedural_event_wait} : !i8ref
    ^body:
      %v = simulation.ref.load %sig : !i8ref -> i8
      simulation.ref.store %v to %out : i8, !i8ref
      cf.br ^wait
    }
  }
}
