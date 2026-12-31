// RUN: talos-opt %s | FileCheck %s

// An invalid key of an array with two-state element keys carries its own
// unknown plane (7.8.5). All lookup operations accept that plane.
!key = !simulation.unpacked_struct<[
  #simulation.field<name = "field", type = i32, ordinal = 0, packedOffset = 0>]>
!array = !simulation.assoc_array<!key, i32, false, false>
module {
  func.func @invalid(%a: !array) {
    %x = simulation.logic.constant 0 : i32, -1 : i32 : !simulation.logic<32>
    %read = simulation.assoc.read %a, %x : (!array, !simulation.logic<32>) -> i32
    simulation.assoc.write %a, %x, %read : (!array, !simulation.logic<32>, i32) -> ()
    %exists = simulation.assoc.exists %a, %x : (!array, !simulation.logic<32>) -> i1
    simulation.assoc.delete %a, %x : (!array, !simulation.logic<32>) -> ()
    return
  }
}
// CHECK: simulation.assoc.read
// CHECK: simulation.assoc.write
// CHECK: simulation.assoc.exists
// CHECK: simulation.assoc.delete
