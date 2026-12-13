// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-forward-copy-processes))' | FileCheck %s

!word = !simulation.packed_struct<[
  #simulation.field<name = "hi", type = i2, ordinal = 0, packedOffset = 2>,
  #simulation.field<name = "lo", type = !simulation.logic<2>, ordinal = 1, packedOffset = 0>
]>

// CHECK-LABEL: simulation.func private @reader
// CHECK: %[[BITS:.*]] = simulation.logic.to_bits
// CHECK: %[[HI:.*]] = simulation.logic.from_bits %[[BITS]]
// CHECK: simulation.logic.concat %[[HI]],
// CHECK: %[[ONE:.*]] = arith.trunci {{.*}} : i2 to i1
// CHECK: %[[CLIP:.*]] = simulation.logic.from_bits %[[ONE]]
// CHECK: simulation.logic.concat %[[CLIP]], {{.*}} -> !simulation.logic<3>
// CHECK: %[[SINGLE:.*]] = simulation.logic.to_bits
// CHECK: simulation.logic.from_bits %[[SINGLE]]
module {
  simulation.design @mixed_members {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "low"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "high"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "reader"
    simulation.code_unit.decl 5 in 0 initial hierarchy "writer"
    simulation.storage.decl 0 in 0 : !simulation.logic<2> design
    simulation.storage.decl 1 in 0 : !word design
    simulation.storage.decl 2 in 0 : !simulation.logic<2> design
    simulation.net.decl 0 in 0 : !word design
    simulation.driver.decl 0 in 0 drives 0 : !word design <{driven_low = 0 : i64, driven_width = 2 : i64}>
    simulation.driver.decl 1 in 0 drives 0 : !word design <{driven_low = 2 : i64, driven_width = 2 : i64}>
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<2>>
      %b = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.logic<2>>
      %d = simulation.context.storage %ctx[1] : !simulation.ref<!word>
      %n = simulation.context.net %ctx[0] : !simulation.net<!word>
      %d0 = simulation.context.driver %ctx[0] : !simulation.driver<!word>
      %d1 = simulation.context.driver %ctx[1] : !simulation.driver<!word>
      %p0 = simulation.spawn @low(%ctx, %a, %d0) : !simulation.context, !simulation.ref<!simulation.logic<2>>, !simulation.driver<!word> -> !simulation.process
      %p1 = simulation.spawn @high(%ctx, %b, %d1) : !simulation.context, !simulation.ref<!simulation.logic<2>>, !simulation.driver<!word> -> !simulation.process
      %p2 = simulation.spawn @reader(%ctx, %n, %d) : !simulation.context, !simulation.net<!word>, !simulation.ref<!word> -> !simulation.process
      %p3 = simulation.spawn @writer(%ctx, %a, %b) : !simulation.context, !simulation.ref<!simulation.logic<2>>, !simulation.ref<!simulation.logic<2>> -> !simulation.process
      simulation.return
    }
    simulation.func private @low(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %src: !simulation.ref<!simulation.logic<2>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %drv: !simulation.driver<!word> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %v = simulation.ref.load %src : !simulation.ref<!simulation.logic<2>> -> !simulation.logic<2>
      %part = simulation.driver.extract %drv from 0 : !simulation.driver<!word> -> !simulation.driver<!simulation.logic<2>>
      simulation.driver.drive %part = %v : !simulation.driver<!simulation.logic<2>>, !simulation.logic<2>
      simulation.suspend.change %src to ^body : !simulation.ref<!simulation.logic<2>>
    }
    simulation.func private @high(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %src: !simulation.ref<!simulation.logic<2>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %drv: !simulation.driver<!word> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^body
    ^body:
      %v = simulation.ref.load %src : !simulation.ref<!simulation.logic<2>> -> !simulation.logic<2>
      %bits = simulation.logic.to_bits %v : !simulation.logic<2> -> i2
      %part = simulation.driver.subelement %drv[[0]] : !simulation.driver<!word> -> !simulation.driver<i2>
      simulation.driver.drive %part = %bits : !simulation.driver<i2>, i2
      simulation.suspend.change %src to ^body : !simulation.ref<!simulation.logic<2>>
    }
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %in: !simulation.net<!word> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %out: !simulation.ref<!word> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      cf.br ^body
    ^body:
      %v = simulation.net.read %in : !simulation.net<!word> -> !word
      simulation.ref.store %v to %out : !word, !simulation.ref<!word>
      %window = simulation.net.extract %in from 0 : !simulation.net<!word> -> !simulation.net<!simulation.logic<3>>
      %three = simulation.net.read %window : !simulation.net<!simulation.logic<3>> -> !simulation.logic<3>
      %dest = simulation.ref.extract %out from 0 : !simulation.ref<!word> -> !simulation.ref<!simulation.logic<3>>
      simulation.ref.store %three to %dest : !simulation.logic<3>, !simulation.ref<!simulation.logic<3>>
      %single = simulation.net.extract %in from 2 : !simulation.net<!word> -> !simulation.net<!simulation.logic<2>>
      %two = simulation.net.read %single : !simulation.net<!simulation.logic<2>> -> !simulation.logic<2>
      %hi = simulation.ref.extract %out from 2 : !simulation.ref<!word> -> !simulation.ref<!simulation.logic<2>>
      simulation.ref.store %two to %hi : !simulation.logic<2>, !simulation.ref<!simulation.logic<2>>
      simulation.suspend.change %in to ^body {schedule.procedural_event_wait} : !simulation.net<!word>
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<2>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !simulation.ref<!simulation.logic<2>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %c = simulation.logic.constant 1 : i2, 0 : i2 : !simulation.logic<2>
      simulation.ref.store %c to %a : !simulation.logic<2>, !simulation.ref<!simulation.logic<2>>
      simulation.ref.store %c to %b : !simulation.logic<2>, !simulation.ref<!simulation.logic<2>>
      simulation.return
    }
  }
}
