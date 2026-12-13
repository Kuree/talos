// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-coalesce-continuous-drivers{vpi=full}))' | FileCheck %s

!word = !simulation.packed_struct<[
  #simulation.field<name = "a", type = i1, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i1, ordinal = 1, packedOffset = 1>,
  #simulation.field<name = "c", type = !simulation.logic<1>, ordinal = 2, packedOffset = 2>
]>

// CHECK: simulation.func private @bit0.coalesced
// CHECK: %[[VALUE:.*]] = simulation.logic.from_bits {{.*}} : i2 -> !simulation.logic<2>
// CHECK: %[[PART:.*]] = simulation.driver.extract {{.*}} from 0 : {{.*}} -> !simulation.driver<!simulation.logic<2>>
// CHECK: simulation.driver.drive %[[PART]] = %[[VALUE]]
simulation.design @two_bit_members {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "bit0"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "bit1"
  simulation.net.decl 0 in 0 : !simulation.packed_array<3 : 0 x i1> design
  simulation.net.decl 1 in 0 : !word design
  simulation.driver.decl 0 in 0 drives 1 : !word design <{driven_low = 0 : i64, driven_width = 1 : i64}>
  simulation.driver.decl 1 in 0 drives 1 : !word design <{driven_low = 1 : i64, driven_width = 1 : i64}>
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
    %d0 = simulation.context.net %ctx[0] : !simulation.net<!simulation.packed_array<3 : 0 x i1>>
    %o0 = simulation.context.driver %ctx[0] : !simulation.driver<!word>
    %p0 = simulation.spawn @bit0(%ctx, %d0, %o0) : !simulation.context, !simulation.net<!simulation.packed_array<3 : 0 x i1>>, !simulation.driver<!word> -> !simulation.process
    %d1 = simulation.context.net %ctx[0] : !simulation.net<!simulation.packed_array<3 : 0 x i1>>
    %o1 = simulation.context.driver %ctx[1] : !simulation.driver<!word>
    %p1 = simulation.spawn @bit1(%ctx, %d1, %o1) : !simulation.context, !simulation.net<!simulation.packed_array<3 : 0 x i1>>, !simulation.driver<!word> -> !simulation.process
    simulation.return
  }
  simulation.func private @bit0(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %d: !simulation.net<!simulation.packed_array<3 : 0 x i1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %o: !simulation.driver<!word> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
    cf.br ^body
  ^body:
    %v0 = simulation.net.extract %d from 0 : !simulation.net<!simulation.packed_array<3 : 0 x i1>> -> !simulation.net<i1>
    %b0 = simulation.net.read %v0 : !simulation.net<i1> -> i1
    %t = simulation.driver.subelement %o[[0]] : !simulation.driver<!word> -> !simulation.driver<i1>
    simulation.driver.drive %t = %b0 : !simulation.driver<i1>, i1
    simulation.suspend.change %v0 to ^body : !simulation.net<i1>
  }
  simulation.func private @bit1(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %d: !simulation.net<!simulation.packed_array<3 : 0 x i1>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %o: !simulation.driver<!word> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
    cf.br ^body
  ^body:
    %v0 = simulation.net.extract %d from 1 : !simulation.net<!simulation.packed_array<3 : 0 x i1>> -> !simulation.net<i1>
    %b0 = simulation.net.read %v0 : !simulation.net<i1> -> i1
    %t = simulation.driver.subelement %o[[1]] : !simulation.driver<!word> -> !simulation.driver<i1>
    simulation.driver.drive %t = %b0 : !simulation.driver<i1>, i1
    simulation.suspend.change %v0 to ^body : !simulation.net<i1>
  }
}

