// RUN: talos-opt %s -o /dev/null \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-native-aot-analysis)' \
// RUN:   2>&1 | FileCheck %s

// IEEE 1800-2023 21.2.3: a $monitor whose arguments read fixed ranges of static
// storage is a runtime process that no generated code wakes. Wherever it
// starts, here under a condition, the rest of the design keeps its plan.
// CHECK: native-aot eligible=true fully=true selected=true
// CHECK: actor {{[0-9]+}} @initial
// CHECK-NOT: @monitor
// CHECK-NOT: bytecode
// CHECK-NOT: reason

module {
  simulation.design @watched_monitor {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "initial"
    simulation.code_unit.decl 3 in 0 fork hierarchy "monitor" <{internal}>
    simulation.code_unit.decl 4 in 0 observer hierarchy "argument" <{internal}>

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %state = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %process = simulation.spawn @initial(%ctx, %state) :
          !simulation.context, !simulation.ref<i8> -> !simulation.process
      simulation.return
    }

    simulation.func @initial(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %state: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %value = simulation.ref.load %state : !simulation.ref<i8> -> i8
      %zero = arith.constant 0 : i8
      %start = arith.cmpi eq, %value, %zero : i8
      cf.cond_br %start, ^start, ^done
    ^start:
      %monitor = simulation.spawn @monitor(%ctx, %state) :
          !simulation.context, !simulation.ref<i8> -> !simulation.process
      simulation.monitor.register %monitor
      cf.br ^done
    ^done:
      simulation.return
    }

    simulation.func private @monitor(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %state: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 3 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      cf.br ^dispatch
    ^dispatch:
      %current = simulation.monitor.current
      cf.cond_br %current, ^body, ^stale
    ^body:
      %value = simulation.ref.load %state : !simulation.ref<i8> -> i8
      %argument = simulation.observer.bind @argument values(%state, %state : !simulation.ref<i8>, !simulation.ref<i8>) captures 1 : !simulation.observer<i8>
      simulation.suspend.observe %argument, %value conditions 0 edges [0] indices [-1] to ^dispatch <{resume_region = 16 : i32}> : !simulation.observer<i8>, i8
    ^stale:
      simulation.return
    }

    simulation.func private @argument(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %state: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i8
        <{entry_kind = 14 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {schedule.observer_four_state = false, schedule.observer_width = 8 : i32, simulation.observer_result = 1 : i32} {
      %value = simulation.ref.load %state : !simulation.ref<i8> -> i8
      simulation.return %value : i8
    }
  }
}
