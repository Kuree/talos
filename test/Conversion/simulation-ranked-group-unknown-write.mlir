// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' -o %t.mlir 2>&1 | FileCheck %s --check-prefix=TRACE
// RUN: FileCheck %s < %t.mlir
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.check_wakeups}"},simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// A chain of continuous assignments is one group with one test of X and Z at
// its entry. The second one divides 9 by a known value and gives X where that
// is 0 (IEEE 1800-2023 11.4.3). The third reads the quotient, so it is left
// out of that group: its own test runs after the division.
// TRACE: talos group proof cuts: 1
// TRACE: talos ranked groups: candidates=3 groups=2

// The notes of --debug-check-wakeups write no signal and cut no group.
// CHECK-DAG: llvm.func @__talos_eval_ranked_group_0({{.*}}schedule.eval.control_flow_dataflow{{.*}}schedule.eval.ranked_members = array<i32: 1, 2>
// CHECK-DAG: llvm.func @__talos_eval_ranked_group_1({{.*}}schedule.eval.ranked_members = array<i32: 3>

!ref = !simulation.ref<i1>
!word = !simulation.logic<8>
!vref = !simulation.ref<!word>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32, schedule.native.max_inline_ops = 50000 : i64, native.debug_timing} {
  simulation.design @forward_chain {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 2 in 0 : !word design
    simulation.storage.decl 3 in 0 : !word design
    simulation.storage.decl 4 in 0 : !word design
    simulation.storage.decl 5 in 0 : !word design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "step1"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "link0"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "link1"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "link2"
    simulation.code_unit.decl 20 in 0 initial hierarchy "check"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %s1 = simulation.context.storage %ctx[2] : !vref
      %zero = arith.constant false
      simulation.ref.store %zero to %clk : i1, !ref
      %initial = simulation.logic.constant 0 : i8, 0 : i8 : !word
      simulation.ref.store %initial to %s1 : !word, !vref
      %counter = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %n0 = arith.constant 0 : i8
      simulation.ref.store %n0 to %counter : i8, !simulation.ref<i8>
      %clock = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %in0 = simulation.context.storage %ctx[2] : !vref
      %out0 = simulation.context.storage %ctx[3] : !vref
      %link0 = simulation.spawn @link0(%ctx, %in0, %out0) : !simulation.context, !vref, !vref -> !simulation.process
      %in1 = simulation.context.storage %ctx[3] : !vref
      %out1 = simulation.context.storage %ctx[4] : !vref
      %link1 = simulation.spawn @link1(%ctx, %in1, %out1) : !simulation.context, !vref, !vref -> !simulation.process
      %in2 = simulation.context.storage %ctx[4] : !vref
      %out2 = simulation.context.storage %ctx[5] : !vref
      %link2 = simulation.spawn @link2(%ctx, %in2, %out2) : !simulation.context, !vref, !vref -> !simulation.process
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

    simulation.func @step1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %input: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %output: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %input to ^body <{site = #schedule.continuation<id = 2>}> : !ref
    ^body:
      %counter = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %n = simulation.ref.load %counter : !simulation.ref<i8> -> i8
      %one = arith.constant 1 : i8
      %nextn = arith.addi %n, %one : i8
      simulation.ref.store %nextn to %counter : i8, !simulation.ref<i8>
      %twice = arith.addi %nextn, %nextn : i8
      %bits = simulation.logic.from_bits %twice : i8 -> !word
      simulation.ref.store %bits to %output : !word, !vref
      %fmt = simulation.bytes.constant "driver %0b"
      %channel = arith.constant 1 : i32
      simulation.display %ctx to %channel(%fmt, %bits) newline = true radix = <binary> flags = [0, 0] : !simulation.bytes, !word
      cf.br ^wait
    }
    simulation.func @link0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %input: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %output: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      cf.br ^body
    ^wait:
      simulation.suspend.change %input to ^body : !vref
    ^body:
      %v = simulation.ref.load %input : !vref -> !word
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !word
      %next = simulation.logic.binary add %v, %one : !word
      simulation.ref.store %next to %output : !word, !vref
      cf.br ^wait
    }
    simulation.func @link1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %input: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %output: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      cf.br ^body
    ^wait:
      simulation.suspend.change %input to ^body : !vref
    ^body:
      %v = simulation.ref.load %input : !vref -> !word
      %nine = simulation.logic.constant 9 : i8, 0 : i8 : !word
      %next = simulation.logic.binary udiv %nine, %v : !word
      simulation.ref.store %next to %output : !word, !vref
      cf.br ^wait
    }
    simulation.func @link2(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %input: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, %output: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}) <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> {
      cf.br ^body
    ^wait:
      simulation.suspend.change %input to ^body : !vref
    ^body:
      %v = simulation.ref.load %input : !vref -> !word
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !word
      %next = simulation.logic.binary add %v, %one : !word
      simulation.ref.store %next to %output : !word, !vref
      cf.br ^wait
    }
    simulation.func @check(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 20 : i64}> {
      %output = simulation.context.storage %ctx[5] : !vref
      %delay = simulation.time.constant 9
      simulation.suspend.delay %delay to ^stop
    ^stop:
      %value0 = simulation.ref.load %output : !vref -> !word
      %fmt0 = simulation.bytes.constant "chain %0d"
      %channel0 = arith.constant 1 : i32
      simulation.display %ctx to %channel0(%fmt0, %value0) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !word
      %done = arith.constant 0 : i32
      simulation.finish %ctx, %done
      simulation.return
    }
  }
}
