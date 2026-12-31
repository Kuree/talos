// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// The object selects the method that a virtual call runs (IEEE 1800-2023 8.20,
// 8.22). So the process that makes the call reads and writes what any of the
// implementations does that an object of the static class, or of a class
// derived from it, can select. A reference argument stands for the variable
// that this call passes (13.5.2).

!ctx = !simulation.context
!base = !simulation.class_handle<@Base>
!left = !simulation.class_handle<@Left>
!right = !simulation.class_handle<@Right>
!open = !simulation.class_handle<@Open>
!arg = !simulation.argument_ref<i32>
module {
  simulation.design @virtual_calls {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "any"
    simulation.code_unit.decl 3 in 0 initial hierarchy "derived"
    simulation.code_unit.decl 4 in 0 initial hierarchy "unknown"
    simulation.code_unit.decl 5 in 0 initial hierarchy "recursive"
    simulation.code_unit.decl 10 in 0 function hierarchy "base_method"
    simulation.code_unit.decl 11 in 0 function hierarchy "left_method"
    simulation.code_unit.decl 12 in 0 function hierarchy "right_method"
    simulation.code_unit.decl 13 in 0 function hierarchy "open_method"
    simulation.code_unit.decl 14 in 0 function hierarchy "base_nested"
    simulation.code_unit.decl 15 in 0 function hierarchy "left_nested"
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.passed"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.left"
    simulation.storage.decl 2 in 0 : i32 design hierarchy "top.right"
    simulation.storage.decl 3 in 0 : i32 design hierarchy "top.other"
    simulation.storage.decl 4 in 0 : i32 design hierarchy "top.deep"
    simulation.class.decl @Base id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.decl @Left id 2 extends @Base <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.decl @Right id 3 extends @Base <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.decl @Open id 4 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.method @Base_m of @Base slot 0 signature_id 7 implemented_by @base_method : (!ctx, !base, !arg) -> () <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.class.method @Left_m of @Left slot 0 signature_id 7 implemented_by @left_method : (!ctx, !left, !arg) -> () <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.class.method @Right_m of @Right slot 0 signature_id 7 implemented_by @right_method : (!ctx, !right, !arg) -> () <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.class.method @Open_m of @Open slot 0 signature_id 8 implemented_by @open_method : (!ctx, !open) -> () <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.class.method @Base_n of @Base slot 1 signature_id 9 implemented_by @base_nested : (!ctx, !base, !arg) -> () <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.class.method @Left_n of @Left slot 1 signature_id 9 implemented_by @left_nested : (!ctx, !left, !arg) -> () <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>

    // The left method writes its argument, and the right one reads it. Each
    // call passes another variable.
    // CHECK: simulation.func private @any(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: #schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 2,
    // CHECK-SAME: #schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 3,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 3,
    // CHECK-NOT: #schedule.effect<
    // CHECK-SAME: entry_kind = 1
    simulation.func private @any(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %s0 = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %s3 = simulation.context.storage %ctx[3] : !simulation.ref<i32>
      %a0 = simulation.argument_ref.from_ref %s0 : !simulation.ref<i32> -> !arg
      %a3 = simulation.argument_ref.from_ref %s3 : !simulation.ref<i32> -> !arg
      %object = simulation.class.alloc %ctx : !ctx -> !base
      simulation.class.virtual_call %object[@Base_m] slot 0 signature_id 7(%a0) : (!base, !arg) -> ()
      simulation.class.virtual_call %object[@Base_m] slot 0 signature_id 7(%a3) : (!base, !arg) -> ()
      simulation.return
    }

    // A handle of a derived class cannot select the method of a sibling.
    // CHECK: simulation.func private @derived(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 1,
    // CHECK-NOT: #schedule.effect<
    // CHECK-SAME: entry_kind = 1
    simulation.func private @derived(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %s0 = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %a0 = simulation.argument_ref.from_ref %s0 : !simulation.ref<i32> -> !arg
      %object = simulation.class.alloc %ctx : !ctx -> !left
      simulation.class.virtual_call %object[@Left_m] slot 0 signature_id 7(%a0) : (!left, !arg) -> ()
      simulation.return
    }

    // An implementation without a body may do anything.
    // CHECK: simulation.func private @unknown(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = unknown, target = unknown,
    // CHECK-SAME: #schedule.effect<effect = write, resource = unknown, target = unknown,
    // CHECK-SAME: entry_kind = 1
    simulation.func private @unknown(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      %object = simulation.class.alloc %ctx : !ctx -> !open
      simulation.class.virtual_call %object[@Open_m] slot 0 signature_id 8() : (!open) -> ()
      simulation.return
    }

    // Methods that call each other do what any of them does. The argument of
    // the innermost call is still the variable that the process passes.
    // CHECK: simulation.func private @recursive(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 3,
    // CHECK-SAME: #schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 4,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 3,
    // CHECK-NOT: #schedule.effect<
    // CHECK-SAME: entry_kind = 1
    simulation.func private @recursive(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5 : i64, entry_kind = 1 : i32}> {
      %s3 = simulation.context.storage %ctx[3] : !simulation.ref<i32>
      %a3 = simulation.argument_ref.from_ref %s3 : !simulation.ref<i32> -> !arg
      %object = simulation.class.alloc %ctx : !ctx -> !base
      simulation.class.virtual_call %object[@Base_n] slot 1 signature_id 9(%a3) : (!base, !arg) -> ()
      simulation.return
    }

    simulation.func private @base_method(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %this: !base {simulation.capture_kind = 1 : i32}, %value: !arg {simulation.capture_kind = 1 : i32}) <{code_unit_id = 10 : i64, entry_kind = 8 : i32}> {
      simulation.return
    }

    simulation.func private @left_method(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %this: !left {simulation.capture_kind = 1 : i32}, %value: !arg {simulation.capture_kind = 1 : i32}) <{code_unit_id = 11 : i64, entry_kind = 8 : i32}> {
      %s1 = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %one = arith.constant 1 : i32
      simulation.ref.store %one to %s1 : i32, !simulation.ref<i32>
      simulation.argument_ref.store %one to %value : i32, !arg
      simulation.return
    }

    simulation.func private @right_method(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %this: !right {simulation.capture_kind = 1 : i32}, %value: !arg {simulation.capture_kind = 1 : i32}) <{code_unit_id = 12 : i64, entry_kind = 8 : i32}> {
      %s2 = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %a = simulation.ref.load %s2 : !simulation.ref<i32> -> i32
      %b = simulation.argument_ref.load %value : !arg -> i32
      simulation.return
    }

    simulation.func private @open_method(!ctx {simulation.capture_kind = 0 : i32}, !open {simulation.capture_kind = 1 : i32}) <{code_unit_id = 13 : i64, entry_kind = 8 : i32}>

    // CHECK: simulation.func private @base_nested(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 4,
    // CHECK-SAME: #schedule.effect<effect = read, resource = storage, target = formal, descriptor = 0, formal = 2,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = formal, descriptor = 0, formal = 2,
    // CHECK-NOT: #schedule.effect<
    // CHECK-SAME: entry_kind = 8
    simulation.func private @base_nested(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %this: !base {simulation.capture_kind = 1 : i32}, %value: !arg {simulation.capture_kind = 1 : i32}) <{code_unit_id = 14 : i64, entry_kind = 8 : i32}> {
      %s4 = simulation.context.storage %ctx[4] : !simulation.ref<i32>
      %again = simulation.ref.load %s4 : !simulation.ref<i32> -> i32
      %zero = arith.constant 0 : i32
      %stop = arith.cmpi eq, %again, %zero : i32
      cf.cond_br %stop, ^done, ^call
    ^call:
      simulation.class.virtual_call %this[@Base_n] slot 1 signature_id 9(%value) : (!base, !arg) -> ()
      cf.br ^done
    ^done:
      simulation.return
    }

    simulation.func private @left_nested(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %this: !left {simulation.capture_kind = 1 : i32}, %value: !arg {simulation.capture_kind = 1 : i32}) <{code_unit_id = 15 : i64, entry_kind = 8 : i32}> {
      %one = arith.constant 1 : i32
      simulation.argument_ref.store %one to %value : i32, !arg
      simulation.return
    }

    simulation.func @__talos_root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p0 = simulation.spawn @any(%ctx) : !ctx -> !simulation.process
      %p1 = simulation.spawn @derived(%ctx) : !ctx -> !simulation.process
      %p2 = simulation.spawn @unknown(%ctx) : !ctx -> !simulation.process
      %p3 = simulation.spawn @recursive(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
  }
}
