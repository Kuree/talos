// RUN: talos-opt %s --pass-pipeline='builtin.module(schedule-version-known-activations{minimum-benefit=1 checked-reads=true})' | FileCheck %s --check-prefix=ACTIVATION
// RUN: talos-opt %s --pass-pipeline='builtin.module(schedule-version-known-regions)' | FileCheck %s --check-prefix=REGION

// An invalid index reads X (IEEE 1800-2023 7.4.5), also from storage that the
// function allocates and that holds only known values. The two-state copy may
// drop the unknown plane of such a read only where every known index is valid.
!c = !simulation.context
!l2 = !simulation.logic<2>
!l3 = !simulation.logic<3>
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
!array = !simulation.unpacked_array<0 : 3 x !l8>
!slot = !simulation.ref<!array>
module attributes {native.optimization_level = 3 : i32} {
  simulation.design @private_selection {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !array design
    simulation.storage.decl 1 in 0 : !l3 design
    simulation.storage.decl 2 in 0 : i2 design
    simulation.storage.decl 3 in 0 : !l8 design
    simulation.storage.decl 4 in 0 : !l2 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.may_be_invalid"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.valid"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.valid_if_known"

    // Index 4 selects nothing. The copy tests the element it loads.
    // ACTIVATION-LABEL: simulation.func @may_be_invalid
    // ACTIVATION: schedule.known.roots
    // ACTIVATION: simulation.ref.load %{{.*}} {schedule.native.known_read} : !simulation.ref<!simulation.unpacked_array
    // ACTIVATION: %[[SLOT:.*]] = simulation.ref.array_element
    // ACTIVATION-NEXT: %[[ELEMENT:.*]] = simulation.ref.load %[[SLOT]]
    // ACTIVATION-NEXT: %[[KNOWN:.*]] = schedule.known.value %[[ELEMENT]]
    // ACTIVATION-NEXT: cf.cond_br %[[KNOWN]]
    // The region ends at a read of its own storage that can be invalid.
    // REGION-LABEL: simulation.func @may_be_invalid
    // REGION-NOT: simulation.logic.to_bits %{{.*}} : !simulation.logic<8>
    // REGION: simulation.return
    simulation.func @may_be_invalid(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %root = simulation.context.storage %ctx[0] : !slot
      %i = simulation.context.storage %ctx[1] : !simulation.ref<!l3>
      %out = simulation.context.storage %ctx[3] : !r8
      %value = simulation.ref.load %root : !slot -> !array
      %copy = simulation.ref.alloc %value : !array -> !slot
      %index = simulation.ref.load %i : !simulation.ref<!l3> -> !l3
      %wide = simulation.logic.resize %index signed = false : !l3 -> !l8
      %element = simulation.ref.array_element %copy[%wide] : (!slot, !l8) -> !r8
      %e = simulation.ref.load %element : !r8 -> !l8
      %p1 = simulation.logic.binary mul %e, %e : !l8
      %p2 = simulation.logic.binary add %p1, %e : !l8
      %p3 = simulation.logic.binary mul %p2, %p1 : !l8
      %p4 = simulation.logic.binary xor %p3, %p2 : !l8
      %p5 = simulation.logic.binary mul %p4, %p3 : !l8
      %p6 = simulation.logic.binary sub %p5, %p4 : !l8
      simulation.ref.store %p6 to %out : !l8, !r8
      simulation.return
    }

    // A two-state index of two bits always selects an element.
    // ACTIVATION-LABEL: simulation.func @valid
    // ACTIVATION: schedule.known.roots
    // ACTIVATION-NOT: schedule.known.value
    // ACTIVATION: simulation.ref.load %{{.*}} {schedule.native.known_read} : !simulation.ref<!simulation.unpacked_array
    // ACTIVATION-NOT: schedule.known.value
    // ACTIVATION: %[[SLOT:.*]] = simulation.ref.array_element
    // ACTIVATION-NEXT: %[[ELEMENT:.*]] = simulation.ref.load %[[SLOT]]
    // ACTIVATION-NEXT: %[[BITS:.*]] = simulation.logic.to_bits %[[ELEMENT]]
    // ACTIVATION-NEXT: arith.muli %[[BITS]], %[[BITS]]
    // ACTIVATION-NOT: schedule.known.value
    // REGION-LABEL: simulation.func @valid
    // REGION: schedule.known.value
    // REGION: simulation.ref.load %{{.*}} -> !simulation.logic<8>
    // REGION: arith.extui
    // REGION: %[[SLOT:.*]] = simulation.ref.array_element
    // REGION-NEXT: %[[ELEMENT:.*]] = simulation.ref.load %[[SLOT]]
    // REGION-NEXT: %[[BITS:.*]] = simulation.logic.to_bits %[[ELEMENT]]
    // REGION: arith.muli
    simulation.func @valid(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %root = simulation.context.storage %ctx[0] : !slot
      %i = simulation.context.storage %ctx[2] : !simulation.ref<i2>
      %out = simulation.context.storage %ctx[3] : !r8
      %value = simulation.ref.load %root : !slot -> !array
      %copy = simulation.ref.alloc %value : !array -> !slot
      %index = simulation.ref.load %i : !simulation.ref<i2> -> i2
      %wide = arith.extui %index : i2 to i8
      %element = simulation.ref.array_element %copy[%wide] : (!slot, i8) -> !r8
      %e = simulation.ref.load %element : !r8 -> !l8
      %p1 = simulation.logic.binary mul %e, %e : !l8
      %p2 = simulation.logic.binary add %p1, %e : !l8
      %p3 = simulation.logic.binary mul %p2, %p1 : !l8
      %p4 = simulation.logic.binary xor %p3, %p2 : !l8
      %p5 = simulation.logic.binary mul %p4, %p3 : !l8
      %p6 = simulation.logic.binary sub %p5, %p4 : !l8
      simulation.ref.store %p6 to %out : !l8, !r8
      simulation.return
    }

    // A four-state index of two bits selects an element whenever it is known,
    // which the check of the copy establishes.
    // ACTIVATION-LABEL: simulation.func @valid_if_known
    // ACTIVATION: schedule.known.roots
    // ACTIVATION-NOT: schedule.known.value
    // ACTIVATION: simulation.ref.load %{{.*}} {schedule.native.known_read} : !simulation.ref<!simulation.unpacked_array
    // ACTIVATION-NOT: schedule.known.value
    // ACTIVATION: %[[SLOT:.*]] = simulation.ref.array_element
    // ACTIVATION-NEXT: %[[ELEMENT:.*]] = simulation.ref.load %[[SLOT]]
    // ACTIVATION-NEXT: %[[BITS:.*]] = simulation.logic.to_bits %[[ELEMENT]]
    // ACTIVATION-NEXT: arith.muli %[[BITS]], %[[BITS]]
    // ACTIVATION-NOT: schedule.known.value
    // REGION-LABEL: simulation.func @valid_if_known
    // REGION: schedule.known.value
    // REGION: simulation.ref.load %{{.*}} -> !simulation.logic<8>
    // REGION: arith.extui
    // REGION: %[[SLOT:.*]] = simulation.ref.array_element
    // REGION-NEXT: %[[ELEMENT:.*]] = simulation.ref.load %[[SLOT]]
    // REGION-NEXT: %[[BITS:.*]] = simulation.logic.to_bits %[[ELEMENT]]
    // REGION: arith.muli
    simulation.func @valid_if_known(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %root = simulation.context.storage %ctx[0] : !slot
      %i = simulation.context.storage %ctx[4] : !simulation.ref<!l2>
      %out = simulation.context.storage %ctx[3] : !r8
      %value = simulation.ref.load %root : !slot -> !array
      %copy = simulation.ref.alloc %value : !array -> !slot
      %index = simulation.ref.load %i : !simulation.ref<!l2> -> !l2
      %wide = simulation.logic.resize %index signed = false : !l2 -> !l8
      %element = simulation.ref.array_element %copy[%wide] : (!slot, !l8) -> !r8
      %e = simulation.ref.load %element : !r8 -> !l8
      %p1 = simulation.logic.binary mul %e, %e : !l8
      %p2 = simulation.logic.binary add %p1, %e : !l8
      %p3 = simulation.logic.binary mul %p2, %p1 : !l8
      %p4 = simulation.logic.binary xor %p3, %p2 : !l8
      %p5 = simulation.logic.binary mul %p4, %p3 : !l8
      %p6 = simulation.logic.binary sub %p5, %p4 : !l8
      simulation.ref.store %p6 to %out : !l8, !r8
      simulation.return
    }
  }
}
