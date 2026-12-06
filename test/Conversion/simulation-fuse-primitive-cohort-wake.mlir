// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-compute-fragments{body-fusion=true primitive-only=true},talos-sim-materialize-compute-fusion))' | FileCheck %s

// Two chained buf actors fuse into one kernel whose every wake runs the entry
// activation: both members in order, against the current state, with nothing
// carried across the wait. The eval plan's direct activation copies the entry
// path and never writes the frame, and any executor that resumes the actor
// itself must compute the same activation, so the wait forwards no
// initialize flag or input snapshots an older activation left in the frame.
// CHECK-LABEL: simulation.func private @__talos_region_kernel_
// CHECK-SAME: schedule.eval.reconstructs_continuation_args
// CHECK-NEXT: cf.br ^[[BODY:bb[0-9]+]]{{$}}
// CHECK-NEXT: ^[[BODY]]:
// CHECK-NEXT: %[[A:[0-9]+]] = simulation.ref.load %arg1
// CHECK-NEXT: simulation.driver.drive_changed %arg2 = %[[A]]
// CHECK-NEXT: %[[MID:[0-9]+]] = simulation.net.read %arg3
// CHECK-NEXT: simulation.driver.drive_changed %arg4 = %[[MID]]
// CHECK-NEXT: cf.br ^[[WAIT:bb[0-9]+]]{{$}}
// CHECK-NEXT: ^[[WAIT]]:
// CHECK-NEXT: simulation.suspend.any %arg1, %arg3 edges [0, 0] to ^[[BODY]] :
module {
  simulation.design @chain {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 continuous hierarchy "chain.first"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "chain.second"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 1 in 0 : !simulation.logic<1> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<1> design
    simulation.driver.decl 1 in 0 drives 1 : !simulation.logic<1> design

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %input = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<1>>
      %mid = simulation.context.net %ctx[0] : !simulation.net<!simulation.logic<1>>
      %d0 = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.logic<1>>
      %d1 = simulation.context.driver %ctx[1] : !simulation.driver<!simulation.logic<1>>
      %first = simulation.spawn @first(%ctx, %input, %d0) : !simulation.context, !simulation.ref<!simulation.logic<1>>, !simulation.driver<!simulation.logic<1>> -> !simulation.process
      %second = simulation.spawn @second(%ctx, %mid, %d1) : !simulation.context, !simulation.net<!simulation.logic<1>>, !simulation.driver<!simulation.logic<1>> -> !simulation.process
      simulation.return
    }

    simulation.func private @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %input: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %driver: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {schedule.primitive_name = "buf"} {
      cf.br ^body
    ^body:
      %value = simulation.ref.load %input : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      simulation.driver.drive %driver = %value : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.suspend.change %input to ^body : !simulation.ref<!simulation.logic<1>>
    }
    simulation.func private @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %mid: !simulation.net<!simulation.logic<1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %driver: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> attributes {schedule.primitive_name = "buf"} {
      cf.br ^body
    ^body:
      %value = simulation.net.read %mid : !simulation.net<!simulation.logic<1>> -> !simulation.logic<1>
      simulation.driver.drive %driver = %value : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.suspend.change %mid to ^body : !simulation.net<!simulation.logic<1>>
    }
  }
}
