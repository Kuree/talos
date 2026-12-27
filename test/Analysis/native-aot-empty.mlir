// RUN: talos-opt %s -o /dev/null --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),test-talos-native-aot-analysis)' 2>&1 | FileCheck %s

// IEEE 1800-2023 9.7. The handle that excludes startup and its launches
// originates inside the call. The root itself has no source position.
// CHECK: native-aot eligible=false
// CHECK: blocker startup-process-handle at loc("init.sv":7:12)
// CHECK-NOT: mostly-runtime-design
module attributes {native.fallback_report} {
  simulation.design @empty {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 function hierarchy "who"
    simulation.code_unit.decl 3 in 0 initial hierarchy "child"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p = simulation.call @who(%ctx) : (!simulation.context) -> !simulation.process
      %q = simulation.spawn @child(%ctx, %p) : !simulation.context, !simulation.process -> !simulation.process
      simulation.return
    }
    simulation.func private @who(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> !simulation.process
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %p = simulation.process.current loc("init.sv":7:12)
      simulation.return %p : !simulation.process
    }
    simulation.func private @child(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %p: !simulation.process {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      simulation.process.control kill %p to ^done
    ^done:
      simulation.return
    }
  }
}
