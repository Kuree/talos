// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-instrument-reference-lifetimes)))' | FileCheck %s
// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null

// Task calls that resume in one block share its continuation ID, as a virtual
// call and the direct call that replaces it for a receiver that is not null do.
// A variable the calls pass by reference and nothing uses afterwards is
// released on each resumption, in a block of its own. One call keeps the ID;
// the other gets another one, as an ID names a single resume block.

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @shared_site {
    simulation.scope.decl 0 hierarchy "top" debug "top"
    simulation.code_unit.decl 1 in 0 task hierarchy "top.first" debug "first" <{internal}>
    simulation.code_unit.decl 2 in 0 task hierarchy "top.second" debug "second" <{internal}>
    simulation.code_unit.decl 3 in 0 task hierarchy "top.caller" debug "caller" <{internal}>

    simulation.func private @first(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %variable: !simulation.ref<i32> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      simulation.suspend.change %variable to ^resumed : !simulation.ref<i32>
    ^resumed:
      simulation.return
    }

    simulation.func private @second(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %variable: !simulation.ref<i32> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 2 : i64}> {
      simulation.suspend.change %variable to ^resumed : !simulation.ref<i32>
    ^resumed:
      simulation.return
    }

    simulation.func private @caller(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %choice: i1 {simulation.capture_kind = 1 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      %zero = arith.constant 0 : i32
      %variable = simulation.ref.alloc %zero : i32 -> !simulation.ref<i32>
      cf.cond_br %choice, ^one, ^other
    ^one:
      simulation.task.call @first(%ctx, %variable) arguments 2 to ^after
        <{site = #schedule.continuation<id = 8>}> :
        !simulation.context, !simulation.ref<i32>
    ^other:
      simulation.task.call @second(%ctx, %variable) arguments 2 to ^after
        <{site = #schedule.continuation<id = 8>}> :
        !simulation.context, !simulation.ref<i32>
    ^after:
      simulation.return
    }
  }
}

// CHECK-LABEL: simulation.func private @caller(
// CHECK: simulation.task.call @first(%arg0, %[[VARIABLE:.*]], %[[VARIABLE]]) arguments 2 to ^[[ONE:bb[0-9]+]] <{site = #schedule.continuation<id = 8>}>
// CHECK: simulation.task.call @second(%arg0, %[[VARIABLE]], %[[VARIABLE]]) arguments 2 to ^[[OTHER:bb[0-9]+]] :
// CHECK: ^[[OTHER]](%[[RELEASED_OTHER:.*]]: !simulation.ref<i32>):
// CHECK-NEXT: simulation.ref.release_owner %[[RELEASED_OTHER]]
// CHECK: ^[[ONE]](%[[RELEASED:.*]]: !simulation.ref<i32>):
// CHECK-NEXT: simulation.ref.release_owner %[[RELEASED]]
