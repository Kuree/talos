// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-replicate,simulation.design(talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph))' | FileCheck %s

// The driver marks the Auto pipeline as an eval candidate. A gate cohort
// must retain native fragments for the scheduler's admission analysis.
// CHECK-LABEL: simulation.design @cohort
// CHECK-COUNT-32: #schedule.fragment<id = {{[0-9]+}}, function = @gate{{[0-9]+}}, block = 1, region = active, action = suspend_change, tier = native,

!logic = !simulation.logic<1>
!ref = !simulation.ref<!simulation.logic<1>>
!driver = !simulation.driver<!simulation.logic<1>>

module attributes {schedule.native_scheduler = 3 : i32, schedule.native_scheduler.auto_requested} {
  simulation.design @cohort {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "gate#" {test.replicate = 32 : i64, test.replicate_stride = {id = 1 : i64}}
    simulation.storage.decl 0 in 0 : !logic design
    simulation.net.decl 0 in 0 : !logic design {test.replicate = 32 : i64, test.replicate_stride = {id = 1 : i64}}
    simulation.driver.decl 0 in 0 drives 0 : !logic design {test.replicate = 32 : i64, test.replicate_stride = {id = 1 : i64, net_id = 1 : i64}}

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %input = simulation.context.storage %ctx[0] : !ref
      %out = simulation.context.driver %ctx[0] {test.replicate = 32 : i64, test.replicate_stride = {id = 1 : i64}} : !driver
      simulation.spawn @"gate#"(%ctx, %input, %out) {test.replicate = 32 : i64} : !simulation.context, !ref, !driver -> !simulation.process
      simulation.return
    }

    simulation.func private @"gate#"(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %in: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %out: !driver {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64, test.replicate_stride = {simulation.descriptor_id = 1 : i64}})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}>
        attributes {schedule.primitive_name = "buf", test.replicate = 32 : i64, test.replicate_stride = {code_unit_id = 1 : i64}} {
      cf.br ^body
    ^body:
      %value = simulation.ref.load %in : !ref -> !logic
      simulation.driver.drive %out = %value : !driver, !logic
      simulation.suspend.change %in to ^body : !ref
    }
  }
}
