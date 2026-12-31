// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-prune-own-update-waits))' | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1: @comb writes all of each variable that it waits
// for, and @other a part of some. Of those only the part stays in the wait,
// and nothing of the others. An unpacked union has no view for a part, and the
// contents of a queue change behind its handle, so these two stay whole.
!l1 = !simulation.logic<1>
!l4 = !simulation.logic<4>
!wide = !simulation.logic<200>
!byte = !simulation.packed_array<7 : 0 x !l1>
!packed = !simulation.packed_array<0 : 15 x !byte>
!fields = !simulation.packed_struct<[
  #simulation.field<name = "head", type = i8, ordinal = 0, packedOffset = 4>,
  #simulation.field<name = "tail", type = i4, ordinal = 1, packedOffset = 0>]>
!either = !simulation.packed_union<fields = [
  #simulation.field<name = "a", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>
!array = !simulation.unpacked_array<0 : 3 x i8>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "a", type = i8, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = f64, ordinal = 1, packedOffset = 0>]>
!overlay = !simulation.unpacked_union<fields = [
  #simulation.field<name = "a", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i8, ordinal = 1, packedOffset = 0>], isTagged = false>
!queue = !simulation.queue<i8, 0>
!object = !simulation.class_handle<@Box>
!bus = !simulation.virtual_interface<"bus", "">

// CHECK-LABEL: simulation.func private @comb(
// CHECK-DAG: %[[X0:.*]] = simulation.context.storage %arg0[0]
// CHECK-DAG: %[[X1:.*]] = simulation.context.storage %arg0[1]
// CHECK-DAG: %[[X2:.*]] = simulation.context.storage %arg0[2]
// CHECK-DAG: %[[X3:.*]] = simulation.context.storage %arg0[3]
// CHECK-DAG: %[[X4:.*]] = simulation.context.storage %arg0[4]
// CHECK-DAG: %[[X5:.*]] = simulation.context.storage %arg0[5]
// CHECK-DAG: %[[X6:.*]] = simulation.context.storage %arg0[6]
// CHECK-DAG: %[[X7:.*]] = simulation.context.storage %arg0[7]
// CHECK-DAG: %[[X8:.*]] = simulation.context.storage %arg0[8]
// CHECK: %[[P0:.*]] = simulation.ref.extract %[[X0]] from 4 {{.*}} -> !simulation.ref<i2>
// CHECK-NEXT: %[[P1:.*]] = simulation.ref.extract %[[X1]] from 130 {{.*}} -> !simulation.ref<!simulation.logic<4>>
// CHECK-NEXT: %[[P2:.*]] = simulation.ref.extract %[[X2]] from 96 {{.*}} -> !simulation.ref<!simulation.logic<8>>
// CHECK-NEXT: %[[P3:.*]] = simulation.ref.extract %[[X3]] from 0 {{.*}} -> !simulation.ref<i4>
// CHECK-NEXT: %[[P4:.*]] = simulation.ref.extract %[[X4]] from 8 {{.*}} -> !simulation.ref<i8>
// CHECK-NEXT: %[[P5:.*]] = simulation.ref.subelement %[[X5]]{{\[\[}}3]]
// CHECK-NEXT: %[[P6:.*]] = simulation.ref.subelement %[[X6]]{{\[\[}}1]]
// CHECK-NEXT: simulation.suspend.any %[[P0]], %[[P1]], %[[P2]], %[[P3]], %[[P4]], %[[P5]], %[[P6]], %[[X7]], %[[X8]] edges
module {
  simulation.design @types {
    simulation.scope.decl 0
    simulation.class.decl @Box id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : !wide design
    simulation.storage.decl 2 in 0 : !packed design
    simulation.storage.decl 3 in 0 : !fields design
    simulation.storage.decl 4 in 0 : !either design
    simulation.storage.decl 5 in 0 : !array design
    simulation.storage.decl 6 in 0 : !record design
    simulation.storage.decl 7 in 0 : !overlay design
    simulation.storage.decl 8 in 0 : !queue design
    simulation.storage.decl 9 in 0 : f64 design
    simulation.storage.decl 10 in 0 : !simulation.string design
    simulation.storage.decl 11 in 0 : !object design
    simulation.storage.decl 12 in 0 : !bus design
    simulation.storage.decl 13 in 0 : !simulation.event design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "comb"
    simulation.code_unit.decl 3 in 0 always hierarchy "other"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @comb(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @other(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @comb(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %x0 = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      simulation.ref.copy %x0 to %x0 : !simulation.ref<i8>
      %x1 = simulation.context.storage %ctx[1] : !simulation.ref<!wide>
      simulation.ref.copy %x1 to %x1 : !simulation.ref<!wide>
      %x2 = simulation.context.storage %ctx[2] : !simulation.ref<!packed>
      simulation.ref.copy %x2 to %x2 : !simulation.ref<!packed>
      %x3 = simulation.context.storage %ctx[3] : !simulation.ref<!fields>
      simulation.ref.copy %x3 to %x3 : !simulation.ref<!fields>
      %x4 = simulation.context.storage %ctx[4] : !simulation.ref<!either>
      simulation.ref.copy %x4 to %x4 : !simulation.ref<!either>
      %x5 = simulation.context.storage %ctx[5] : !simulation.ref<!array>
      simulation.ref.copy %x5 to %x5 : !simulation.ref<!array>
      %x6 = simulation.context.storage %ctx[6] : !simulation.ref<!record>
      simulation.ref.copy %x6 to %x6 : !simulation.ref<!record>
      %x7 = simulation.context.storage %ctx[7] : !simulation.ref<!overlay>
      simulation.ref.copy %x7 to %x7 : !simulation.ref<!overlay>
      %x8 = simulation.context.storage %ctx[8] : !simulation.ref<!queue>
      simulation.ref.copy %x8 to %x8 : !simulation.ref<!queue>
      %x9 = simulation.context.storage %ctx[9] : !simulation.ref<f64>
      simulation.ref.copy %x9 to %x9 : !simulation.ref<f64>
      %x10 = simulation.context.storage %ctx[10] : !simulation.ref<!simulation.string>
      simulation.ref.copy %x10 to %x10 : !simulation.ref<!simulation.string>
      %x11 = simulation.context.storage %ctx[11] : !simulation.ref<!object>
      simulation.ref.copy %x11 to %x11 : !simulation.ref<!object>
      %x12 = simulation.context.storage %ctx[12] : !simulation.ref<!bus>
      simulation.ref.copy %x12 to %x12 : !simulation.ref<!bus>
      %x13 = simulation.context.storage %ctx[13] : !simulation.ref<!simulation.event>
      simulation.ref.copy %x13 to %x13 : !simulation.ref<!simulation.event>
      simulation.suspend.any %x0, %x1, %x2, %x3, %x4, %x5, %x6, %x7, %x8, %x9, %x10, %x11, %x12, %x13 edges [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0] to ^body {schedule.own_updates_ignored_wait} : !simulation.ref<i8>, !simulation.ref<!wide>, !simulation.ref<!packed>, !simulation.ref<!fields>, !simulation.ref<!either>, !simulation.ref<!array>, !simulation.ref<!record>, !simulation.ref<!overlay>, !simulation.ref<!queue>, !simulation.ref<f64>, !simulation.ref<!simulation.string>, !simulation.ref<!object>, !simulation.ref<!bus>, !simulation.ref<!simulation.event>
    }
    simulation.func private @other(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %x0 = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %p0 = simulation.ref.extract %x0 from 4 : !simulation.ref<i8> -> !simulation.ref<i2>
      simulation.ref.copy %p0 to %p0 : !simulation.ref<i2>
      %x1 = simulation.context.storage %ctx[1] : !simulation.ref<!wide>
      %p1 = simulation.ref.extract %x1 from 130 : !simulation.ref<!wide> -> !simulation.ref<!l4>
      simulation.ref.copy %p1 to %p1 : !simulation.ref<!l4>
      %x2 = simulation.context.storage %ctx[2] : !simulation.ref<!packed>
      %p2 = simulation.ref.subelement %x2[[3]] : !simulation.ref<!packed> -> !simulation.ref<!byte>
      simulation.ref.copy %p2 to %p2 : !simulation.ref<!byte>
      %x3 = simulation.context.storage %ctx[3] : !simulation.ref<!fields>
      %p3 = simulation.ref.subelement %x3[[1]] : !simulation.ref<!fields> -> !simulation.ref<i4>
      simulation.ref.copy %p3 to %p3 : !simulation.ref<i4>
      %x4 = simulation.context.storage %ctx[4] : !simulation.ref<!either>
      %p4 = simulation.ref.extract %x4 from 8 : !simulation.ref<!either> -> !simulation.ref<i8>
      simulation.ref.copy %p4 to %p4 : !simulation.ref<i8>
      %x5 = simulation.context.storage %ctx[5] : !simulation.ref<!array>
      %p5 = simulation.ref.subelement %x5[[3]] : !simulation.ref<!array> -> !simulation.ref<i8>
      simulation.ref.copy %p5 to %p5 : !simulation.ref<i8>
      %x6 = simulation.context.storage %ctx[6] : !simulation.ref<!record>
      %p6 = simulation.ref.subelement %x6[[1]] : !simulation.ref<!record> -> !simulation.ref<f64>
      simulation.ref.copy %p6 to %p6 : !simulation.ref<f64>
      %x7 = simulation.context.storage %ctx[7] : !simulation.ref<!overlay>
      %p7 = simulation.ref.subelement %x7[[1]] : !simulation.ref<!overlay> -> !simulation.ref<i8>
      simulation.ref.copy %p7 to %p7 : !simulation.ref<i8>
      simulation.return
    }
  }
}
