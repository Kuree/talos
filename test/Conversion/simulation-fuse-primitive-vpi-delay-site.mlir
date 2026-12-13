// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-compute-fragments{body-fusion=true primitive-only=true max-straight-line-members=2},talos-sim-materialize-compute-fusion))' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-fuse-compute-fragments{body-fusion=true primitive-only=true max-straight-line-members=2},talos-sim-materialize-compute-fusion))' | FileCheck %s --check-prefix=GUARDED

// IEEE 1800-2023 38.32: VPI may give a gate without a delay specification
// delays (28.16). Its output drive stays plain and carries the mark its
// bytecode schedules through. Fusing gates into one kernel rewrites each
// member's drive into a drive_changed that reports the member's change to the
// kernel's downstream mask; the rewritten drive keeps the mark.
// CHECK-LABEL: simulation.func private @__talos_region_kernel_0_0(
// CHECK-SAME: %[[D0:[a-z0-9]+]]: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}
// CHECK-SAME: %[[D1:[a-z0-9]+]]: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}
// CHECK: simulation.driver.drive_changed %[[D0]] = %{{[0-9]+}}  {simulation.vpi_delay_site = #simulation.vpi_delay_site<>}
// CHECK: simulation.driver.drive_changed %[[D1]] = %{{[0-9]+}}  {simulation.vpi_delay_site = #simulation.vpi_delay_site<>}
// CHECK-NOT: simulation.func private @g
// The guarded evaluator is cloned before lowering the canonical actor. It
// keeps both source owners when the replacement wait inherits its code unit.
// GUARDED-LABEL: simulation.func private @__talos_region_kernel_0_0(
// GUARDED-SAME: schedule.eval.body = @[[BODY:[A-Za-z0-9_.]+]]
// GUARDED-SAME: schedule.eval.source_owners = [#schedule.source_owner<codeUnit = 1 : i64, continuation = [[FIRST:[0-9]+]] : i32>, #schedule.source_owner<codeUnit = 2 : i64, continuation = [[SECOND:[0-9]+]] : i32>]
// GUARDED: simulation.func private @[[BODY]](
// GUARDED-SAME: schedule.eval.source_owners = [#schedule.source_owner<codeUnit = 1 : i64, continuation = [[FIRST]] : i32>, #schedule.source_owner<codeUnit = 2 : i64, continuation = [[SECOND]] : i32>]
module attributes {schedule.native_scheduler = 3 : i32} {
  simulation.design @gates {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 continuous hierarchy "gates.g0"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "gates.g1"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 1 in 0 : !simulation.logic<1> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<1> design
    simulation.driver.decl 1 in 0 drives 1 : !simulation.logic<1> design

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %input = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<1>>
      %d0 = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.logic<1>>
      %d1 = simulation.context.driver %ctx[1] : !simulation.driver<!simulation.logic<1>>
      %g0 = simulation.spawn @g0(%ctx, %input, %d0) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.driver<!simulation.logic<1>> -> !simulation.process
      %g1 = simulation.spawn @g1(%ctx, %input, %d1) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.driver<!simulation.logic<1>> -> !simulation.process
      simulation.return
    }

    simulation.func private @g0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %input: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %driver: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {schedule.primitive_name = "not"} {
      cf.br ^body
    ^body:
      %value = simulation.ref.load %input : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %inverted = simulation.logic.unary bit_not %value : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.driver.drive %driver = %inverted {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.suspend.change %input to ^body : !simulation.ref<!simulation.logic<1>>
    }
    simulation.func private @g1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %input: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %driver: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> attributes {schedule.primitive_name = "not"} {
      cf.br ^body
    ^body:
      %value = simulation.ref.load %input : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %inverted = simulation.logic.unary bit_not %value : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.driver.drive %driver = %inverted {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.suspend.change %input to ^body : !simulation.ref<!simulation.logic<1>>
    }
  }
}
