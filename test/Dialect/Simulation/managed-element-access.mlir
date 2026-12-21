// RUN: talos-opt %s -split-input-file -verify-diagnostics | talos-opt -split-input-file | FileCheck %s

!row = !simulation.unpacked_array<3 : 0 x i8>
!rows = !simulation.unpacked_array<0 : 9 x !row>
!field = !simulation.managed_ref<!rows, @K>

// CHECK-LABEL: func.func @access
func.func @access(%field: !field, %i: i32, %v: i8) {
  // CHECK: %{{.*}} = simulation.managed.element_load %{{.*}}[2, %{{.*}}] indices(i32) : !simulation.managed_ref<{{.*}}> -> i8
  %element = simulation.managed.element_load %field[2, %i] indices(i32) : !field -> i8
  // CHECK: simulation.managed.element_store %{{.*}} into %{{.*}}[3] : !simulation.unpacked_array<3 : 0 x i8>, !simulation.managed_ref<
  %row = simulation.managed.element_load %field[1] : !field -> !row
  simulation.managed.element_store %row into %field[3] : !row, !field
  return
}

!pair = !simulation.unpacked_union<fields = [
  #simulation.field<name = "a", type = !rows, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i32, ordinal = 1, packedOffset = 0>
], isTagged = false>

// CHECK-LABEL: func.func @union
func.func @union(%field: !simulation.managed_ref<!pair, @K>) {
  // CHECK: simulation.managed.element_load %{{.*}}[0, 9, 3] : !simulation.managed_ref<{{.*}}> -> i8
  %element = simulation.managed.element_load %field[0, 9, 3] : !simulation.managed_ref<!pair, @K> -> i8
  return
}

// -----

!rows = !simulation.unpacked_array<0 : 9 x i8>
!field = !simulation.managed_ref<!rows, @K>

func.func @range(%field: !field) {
  // expected-error @+1 {{path step is out of range}}
  %element = simulation.managed.element_load %field[10] : !field -> i8
  return
}

// -----

!rows = !simulation.unpacked_array<0 : 9 x i8>
!field = !simulation.managed_ref<!rows, @K>

func.func @type(%field: !field, %v: i16) {
  // expected-error @+1 {{value type must match the selected subelement}}
  simulation.managed.element_store %v into %field[1] : i16, !field
  return
}
