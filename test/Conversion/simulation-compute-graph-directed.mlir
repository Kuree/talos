// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Only data travelling from right to left crosses a MOS channel (28.7-9).
// 0[1] feeds both 1[0] and 2. Enabling the former must not publish either
// its input or the other output. A second source feeds the same pass network.
!ctx = !simulation.context
!bit = !simulation.logic<1>
!bus = !simulation.logic<2>
module {
  simulation.design @directed {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !bus design
    simulation.net.decl 1 in 0 : !bus design
    simulation.net.decl 2 in 0 : !bit design
    simulation.net.decl 3 in 0 : !bit design
    simulation.net.decl 4 in 0 : !bit design
    simulation.net.decl 5 in 0 : !bit design
    simulation.net.decl 6 in 0 : !bit design
    simulation.net.pass.decl 0 in 0 1[0] to 0[1] width 2 reversed = true {controlled = true, directed = true}
    simulation.net.pass.decl 1 in 0 2[0] to 0[1] width 1 reversed = false {controlled = true, directed = true}
    simulation.net.pass.decl 2 in 0 3[0] to 1[0] width 1 reversed = false {resistive = true}
    simulation.net.pass.decl 3 in 0 3[0] to 4[0] width 1 reversed = false {controlled = true, directed = true}
    simulation.net.pass.decl 4 in 0 5[0] to 3[0] width 1 reversed = false {controlled = true, directed = true}
    simulation.net.pass.decl 5 in 0 6[0] to 5[0] width 1 reversed = false {controlled = true, directed = true, delayed = true}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "enable"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %a = simulation.spawn @enable(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @other(%ctx) : !ctx -> !simulation.process
      simulation.return
    }

    // CHECK-LABEL: simulation.func @enable(
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 0,
    // CHECK-NOT: descriptor = 2,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 4,
    // CHECK-NOT: effect = drive, {{[^>]*}}descriptor = 0,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 1, {{[^>]*}}low = 0, width = 2,
    // CHECK-NOT: descriptor = 2,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 3,
    // CHECK-NOT: descriptor = 4,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 5, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 6, {{[^>]*}}deferred = true, trigger = none>], entry_kind
    simulation.func @enable(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      simulation.net.pass.control 0 = %one : !bit
      simulation.return
    }

    // The competing source sees 0[1] through the reversed run (4.9.5).
    // CHECK-LABEL: simulation.func @other(
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 0, {{[^>]*}}low = 1, width = 1,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 1, {{[^>]*}}low = 0, width = 1,
    simulation.func @other(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      simulation.net.pass.control 3 = %one : !bit
      simulation.return
    }
  }
}
