// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-prune-own-update-waits))' | FileCheck %s --check-prefix=OFF
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-prune-own-update-waits{vpi=full}))' | FileCheck %s --check-prefix=FULL

!ref = !simulation.ref<i8>
module {
  simulation.design @waits {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.code_unit.decl 2 in 0 always_latch hierarchy "body"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "plain"
    simulation.code_unit.decl 4 in 0 always hierarchy "control"
    simulation.code_unit.decl 6 in 0 root_initializer hierarchy "root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 6 : i64}> {
      %p1 = simulation.spawn @body(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @plain(%ctx) : !simulation.context -> !simulation.process
      %p3 = simulation.spawn @control(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    // An application writes for no process, also in a callback that runs in the
    // block (IEEE 1800-2023 9.2.2.2.1).
    // OFF-LABEL: simulation.func private @body(
    // FULL-LABEL: simulation.func private @body(
    // OFF: simulation.suspend.change {{.*}} {schedule.procedural_event_wait} :
    // FULL: simulation.suspend.change {{.*}} {schedule.procedural_event_wait, schedule.takes_client_changes} :
    simulation.func private @body(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 6 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      cf.br ^body
    ^body:
      simulation.suspend.change %x to ^body {schedule.procedural_event_wait} : !ref
    }
    // This wait ignores no change, and an event control sees no change while
    // its body runs (9.4.2).
    // OFF-LABEL: simulation.func private @plain(
    // FULL-LABEL: simulation.func private @plain(
    // OFF: simulation.suspend.change %{{[0-9]+}} to ^bb1 {{ *}}: !simulation.ref<i8>
    // FULL: simulation.suspend.change %{{[0-9]+}} to ^bb1 {{ *}}: !simulation.ref<i8>
    simulation.func private @plain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      cf.br ^body
    ^body:
      simulation.suspend.change %x to ^body : !ref
    }
    // OFF-LABEL: simulation.func private @control(
    // FULL-LABEL: simulation.func private @control(
    // OFF: simulation.suspend.change {{.*}} {schedule.procedural_event_wait} :
    // FULL: simulation.suspend.change {{.*}} {schedule.procedural_event_wait} :
    simulation.func private @control(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      cf.br ^body
    ^body:
      simulation.suspend.change %x to ^body {schedule.procedural_event_wait} : !ref
    }
  }
}
