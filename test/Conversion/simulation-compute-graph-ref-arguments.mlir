// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// An access through a formal passed by reference is one of the actual at the
// time of the access (IEEE 1800-2023 13.5.2). The process that makes the call
// reads and writes the variables that it passes, also through a second call
// and for a part of a variable. A variable that is private to the process adds
// nothing (6.21).

module {
  simulation.design @ref_arguments {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "initial"
    simulation.code_unit.decl 3 in 0 initial hierarchy "private"
    simulation.code_unit.decl 10 in 0 function hierarchy "read"
    simulation.code_unit.decl 11 in 0 function hierarchy "write"
    simulation.code_unit.decl 12 in 0 function hierarchy "forward"
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.read"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.written"
    simulation.storage.decl 2 in 0 : i32 design hierarchy "top.nested"
    simulation.storage.decl 3 in 0 : i32 design hierarchy "top.part"

    // CHECK: simulation.func private @initial(
    // CHECK-SAME: effect_summary = [
    // CHECK-SAME: #schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 32,
    // CHECK-SAME: #schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 32,
    // CHECK-SAME: #schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 2, formal = 0, low = 0, width = 32,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 32,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 3, formal = 0, low = 8, width = 8,
    // CHECK-SAME: entry_kind = 1
    simulation.func private @initial(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %s0 = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %s1 = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %s2 = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %s3 = simulation.context.storage %ctx[3] : !simulation.ref<i32>
      %part = simulation.ref.extract %s3 from 8 : !simulation.ref<i32> -> !simulation.ref<i8>
      %a0 = simulation.argument_ref.from_ref %s0 : !simulation.ref<i32> -> !simulation.argument_ref<i32>
      %a1 = simulation.argument_ref.from_ref %s1 : !simulation.ref<i32> -> !simulation.argument_ref<i32>
      %a2 = simulation.argument_ref.from_ref %s2 : !simulation.ref<i32> -> !simulation.argument_ref<i32>
      %a3 = simulation.argument_ref.from_ref %part : !simulation.ref<i8> -> !simulation.argument_ref<i8>
      %r0 = simulation.call @read(%ctx, %a0) : (!simulation.context, !simulation.argument_ref<i32>) -> i32
      %r2 = simulation.call @forward(%ctx, %a2, %a3) : (!simulation.context, !simulation.argument_ref<i32>, !simulation.argument_ref<i8>) -> i32
      simulation.argument_ref.store %r2 to %a1 : i32, !simulation.argument_ref<i32>
      simulation.return
    }

    // CHECK: simulation.func private @private(
    // CHECK-SAME: effect_summary = [], entry_kind = 1
    simulation.func private @private(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %zero = arith.constant 0 : i32
      %zero8 = arith.constant 0 : i8
      %cell = simulation.ref.alloc %zero : i32 -> !simulation.ref<i32>
      %cell8 = simulation.ref.alloc %zero8 : i8 -> !simulation.ref<i8>
      %a = simulation.argument_ref.from_ref %cell : !simulation.ref<i32> -> !simulation.argument_ref<i32>
      %a8 = simulation.argument_ref.from_ref %cell8 : !simulation.ref<i8> -> !simulation.argument_ref<i8>
      %r = simulation.call @forward(%ctx, %a, %a8) : (!simulation.context, !simulation.argument_ref<i32>, !simulation.argument_ref<i8>) -> i32
      simulation.return
    }

    // CHECK: simulation.func private @read(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = formal, descriptor = 0, formal = 1, low = 0, width = 32, dynamic = false, deferred = false, trigger = none>]
    simulation.func private @read(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: !simulation.argument_ref<i32> {simulation.capture_kind = 1 : i32})
        -> i32 <{code_unit_id = 10 : i64, entry_kind = 8 : i32}> {
      %result = simulation.argument_ref.load %value : !simulation.argument_ref<i32> -> i32
      simulation.return %result : i32
    }

    // CHECK: simulation.func private @write(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = formal, descriptor = 0, formal = 1, low = 0, width = 8, dynamic = false, deferred = false, trigger = none>,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = formal, descriptor = 0, formal = 1, low = 0, width = 8, dynamic = false, deferred = false, trigger = none>]
    simulation.func private @write(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 11 : i64, entry_kind = 8 : i32}> {
      %one = arith.constant 1 : i8
      simulation.argument_ref.store %one to %value : i8, !simulation.argument_ref<i8>
      simulation.return
    }

    simulation.func private @forward(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %in: !simulation.argument_ref<i32> {simulation.capture_kind = 1 : i32},
        %out: !simulation.argument_ref<i8> {simulation.capture_kind = 1 : i32})
        -> i32 <{code_unit_id = 12 : i64, entry_kind = 8 : i32}> {
      %result = simulation.call @read(%ctx, %in) : (!simulation.context, !simulation.argument_ref<i32>) -> i32
      simulation.call @write(%ctx, %out) : (!simulation.context, !simulation.argument_ref<i8>) -> ()
      simulation.return %result : i32
    }

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %initial = simulation.spawn @initial(%ctx) : !simulation.context -> !simulation.process
      %private = simulation.spawn @private(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
  }
}
