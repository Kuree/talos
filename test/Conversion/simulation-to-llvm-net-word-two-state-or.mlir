// RUN: talos-opt %s --split-input-file \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines --canonicalize --cse \
// RUN:   | FileCheck %s

// With --two-state, a plain shared wire resolves as the bitwise OR of its
// drivers' values without computing conflict unknown bits (IEEE 1800-2023 6.6.1).
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.two_state
} {
  simulation.design @plain_wire_two_state {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "drive0"
    simulation.net.decl 0 in 0 : i8 design
    simulation.driver.decl 0 in 0 drives 0 : i8 design
    simulation.driver.decl 1 in 0 drives 0 : i8 design
    simulation.func @drive0(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: i8 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %driver = simulation.context.driver %ctx[0] : !simulation.driver<i8>
      simulation.driver.drive %driver = %value : !simulation.driver<i8>, i8
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @drive0
// CHECK-NOT: llvm.and %{{.*}}, %{{.*}} : i8
// CHECK-NOT: llvm.xor %{{.*}}, %{{.*}} : i8
// CHECK: llvm.or %{{.*}}, %{{.*}} : i8
// CHECK: llvm.return

// -----

// With --two-state, a tri1 net with masked strength-bank drivers resolves
// released bits to 1 and active equal-strength conflicts to 1 (OR).
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.two_state
} {
  simulation.design @tri1_banks_two_state {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "drive_tri1"
    simulation.net.decl 0 in 0 : i8 design <{resolution_kind = 6 : i32}>
    simulation.driver.decl 0 in 0 drives 0 : i8 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 0 : i64}
    simulation.driver.decl 1 in 0 drives 0 : i8 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 0 : i64}
    simulation.driver.decl 2 in 0 drives 0 : i8 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 2 : i64}
    simulation.driver.decl 3 in 0 drives 0 : i8 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 2 : i64}
    simulation.func @drive_tri1(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %lo: i8 {simulation.capture_kind = 2 : i32},
        %hi: i8 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %b0 = simulation.context.driver %ctx[0] : !simulation.driver<i8>
      %b1 = simulation.context.driver %ctx[1] : !simulation.driver<i8>
      simulation.driver.drive %b0 = %lo {schedule.defer_net_resolution} :
          !simulation.driver<i8>, i8
      simulation.driver.drive %b1 = %hi : !simulation.driver<i8>, i8
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @drive_tri1
// The strong high banks (p1) block the strong low banks (lvP0) on equal-strength
// conflict, and released bits fall through to the implicit pull (1):
// result = p1 | (~lvP0) = p1 | notP0 = hi | other_hi | (lo & other_lo).
// CHECK: %[[LO:.*]] = llvm.and %{{.*}}, %{{.*}} : i8
// CHECK: %[[HI:.*]] = llvm.or %{{.*}}, %{{.*}} : i8
// CHECK: %[[RES:.*]] = llvm.or %[[HI]], %[[LO]] : i8
// CHECK: llvm.return
