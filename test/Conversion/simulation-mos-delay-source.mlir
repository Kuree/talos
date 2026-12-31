// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// A control transition reads the variable that supplies the MOS delay (28.16).
!ctx = !simulation.context
!bit = !simulation.logic<1>
module {
  simulation.design @switches {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !bit design
    simulation.net.pass.decl 0 in 0 0[0] to 1[0] width 1 reversed = false {controlled = true, directed = true, delayed = true}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "mos"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %out = simulation.context.net %ctx[0] : !simulation.net<!bit>
      %lag = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.net.mos.attach_delay_source %ctx, %out switch 0 from %lag <{scale = 1 : i64, quantum = 1 : i64, is_signed = true, unit_delay = false}> : !simulation.net<!bit>, !simulation.ref<i32>
      %p = simulation.spawn @mos(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.func @mos(
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: width = 32
    simulation.func @mos(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %on = simulation.logic.constant true, false : !bit
      %d = simulation.time.constant 0
      simulation.net.mos.drive_delayed 0 = %on after[%d, %d, %d] : !bit
      simulation.return
    }
  }
}
