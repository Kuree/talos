// RUN: talos-opt %s -o /dev/null \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-native-aot-analysis)' \
// RUN:   2>&1 | FileCheck %s

// IEEE 1800-2023 10.3, 15.5.3: a continuous assignment suspended on a managed
// event watch cannot be owned by static fanout; exclude it from AOT actor slots
// so unrelated clocked processes keep an exact static fanout plan.

// CHECK: native-aot eligible=true fully=false
// CHECK-DAG: actor 0 @root
// CHECK-DAG: actor 1 @clocked
// CHECK-NOT: actor {{[0-9]+}} @watch_e
// CHECK: bytecode @watch_e
// CHECK: reason managed watch requires dynamic runtime state

module {
  simulation.design @managed_watch {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clocked"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "watch_e"

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %e = simulation.context.event %ctx[0] : !simulation.event
      %p1 = simulation.spawn @clocked(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @watch_e(%ctx, %s, %e) :
          !simulation.context, !simulation.ref<i1>, !simulation.event -> !simulation.process
      simulation.return
    }

    simulation.func private @clocked(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      simulation.return
    }

    simulation.func private @watch_e(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %s: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^loop
    ^loop:
      %t = simulation.event.triggered %e
      simulation.ref.store %t to %s {simulation.continuous_store} : i1, !simulation.ref<i1>
      %w = simulation.managed.watch event %e : !simulation.event
      simulation.suspend.change %w to ^loop <{site = #schedule.continuation<id = 1>}> : !simulation.managed_watch
    }
  }
}
