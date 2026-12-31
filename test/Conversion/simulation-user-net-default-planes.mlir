// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// Both the net and its contribution use the type default (6.7.3). The
// ordinary wire at the end still starts at Z.
!pa = !simulation.packed_array<16 : 0 x i1>
!ps = !simulation.packed_struct<[
  #simulation.field<name = "x", type = !simulation.logic<73>, ordinal = 0, packedOffset = 0>]>
!pu = !simulation.packed_union<fields = [
  #simulation.field<name = "x", type = i141, ordinal = 0, packedOffset = 0>], isTagged = false, tagBits = 0>
!a = !simulation.unpacked_array<0 : 2 x f32>
!s = !simulation.unpacked_struct<[
  #simulation.field<name = "r", type = f64, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "n", type = i32, ordinal = 1, packedOffset = 0, initializer = #simulation.frozen_constant<value = [7 : i32, 0 : i32], isSigned = true> : i32>,
  #simulation.field<name = "v", type = !simulation.logic<53>, ordinal = 2, packedOffset = 0>]>
!u = !simulation.unpacked_union<fields = [
  #simulation.field<name = "s", type = !s, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "r", type = f64, ordinal = 1, packedOffset = 0>], isTagged = false>

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
                   llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @defaults {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : f64 design
    simulation.driver.decl 0 in 0 drives 0 : f64 design
    simulation.net.decl 1 in 0 : f32 design {simulation.user_defined_net}
    simulation.driver.decl 1 in 0 drives 1 : f32 design
    simulation.net.decl 2 in 0 : !pa design {simulation.user_defined_net}
    simulation.driver.decl 2 in 0 drives 2 : !pa design
    simulation.net.decl 3 in 0 : !ps design {simulation.user_defined_net}
    simulation.driver.decl 3 in 0 drives 3 : !ps design
    simulation.net.decl 4 in 0 : !pu design {simulation.user_defined_net}
    simulation.driver.decl 4 in 0 drives 4 : !pu design
    simulation.net.decl 5 in 0 : !a design {simulation.user_defined_net}
    simulation.driver.decl 5 in 0 drives 5 : !a design
    simulation.net.decl 6 in 0 : !s design {simulation.user_defined_net}
    simulation.driver.decl 6 in 0 drives 6 : !s design
    simulation.net.decl 7 in 0 : !u design {simulation.user_defined_net}
    simulation.driver.decl 7 in 0 drives 7 : !u design
    simulation.net.decl 8 in 0 : !simulation.logic<1> design
    simulation.driver.decl 8 in 0 drives 8 : !simulation.logic<1> design
  }
}

// Each group gives the offset, length, value bit and unknown bit.
// CHECK: @__talos_state_initializers_v1(dense<[256, 73, 0, 1, 336, 73, 0, 1,
// CHECK-SAME: 960, 3, 1, 0, 992, 53, 0, 1, 1152, 3, 1, 0, 1184, 53, 0, 1,
// CHECK-SAME: 1344, 3, 1, 0, 1376, 53, 0, 1, 1536, 3, 1, 0, 1568, 53, 0, 1,
// CHECK-SAME: 1664, 1, 1, 1, 1672, 1, 1, 1]>
