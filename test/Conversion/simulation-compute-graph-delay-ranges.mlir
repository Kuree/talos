// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s --implicit-check-not='width = 1,'
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-edit-attributes{op=simulation.net.connect.decl erase=true},simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s --check-prefix=BUS --implicit-check-not='width = 1,'

// One contribution, one range for resolution and one for each publication
// phase (28.16). Port aliases on the middle bits do not split the drive.
!ctx = !simulation.context
!bus = !simulation.logic<8>
!drv = !simulation.driver<!bus>
module {
  simulation.design @ranges {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !bus design <{propagation_delays = array<i64: 1, 1, 1>}>
    simulation.net.decl 1 in 0 : !bus design
    simulation.net.connect.decl 0 in 0 0[2] to 1[5] width 4 reversed = true
    simulation.driver.decl 0 in 0 drives 0 : !bus design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    // BUS: effects = [#schedule.effect<effect = read, {{[^>]*}}low = 0, width = 8,
    // BUS-SAME: effect = drive, {{[^>]*}}low = 0, width = 8, dynamic = false, deferred = false
    // BUS-SAME: effect = drive, {{[^>]*}}low = 0, width = 8, dynamic = false, deferred = true, trigger = none>]

    // CHECK: effects = [#schedule.effect<effect = read, {{[^>]*}}descriptor = 0, formal = 0, low = 0, width = 8,
    // CHECK-SAME: effect = read, {{[^>]*}}descriptor = 1, formal = 0, low = 2, width = 4,
    // CHECK-SAME: effect = drive, {{[^>]*}}descriptor = 0, formal = 0, low = 0, width = 8, dynamic = false, deferred = false
    // CHECK-SAME: effect = drive, {{[^>]*}}descriptor = 0, formal = 0, low = 0, width = 8, dynamic = false, deferred = true
    // CHECK-SAME: effect = drive, {{[^>]*}}descriptor = 1, formal = 0, low = 2, width = 4, dynamic = false, deferred = false
    // CHECK-SAME: effect = drive, {{[^>]*}}descriptor = 1, formal = 0, low = 2, width = 4, dynamic = false, deferred = true, trigger = none>]
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %drv = simulation.context.driver %ctx[0] : !drv
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !bus
      simulation.driver.drive_delayed_net %drv = %one : !drv, !bus
      simulation.return
    }
  }
}
