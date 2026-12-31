// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=off}))' | FileCheck %s
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=full}))' | FileCheck %s --check-prefix=FULL

// IEEE 1800-2023 9.2.2.2.1, 11.5.3: each process waits for the longest static
// prefix of all that its text names. The wait keeps what the body still reads.
!l4 = !simulation.logic<4>
!l1 = !simulation.logic<1>
!l32 = !simulation.logic<32>
!l200 = !simulation.logic<200>
!bits = !simulation.packed_array<199 : 0 x !l1>
!words = !simulation.packed_array<0 : 7 x !simulation.packed_array<31 : 0 x !l1>>
!fields = !simulation.packed_struct<[
  #simulation.field<name = "head", type = !l32, ordinal = 0, packedOffset = 4>,
  #simulation.field<name = "tail", type = !l4, ordinal = 1, packedOffset = 0>]>
!array = !simulation.unpacked_array<0 : 3 x i8>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "small", type = i8, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "wide", type = i64, ordinal = 1, packedOffset = 0>,
  #simulation.field<name = "last", type = i8, ordinal = 2, packedOffset = 0>]>
!either = !simulation.packed_union<fields = [
  #simulation.field<name = "whole", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "also", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>
module {
  simulation.design @narrow {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : !l200 design
    simulation.storage.decl 3 in 0 : !words design
    simulation.storage.decl 4 in 0 : !fields design
    simulation.storage.decl 5 in 0 : !array design
    simulation.storage.decl 6 in 0 : !record design
    simulation.storage.decl 7 in 0 : i32 design
    simulation.storage.decl 8 in 0 : !either design
    simulation.storage.decl 9 in 0 : i8 design
    simulation.storage.decl 10 in 0 : i8 design
    simulation.storage.decl 11 in 0 : i8 design
    simulation.storage.decl 12 in 0 : !l4 design
    simulation.storage.decl 13 in 0 : !simulation.packed_array<31 : 0 x !l1> design
    simulation.storage.decl 14 in 0 : !l4 design
    simulation.storage.decl 15 in 0 : i8 design
    simulation.storage.decl 16 in 0 : i8 design
    simulation.storage.decl 17 in 0 : i8 design
    simulation.storage.decl 18 in 0 : i8 design
    simulation.storage.decl 19 in 0 : !l4 design
    simulation.storage.decl 20 in 0 : i8 design
    simulation.storage.decl 21 in 0 : i32 design
    simulation.net.decl 0 in 0 : !l200 design
    simulation.net.decl 1 in 0 : !l1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "whole"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "single"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "slice"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "element"
    simulation.code_unit.decl 6 in 0 always_comb hierarchy "field"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "unpacked_element"
    simulation.code_unit.decl 8 in 0 always_comb hierarchy "unpacked_field"
    simulation.code_unit.decl 9 in 0 always_comb hierarchy "dynamic"
    simulation.code_unit.decl 10 in 0 always_comb hierarchy "part"
    simulation.code_unit.decl 11 in 0 always_comb hierarchy "net"
    simulation.code_unit.decl 12 in 0 always_comb hierarchy "constant"
    simulation.code_unit.decl 13 in 0 always_comb hierarchy "union"
    simulation.code_unit.decl 14 in 0 continuous hierarchy "assign"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @whole(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @single(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @slice(%ctx) : !simulation.context -> !simulation.process
      %p3 = simulation.spawn @element(%ctx) : !simulation.context -> !simulation.process
      %p4 = simulation.spawn @field(%ctx) : !simulation.context -> !simulation.process
      %p5 = simulation.spawn @unpacked_element(%ctx) : !simulation.context -> !simulation.process
      %p6 = simulation.spawn @unpacked_field(%ctx) : !simulation.context -> !simulation.process
      %p7 = simulation.spawn @dynamic(%ctx) : !simulation.context -> !simulation.process
      %p8 = simulation.spawn @part(%ctx) : !simulation.context -> !simulation.process
      %p9 = simulation.spawn @net(%ctx) : !simulation.context -> !simulation.process
      %p10 = simulation.spawn @constant(%ctx) : !simulation.context -> !simulation.process
      %p11 = simulation.spawn @union(%ctx) : !simulation.context -> !simulation.process
      %p12 = simulation.spawn @assign(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @whole(
    // CHECK: %[[A:.*]] = simulation.context.storage %arg0[0]
    // CHECK: simulation.suspend.any %[[A]] edges [0] to
    // FULL-LABEL: simulation.func private @whole(
    // FULL: simulation.suspend.any %{{.*}}, %{{.*}} edges [0, 0] to
    simulation.func private @whole(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %unused = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %out = simulation.context.storage %ctx[10] : !simulation.ref<i8>
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !simulation.ref<i8> -> i8
      simulation.ref.store %value to %out : i8, !simulation.ref<i8>
      simulation.suspend.any %unused, %a edges [0, 0] to ^body : !simulation.ref<i8>, !simulation.ref<i8>
    }
    // A process that reads all keeps its wait.
    // CHECK-LABEL: simulation.func private @single(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 : !simulation.ref<i8>
    simulation.func private @single(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %out = simulation.context.storage %ctx[11] : !simulation.ref<i8>
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !simulation.ref<i8> -> i8
      simulation.ref.store %value to %out : i8, !simulation.ref<i8>
      simulation.suspend.change %a to ^body : !simulation.ref<i8>
    }
    // CHECK-LABEL: simulation.func private @slice(
    // CHECK: simulation.ref.store
    // CHECK: %[[PART:.*]] = simulation.ref.extract %{{.*}} from 130 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: simulation.suspend.change %[[PART]] to
    simulation.func private @slice(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %a = simulation.context.storage %ctx[2] : !simulation.ref<!l200>
      %out = simulation.context.storage %ctx[12] : !simulation.ref<!l4>
      cf.br ^body
    ^body:
      %part = simulation.ref.extract %a from 130 : !simulation.ref<!l200> -> !simulation.ref<!l4>
      %value = simulation.ref.load %part : !simulation.ref<!l4> -> !l4
      simulation.ref.store %value to %out : !l4, !simulation.ref<!l4>
      simulation.suspend.change %a to ^body : !simulation.ref<!l200>
    }
    // CHECK-LABEL: simulation.func private @element(
    // CHECK: simulation.ref.store
    // CHECK: %[[PART:.*]] = simulation.ref.extract %{{.*}} from 160 {{.*}} -> !simulation.ref<!simulation.logic<32>>
    // CHECK-NEXT: simulation.suspend.change %[[PART]] to
    simulation.func private @element(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      %a = simulation.context.storage %ctx[3] : !simulation.ref<!words>
      %out = simulation.context.storage %ctx[13] : !simulation.ref<!simulation.packed_array<31 : 0 x !l1>>
      cf.br ^body
    ^body:
      %part = simulation.ref.subelement %a[[2]] : !simulation.ref<!words> -> !simulation.ref<!simulation.packed_array<31 : 0 x !l1>>
      %value = simulation.ref.load %part : !simulation.ref<!simulation.packed_array<31 : 0 x !l1>> -> !simulation.packed_array<31 : 0 x !l1>
      simulation.ref.store %value to %out : !simulation.packed_array<31 : 0 x !l1>, !simulation.ref<!simulation.packed_array<31 : 0 x !l1>>
      simulation.suspend.change %a to ^body : !simulation.ref<!words>
    }
    // CHECK-LABEL: simulation.func private @field(
    // CHECK: simulation.ref.store
    // CHECK: %[[PART:.*]] = simulation.ref.extract %{{.*}} from 0 {{.*}} -> !simulation.ref<!simulation.logic<4>>
    // CHECK-NEXT: simulation.suspend.change %[[PART]] to
    simulation.func private @field(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 6 : i64}> {
      %a = simulation.context.storage %ctx[4] : !simulation.ref<!fields>
      %out = simulation.context.storage %ctx[14] : !simulation.ref<!l4>
      cf.br ^body
    ^body:
      %part = simulation.ref.subelement %a[[1]] : !simulation.ref<!fields> -> !simulation.ref<!l4>
      %value = simulation.ref.load %part : !simulation.ref<!l4> -> !l4
      simulation.ref.store %value to %out : !l4, !simulation.ref<!l4>
      simulation.suspend.change %a to ^body : !simulation.ref<!fields>
    }
    // CHECK-LABEL: simulation.func private @unpacked_element(
    // CHECK: simulation.ref.store
    // CHECK: %[[PART:.*]] = simulation.ref.subelement %{{.*}}{{\[\[}}3]]
    // CHECK-NEXT: simulation.suspend.change %[[PART]] to
    simulation.func private @unpacked_element(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> {
      %a = simulation.context.storage %ctx[5] : !simulation.ref<!array>
      %out = simulation.context.storage %ctx[15] : !simulation.ref<i8>
      cf.br ^body
    ^body:
      %part = simulation.ref.subelement %a[[3]] : !simulation.ref<!array> -> !simulation.ref<i8>
      %value = simulation.ref.load %part : !simulation.ref<i8> -> i8
      simulation.ref.store %value to %out : i8, !simulation.ref<i8>
      simulation.suspend.change %a to ^body : !simulation.ref<!array>
    }
    // Two members, one watch for each.
    // CHECK-LABEL: simulation.func private @unpacked_field(
    // CHECK: %{{.*}} = simulation.ref.subelement %[[A:.*]]{{\[\[}}2]]
    // CHECK: %[[S:.*]] = simulation.ref.subelement %[[A]]{{\[\[}}0]]
    // CHECK-NEXT: %[[L:.*]] = simulation.ref.subelement %[[A]]{{\[\[}}2]]
    // CHECK-NEXT: simulation.suspend.any %[[S]], %[[L]] edges [0, 0] to
    simulation.func private @unpacked_field(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 8 : i64}> {
      %a = simulation.context.storage %ctx[6] : !simulation.ref<!record>
      %out = simulation.context.storage %ctx[16] : !simulation.ref<i8>
      cf.br ^body
    ^body:
      %small = simulation.ref.subelement %a[[0]] : !simulation.ref<!record> -> !simulation.ref<i8>
      %x = simulation.ref.load %small : !simulation.ref<i8> -> i8
      %last = simulation.ref.subelement %a[[2]] : !simulation.ref<!record> -> !simulation.ref<i8>
      %y = simulation.ref.load %last : !simulation.ref<i8> -> i8
      %value = arith.xori %x, %y : i8
      simulation.ref.store %value to %out : i8, !simulation.ref<i8>
      simulation.suspend.change %a to ^body : !simulation.ref<!record>
    }
    // A selection by a variable may read each element.
    // CHECK-LABEL: simulation.func private @dynamic(
    // CHECK: %[[I:.*]] = simulation.context.storage %arg0[7]
    // CHECK: %[[A:.*]] = simulation.context.storage %arg0[5]
    // CHECK: simulation.suspend.any %[[I]], %[[A]] edges [0, 0] to
    simulation.func private @dynamic(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 9 : i64}> {
      %index = simulation.context.storage %ctx[7] : !simulation.ref<i32>
      %a = simulation.context.storage %ctx[5] : !simulation.ref<!array>
      %unused = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %out = simulation.context.storage %ctx[17] : !simulation.ref<i8>
      cf.br ^body
    ^body:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %part = simulation.ref.array_element %a[%i] : (!simulation.ref<!array>, i32) -> !simulation.ref<i8>
      %value = simulation.ref.load %part : !simulation.ref<i8> -> i8
      simulation.ref.store %value to %out : i8, !simulation.ref<i8>
      simulation.suspend.any %index, %a, %unused edges [0, 0, 0] to ^body : !simulation.ref<i32>, !simulation.ref<!array>, !simulation.ref<i8>
    }
    // Two-state bits of a wait that watches a part already.
    // CHECK-LABEL: simulation.func private @part(
    // CHECK: %[[A:.*]] = simulation.context.storage %arg0[7]
    // CHECK: %[[HALF:.*]] = simulation.ref.extract %[[A]] from 16
    // CHECK: %[[BYTE:.*]] = simulation.ref.extract %[[HALF]] from 8 {{.*}} -> !simulation.ref<i8>
    // CHECK-NEXT: simulation.suspend.change %[[BYTE]] to
    simulation.func private @part(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 10 : i64}> {
      %a = simulation.context.storage %ctx[7] : !simulation.ref<i32>
      %half = simulation.ref.extract %a from 16 : !simulation.ref<i32> -> !simulation.ref<i16>
      %out = simulation.context.storage %ctx[18] : !simulation.ref<i8>
      cf.br ^body
    ^body:
      %byte = simulation.ref.extract %a from 24 : !simulation.ref<i32> -> !simulation.ref<i8>
      %value = simulation.ref.load %byte : !simulation.ref<i8> -> i8
      simulation.ref.store %value to %out : i8, !simulation.ref<i8>
      simulation.suspend.change %half to ^body : !simulation.ref<i16>
    }
    // CHECK-LABEL: simulation.func private @net(
    // CHECK: simulation.ref.store
    // CHECK: %[[PART:.*]] = simulation.net.extract %{{.*}} from 196 {{.*}} -> !simulation.net<!simulation.logic<4>>
    // CHECK-NEXT: simulation.suspend.any %[[PART]] edges [0] to
    simulation.func private @net(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 11 : i64}> {
      %a = simulation.context.net %ctx[0] : !simulation.net<!l200>
      %unused = simulation.context.net %ctx[1] : !simulation.net<!l1>
      %out = simulation.context.storage %ctx[19] : !simulation.ref<!l4>
      cf.br ^body
    ^body:
      %part = simulation.net.extract %a from 196 : !simulation.net<!l200> -> !simulation.net<!l4>
      %value = simulation.net.read %part : !simulation.net<!l4> -> !l4
      simulation.ref.store %value to %out : !l4, !simulation.ref<!l4>
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !simulation.net<!l200>, !simulation.net<!l1>
    }
    // A process without inputs must not end, so its wait stays.
    // CHECK-LABEL: simulation.func private @constant(
    // CHECK: simulation.suspend.change %{{.*}} to ^bb1 : !simulation.ref<i8>
    simulation.func private @constant(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 12 : i64}> {
      %unused = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %out = simulation.context.storage %ctx[20] : !simulation.ref<i8>
      %value = arith.constant 1 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %value to %out : i8, !simulation.ref<i8>
      simulation.suspend.change %unused to ^body : !simulation.ref<i8>
    }
    // Members of a packed union share their bits.
    // CHECK-LABEL: simulation.func private @union(
    // CHECK: %[[U:.*]] = simulation.context.storage %arg0[8]
    // CHECK: simulation.suspend.any %[[U]] edges [0] to
    simulation.func private @union(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 13 : i64}> {
      %a = simulation.context.storage %ctx[8] : !simulation.ref<!either>
      %unused = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %out = simulation.context.storage %ctx[21] : !simulation.ref<i32>
      cf.br ^body
    ^body:
      %member = simulation.ref.subelement %a[[1]] : !simulation.ref<!either> -> !simulation.ref<i32>
      %value = simulation.ref.load %member : !simulation.ref<i32> -> i32
      simulation.ref.store %value to %out : i32, !simulation.ref<i32>
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !simulation.ref<!either>, !simulation.ref<i8>
    }
    // A continuous assignment with branches needs the same proof.
    // CHECK-LABEL: simulation.func private @assign(
    // CHECK: %[[A:.*]] = simulation.context.storage %arg0[0]
    // CHECK: simulation.suspend.any %[[A]] edges [0] to
    simulation.func private @assign(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 14 : i64}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %unused = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %out = simulation.context.storage %ctx[9] : !simulation.ref<i8>
      %zero = arith.constant 0 : i8
      %one = arith.constant 1 : i8
      cf.br ^body
    ^body:
      %value = simulation.ref.load %a : !simulation.ref<i8> -> i8
      %empty = arith.cmpi eq, %value, %zero : i8
      cf.cond_br %empty, ^store(%one : i8), ^store(%value : i8)
    ^store(%next: i8):
      simulation.ref.store %next to %out : i8, !simulation.ref<i8>
      simulation.suspend.any %a, %unused edges [0, 0] to ^body : !simulation.ref<i8>, !simulation.ref<i8>
    }
  }
}
