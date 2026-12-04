// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --implicit-check-not='llvm.func internal @__talos_private_queue_'
// RUN: talos-opt %s --mlir-disable-threading --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --implicit-check-not='llvm.func internal @__talos_private_queue_'

// The helper order follows the first access in module, block and
// operation order. Size uses the same helper for every representation.
// In @run0, the append block dominates the textually earlier access block.
// CHECK: llvm.func internal @__talos_private_queue_size_0_two(
// CHECK: llvm.func internal @__talos_private_queue_read_2_four(
// CHECK: llvm.func internal @__talos_private_queue_pop_2_four(
// CHECK: llvm.func internal @__talos_private_queue_append_2_four(
// CHECK: llvm.func internal @__talos_private_queue_append_1_two(
// CHECK: llvm.func internal @__talos_private_queue_read_1_two(
// CHECK: llvm.func internal @__talos_private_queue_pop_1_two(
// CHECK: llvm.func internal @__talos_private_queue_append_2_two(
// CHECK: llvm.func internal @__talos_private_queue_read_2_two(
// CHECK: llvm.func internal @__talos_private_queue_pop_2_two(
// CHECK: llvm.func internal @__talos_private_queue_append_1_four(
// CHECK: llvm.func internal @__talos_private_queue_read_1_four(
// CHECK: llvm.func internal @__talos_private_queue_pop_1_four(

!ctx = !simulation.context
!q0 = !simulation.queue<!simulation.logic<16>, 0>
!q1 = !simulation.queue<i8, 0>
!q2 = !simulation.queue<i16, 0>
!q3 = !simulation.queue<!simulation.logic<8>, 0>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable} {
  simulation.design @queue_helpers {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q0 design
    simulation.storage.decl 1 in 0 : !q1 design
    simulation.storage.decl 2 in 0 : !q2 design
    simulation.storage.decl 3 in 0 : !q3 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "run0"
    simulation.code_unit.decl 3 in 0 initial hierarchy "run1"
    simulation.code_unit.decl 4 in 0 initial hierarchy "run2"
    simulation.code_unit.decl 5 in 0 initial hierarchy "run3"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @run0(%ctx) : !ctx -> !simulation.process
      %p1 = simulation.spawn @run1(%ctx) : !ctx -> !simulation.process
      %p2 = simulation.spawn @run2(%ctx) : !ctx -> !simulation.process
      %p3 = simulation.spawn @run3(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func private @run0(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<!q0>
      %zero = arith.constant 0 : i64
      %new = simulation.container.create %zero <{
        alignment = 1 : i64, bit_width = 16 : i64, bound = -1 : i64,
        container_kind = #simulation.container_kind<queue>,
        element_flags = #simulation.element_flags<four_state>,
        element_kind = #simulation.element_kind<logic>, trace_kinds = array<i32>,
        trace_offsets = array<i64>, type_id = 30 : i64, value_size = 2 : i64
      }> : (i64) -> !q0
      simulation.ref.store %new to %ref : !q0, !simulation.ref<!q0>
      %q = simulation.ref.load %ref : !simulation.ref<!q0> -> !q0
      %value = simulation.logic.constant 1 : i16, 1 : i16 : !simulation.logic<16>
      cf.br ^append
    ^access:
      %size = simulation.container.size %q : (!q0) -> i64
      %read = simulation.container.read %q, %zero : (!q0, i64) -> !simulation.logic<16>
      %pop = simulation.queue.pop %q[%zero] : !q0 -> !simulation.logic<16>
      simulation.return
    ^append:
      simulation.queue.push_back %value into %q : !q0, !simulation.logic<16>
      simulation.queue.push_back %value into %q : !q0, !simulation.logic<16>
      cf.br ^access
    }
    simulation.func private @run1(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %ref = simulation.context.storage %ctx[1] : !simulation.ref<!q1>
      %zero = arith.constant 0 : i64
      %new = simulation.container.create %zero <{
        alignment = 1 : i64, bit_width = 8 : i64, bound = -1 : i64,
        container_kind = #simulation.container_kind<queue>,
        element_flags = #simulation.element_flags<none>,
        element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>,
        trace_offsets = array<i64>, type_id = 31 : i64, value_size = 1 : i64
      }> : (i64) -> !q1
      simulation.ref.store %new to %ref : !q1, !simulation.ref<!q1>
      %q = simulation.ref.load %ref : !simulation.ref<!q1> -> !q1
      %value = arith.constant 1 : i8
      simulation.queue.push_back %value into %q : !q1, i8
      %size = simulation.container.size %q : (!q1) -> i64
      %read = simulation.container.read %q, %zero : (!q1, i64) -> i8
      %pop = simulation.queue.pop %q[%zero] : !q1 -> i8
      simulation.return
    }
    simulation.func private @run2(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %ref = simulation.context.storage %ctx[2] : !simulation.ref<!q2>
      %zero = arith.constant 0 : i64
      %new = simulation.container.create %zero <{
        alignment = 1 : i64, bit_width = 16 : i64, bound = -1 : i64,
        container_kind = #simulation.container_kind<queue>,
        element_flags = #simulation.element_flags<none>,
        element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>,
        trace_offsets = array<i64>, type_id = 32 : i64, value_size = 2 : i64
      }> : (i64) -> !q2
      simulation.ref.store %new to %ref : !q2, !simulation.ref<!q2>
      %q = simulation.ref.load %ref : !simulation.ref<!q2> -> !q2
      %value = arith.constant 1 : i16
      simulation.queue.push_back %value into %q : !q2, i16
      %size = simulation.container.size %q : (!q2) -> i64
      %read = simulation.container.read %q, %zero : (!q2, i64) -> i16
      %pop = simulation.queue.pop %q[%zero] : !q2 -> i16
      simulation.return
    }
    simulation.func private @run3(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %ref = simulation.context.storage %ctx[3] : !simulation.ref<!q3>
      %zero = arith.constant 0 : i64
      %new = simulation.container.create %zero <{
        alignment = 1 : i64, bit_width = 8 : i64, bound = -1 : i64,
        container_kind = #simulation.container_kind<queue>,
        element_flags = #simulation.element_flags<four_state>,
        element_kind = #simulation.element_kind<logic>, trace_kinds = array<i32>,
        trace_offsets = array<i64>, type_id = 33 : i64, value_size = 1 : i64
      }> : (i64) -> !q3
      simulation.ref.store %new to %ref : !q3, !simulation.ref<!q3>
      %q = simulation.ref.load %ref : !simulation.ref<!q3> -> !q3
      %value = simulation.logic.constant 1 : i8, 1 : i8 : !simulation.logic<8>
      simulation.queue.push_back %value into %q : !q3, !simulation.logic<8>
      %size = simulation.container.size %q : (!q3) -> i64
      %read = simulation.container.read %q, %zero : (!q3, i64) -> !simulation.logic<8>
      %pop = simulation.queue.pop %q[%zero] : !q3 -> !simulation.logic<8>
      simulation.return
    }
  }
}
