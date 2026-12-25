// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// The call of a class method is a call (IEEE 1800-2023 8.6): the process that
// makes it writes what the method and the functions that it calls write. The
// runtime copies only the variables that a process is known to write to the
// state that VPI reads (38.15). A reference argument stands for the variable
// that the call passes (13.5.2).

module {
  simulation.design @method_call {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "initial"
    simulation.code_unit.decl 10 in 0 function hierarchy "method"
    simulation.code_unit.decl 11 in 0 function hierarchy "helper"
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.direct"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.nested"
    simulation.storage.decl 2 in 0 : i32 design hierarchy "top.passed"
    simulation.class.decl @Node id 1 <{
      is_abstract = false, is_final = false, is_interface = false
    }>

    // CHECK: simulation.func private @initial(
    // CHECK-SAME: effect_summary = [
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: #schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 2,
    // CHECK-SAME: entry_kind = 1
    simulation.func private @initial(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %passed = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %node = simulation.class.alloc %ctx :
          !simulation.context -> !simulation.class_handle<@Node>
      simulation.class.direct_call @method %node(%passed) :
          (!simulation.class_handle<@Node>, !simulation.ref<i32>) -> ()
      simulation.return
    }

    simulation.func private @method(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@Node>
            {simulation.capture_kind = 1 : i32},
        %formal: !simulation.ref<i32> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 10 : i64, entry_kind = 8 : i32}> {
      %direct = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %one = arith.constant 1 : i32
      simulation.ref.store %one to %direct : i32, !simulation.ref<i32>
      simulation.ref.store %one to %formal : i32, !simulation.ref<i32>
      simulation.call @helper(%ctx) : (!simulation.context) -> ()
      simulation.return
    }

    simulation.func private @helper(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 11 : i64, entry_kind = 8 : i32}> {
      %nested = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %two = arith.constant 2 : i32
      simulation.ref.store %two to %nested : i32, !simulation.ref<i32>
      simulation.return
    }

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %initial = simulation.spawn @initial(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }
  }
}
