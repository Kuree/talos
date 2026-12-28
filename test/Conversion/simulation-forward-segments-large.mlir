// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-replicate,simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' -o %t.llvm.mlir
// RUN: FileCheck %s --check-prefix=PLAN < %t.llvm.mlir

// test-talos-replicate expands link# into the 69 links that continue step1
// into a 70-member chain (storage 1 ... 70); the checker observes the first.

// PLAN-LABEL: llvm.func @__talos_eval_ranked_group_0(
// PLAN-SAME: schedule.eval.control_flow_dataflow
// PLAN-LABEL: llvm.func @__talos_eval_ranked_group_0.fallback(
// PLAN-SAME: schedule.eval.materialized_group_calls = 56 : i64
// PLAN-SAME: schedule.eval.ranked_members = array<i32: 0, 1, {{.*}}26, 27>
// The two bodies per member leave room for 28 members in the first
// chunk and for promoting 26 of the 27 links between them.
// PLAN-SAME: schedule.eval.ssa_value_ranges = 26 : i64
// PLAN: ^{{bb[0-9]+}}({{.*}}, %[[INPUT:[0-9]+]]: i8):
// PLAN: llvm.add %[[INPUT]], %{{.*}} : i8
// PLAN-LABEL: llvm.func @__talos_eval_ranked_group_1(
// PLAN-SAME: schedule.eval.control_flow_dataflow
// PLAN-LABEL: llvm.func @__talos_eval_ranked_group_1.fallback(
// PLAN-SAME: schedule.eval.ranked_members = array<i32: 28, 29, {{.*}}54, 55>
// PLAN-SAME: schedule.eval.ssa_value_ranges = 27 : i64
// PLAN-NOT: schedule.ready.
// The last chunk crosses the ready-word boundary.
// PLAN-LABEL: llvm.func @__talos_eval_ranked_group_2(
// PLAN-SAME: schedule.eval.ranked_members = array<i32: 56, 57, {{.*}}67, 68>
// PLAN-LABEL: llvm.func @__talos_eval_ranked_group_2.fallback(
// PLAN-SAME: schedule.eval.ssa_value_ranges = 12 : i64
// The sweep calls that chunk from both words.
// PLAN-NOT: .segment(
// PLAN-LABEL: llvm.func @__talos_eval_dispatch_v1.word_0(
// PLAN: llvm.call @__talos_eval_ranked_group_0(
// PLAN: llvm.call @__talos_eval_ranked_group_1(
// PLAN-NOT: llvm.func
// PLAN: llvm.call @__talos_eval_ranked_group_2(
// PLAN-LABEL: llvm.func @__talos_eval_dispatch_v1.word_1(
// PLAN-NOT: @__talos_eval_ranked_group_1(
// PLAN-NOT: llvm.func
// PLAN: llvm.call @__talos_eval_ranked_group_2(

!ref = !simulation.ref<i1>
!logic8 = !simulation.logic<8>
!vref = !simulation.ref<!logic8>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32} {
  simulation.design @forward_chain {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !logic8 design
    simulation.storage.decl 2 in 0 : !logic8 design {test.replicate = 69 : i64, test.replicate_stride = {id = 1 : i64}}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "step1"
    simulation.code_unit.decl 4 in 0 always hierarchy "link#" {test.replicate = 69 : i64, test.replicate_stride = {id = 1 : i64}}
    simulation.code_unit.decl 73 in 0 initial hierarchy "check"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %s1 = simulation.context.storage %ctx[1] : !vref
      %zero = arith.constant false
      simulation.ref.store %zero to %clk : i1, !ref
      %clock = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %in = simulation.context.storage %ctx[1] {test.replicate = 69 : i64, test.replicate_stride = {id = 1 : i64}} : !vref
      %out = simulation.context.storage %ctx[2] {test.replicate = 69 : i64, test.replicate_stride = {id = 1 : i64}} : !vref
      %link = simulation.spawn @"link#"(%ctx, %in, %out) {test.replicate = 69 : i64} : !simulation.context, !vref, !vref -> !simulation.process
      %p1 = simulation.spawn @step1(%ctx, %clk, %s1) : !simulation.context, !ref, !vref -> !simulation.process
      %c = simulation.spawn @check(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 2
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !ref -> i1
      %one = arith.constant true
      %new = arith.xori %old, %one : i1
      simulation.ref.store %new to %clk : i1, !ref
      cf.br ^wait
    }

    simulation.func @step1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %input: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %output: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %input to ^body <{site = #schedule.continuation<id = 2>}> : !ref
    ^body:
      %v = simulation.ref.load %input : !ref -> i1
      %bits = arith.extui %v : i1 to i8
      %wide = simulation.logic.from_bits %bits : i8 -> !logic8
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !logic8
      %next = simulation.logic.binary add %wide, %one : !logic8
      simulation.ref.store %next to %output : !logic8, !vref
      cf.br ^wait
    }
    simulation.func @"link#"(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %input: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %output: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> attributes {test.replicate = 69 : i64, test.replicate_stride = {code_unit_id = 1 : i64, simulation.descriptor_id = 1 : i64}} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %input to ^body : !vref
    ^body:
      %v = simulation.ref.load %input : !vref -> !logic8
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !logic8
      %next = simulation.logic.binary add %v, %one : !logic8
      simulation.ref.store %next to %output : !logic8, !vref
      cf.br ^wait
    }
    simulation.func @check(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 73 : i64}> {
      %output = simulation.context.storage %ctx[2] : !vref
      %delay = simulation.time.constant 3
      simulation.suspend.delay %delay to ^first
    ^first:
      %a = simulation.ref.load %output : !vref -> !logic8
      %fmt = simulation.bytes.constant "chain %0d"
      %channel = arith.constant 1 : i32
      simulation.display %ctx to %channel(%fmt, %a) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !logic8
      %again = simulation.time.constant 2
      simulation.suspend.delay %again to ^done
    ^done:
      %b = simulation.ref.load %output : !vref -> !logic8
      %fmt2 = simulation.bytes.constant "chain %0d"
      %channel2 = arith.constant 1 : i32
      simulation.display %ctx to %channel2(%fmt2, %b) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !logic8
      %zero = arith.constant 0 : i32
      simulation.finish %ctx, %zero
      simulation.return
    }
  }
}
