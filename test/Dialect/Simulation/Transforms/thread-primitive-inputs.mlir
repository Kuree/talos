// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

!ref = !simulation.ref<i1>
module {
  simulation.design @paths {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.g"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.func @gate(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %input: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %history: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {schedule.primitive_name = "buf"} {
      cf.br ^loop
    ^loop:
      %old = simulation.ref.load %history : !ref -> i1
      %new = simulation.ref.load %input : !ref -> i1
      simulation.ref.store %new to %history : i1, !ref
      simulation.suspend.any %input edges [0] to ^loop : !ref
    }
  }
}

// CHECK: simulation.suspend.any %arg1 edges [0]
