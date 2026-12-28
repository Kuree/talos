// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),test-talos-nba-influence)' -o /dev/null 2>&1 | FileCheck %s

// The object selects the task that a virtual call runs (IEEE 1800-2023 8.20).
// Copy-in (13.5.1) carries storage 0 to every implementation. One of them
// writes storage 1, which a waiter observes, so storage 0 is in its cone.
// CHECK-LABEL: influence virtual_task
// CHECK-NEXT: storage 0 observed=1 unread=0
// CHECK-NEXT: storage 1 observed=1
// CHECK-NEXT: storage 2 observed=0 unread=1

!ctx = !simulation.context
!base = !simulation.class_handle<@Base>
!left = !simulation.class_handle<@Left>
!ref = !simulation.ref<i1>
module {
  simulation.design @virtual_task {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design {test.observer}
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "caller"
    simulation.code_unit.decl 2 in 0 task hierarchy "base_task"
    simulation.code_unit.decl 3 in 0 task hierarchy "left_task"
    simulation.class.decl @Base id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.decl @Left id 2 extends @Base <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.method @Base_t of @Base slot 0 signature_id 7 implemented_by @base_task : (!ctx, !base, i1) -> () <{is_final = false, is_pure = false, is_static = false, is_task = true, is_virtual = true}>
    simulation.class.method @Left_t of @Left slot 0 signature_id 7 implemented_by @left_task : (!ctx, !left, i1) -> () <{is_final = false, is_pure = false, is_static = false, is_task = true, is_virtual = true}>
    simulation.func @caller(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %source = simulation.context.storage %ctx[0] : !ref
      %value = simulation.ref.load %source : !ref -> i1
      %object = simulation.class.alloc %ctx : !ctx -> !base
      simulation.class.virtual_task_call %object[@Base_t] slot 0 signature_id 7(%value) arguments 1 to ^done : (!base, i1) -> ()
    ^done:
      simulation.return
    }
    simulation.func private @base_task(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %this: !base {simulation.capture_kind = 1 : i32}, %value: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 2 : i64}> {
      simulation.return
    }
    simulation.func private @left_task(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %this: !left {simulation.capture_kind = 1 : i32}, %value: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      %guard = simulation.context.storage %ctx[1] : !ref
      simulation.ref.store %value to %guard : i1, !ref
      simulation.return
    }
  }
}
