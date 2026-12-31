// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Only a registered non-file monitor can evaluate arguments on $monitoron
// (IEEE 1800-2023 21.2.3, 21.3.2).
!ctx = !simulation.context
module {
  simulation.design @empty {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "none"
    // CHECK: function = @none, block = 0, {{.*}}effects = []
    // CHECK-LABEL: simulation.func @none(
    // CHECK-SAME: effect_summary = []
    simulation.func @none(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      simulation.monitor.control true
      simulation.monitor.control false
      simulation.return
    }
  }
  simulation.design @file_only {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "file"
    // CHECK-LABEL: simulation.func @file(
    // CHECK-SAME: effect_summary = []
    simulation.func @file(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %process = simulation.process.current
      %fd = arith.constant 1 : i32
      %epoch = simulation.file.epoch %ctx : (!ctx) -> i64
      simulation.monitor.register %process file %fd epoch %epoch
      simulation.monitor.control true
      simulation.return
    }
  }
  simulation.design @live {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 fork hierarchy "report"
    simulation.code_unit.decl 3 in 0 initial hierarchy "resume"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @report(%ctx) : !ctx -> !simulation.process
      simulation.monitor.register %p
      %q = simulation.spawn @resume(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.func @resume(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, {{[^>]*}}>], entry_kind
    simulation.func @resume(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      simulation.monitor.control true
      simulation.return
    }
    simulation.func private @report(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 13 : i32, home_region = 16 : i32}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %v = simulation.ref.load %a : !simulation.ref<i32> -> i32
      simulation.suspend.change %a to ^done : !simulation.ref<i32>
    ^done:
      simulation.return
    }
  }
}
