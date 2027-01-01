// RUN: talos-opt %s -o /dev/null \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-native-aot-analysis)' \
// RUN:   2>&1 | FileCheck %s

// A slotted actor with an uncertified bytecode fragment moves to a runtime
// checkpoint, marking every owned block as bytecode. Its reason must appear
// once in the sorted reason list rather than once per block at the end.
// CHECK: native-aot eligible=true fully=false
// CHECK: actor 0 @root
// CHECK-NEXT: actor 1 @slotted
// CHECK: bytecode @slotted bb0
// CHECK-NEXT: bytecode @slotted bb1
// CHECK-NEXT: bytecode @slotted bb2
// CHECK-NEXT: reason bytecode fragment in a slotted actor
// CHECK-NEXT: reason dynamic spawn multiplicity
// CHECK-NEXT: reason task, await, or join control is present
// CHECK-NOT: reason bytecode fragment in a slotted actor
// CHECK-NEXT: checkpoint @slotted cause=dynamic spawn multiplicity

module {
  simulation.design @slotted_checkpoint {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "slotted"
    simulation.code_unit.decl 3 in 0 fork hierarchy "child"
    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @slotted(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @slotted(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 3 : i32}> {
      %clk = simulation.context.storage %ctx[0] :
          !simulation.ref<!simulation.logic<1>>
      cf.br ^wait
    ^wait:
      %c = simulation.spawn @child(%ctx) :
          !simulation.context -> !simulation.process
      cf.br ^resume
    ^resume:
      simulation.suspend.change %clk to ^wait :
          !simulation.ref<!simulation.logic<1>>
    }
    simulation.func private @child(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 13 : i32}> {
      simulation.return
    }
  }
}
