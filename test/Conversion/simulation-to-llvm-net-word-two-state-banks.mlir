// RUN: talos-opt %s --split-input-file \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   --canonicalize --cse | FileCheck %s

// IEEE 1800-2023 6.6.1, 28.12: two-state masked high-Z drivers use paired
// (strong0, highz1) and (highz0, strong1) strength banks. Up to 4 logical
// drivers (8 banks) resolve inline; >=5 outline to a shared helper; only >=3
// emit the unchanged-value skip branch.
!c = !simulation.context
!d64 = !simulation.driver<i64>
!d128 = !simulation.driver<i128>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", native.two_state} {
  simulation.design @two_state_banks {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "drive0"
    simulation.code_unit.decl 2 in 0 function hierarchy "drive1"
    simulation.code_unit.decl 3 in 0 function hierarchy "drive4_0"
    simulation.code_unit.decl 4 in 0 function hierarchy "drive4_1"
    simulation.code_unit.decl 5 in 0 function hierarchy "drive2_0"
    // Net 0: 5 logical drivers (10 banks) on i64 -> outlined + skip branch.
    simulation.net.decl 0 in 0 : i64 design
    simulation.driver.decl 0 in 0 drives 0 : i64 design <{strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_bank = 0 : i32, simulation.strength_group = 0 : i64}
    simulation.driver.decl 1 in 0 drives 0 : i64 design <{strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_bank = 1 : i32, simulation.strength_group = 0 : i64}
    simulation.driver.decl 2 in 0 drives 0 : i64 design <{strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_bank = 0 : i32, simulation.strength_group = 2 : i64}
    simulation.driver.decl 3 in 0 drives 0 : i64 design <{strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_bank = 1 : i32, simulation.strength_group = 2 : i64}
    simulation.driver.decl 4 in 0 drives 0 : i64 design <{strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_bank = 0 : i32, simulation.strength_group = 4 : i64}
    simulation.driver.decl 5 in 0 drives 0 : i64 design <{strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_bank = 1 : i32, simulation.strength_group = 4 : i64}
    simulation.driver.decl 6 in 0 drives 0 : i64 design <{strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_bank = 0 : i32, simulation.strength_group = 6 : i64}
    simulation.driver.decl 7 in 0 drives 0 : i64 design <{strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_bank = 1 : i32, simulation.strength_group = 6 : i64}
    simulation.driver.decl 8 in 0 drives 0 : i64 design <{strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_bank = 0 : i32, simulation.strength_group = 8 : i64}
    simulation.driver.decl 9 in 0 drives 0 : i64 design <{strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_bank = 1 : i32, simulation.strength_group = 8 : i64}
    // Net 1: 4 logical drivers (8 banks) on i128 -> inline + skip branch.
    simulation.net.decl 1 in 0 : i128 design <{resolution_kind = 6 : i32}>
    simulation.driver.decl 10 in 0 drives 1 : i128 design <{strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_bank = 0 : i32, simulation.strength_group = 10 : i64}
    simulation.driver.decl 11 in 0 drives 1 : i128 design <{strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_bank = 1 : i32, simulation.strength_group = 10 : i64}
    simulation.driver.decl 12 in 0 drives 1 : i128 design <{strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_bank = 0 : i32, simulation.strength_group = 12 : i64}
    simulation.driver.decl 13 in 0 drives 1 : i128 design <{strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_bank = 1 : i32, simulation.strength_group = 12 : i64}
    simulation.driver.decl 14 in 0 drives 1 : i128 design <{strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_bank = 0 : i32, simulation.strength_group = 14 : i64}
    simulation.driver.decl 15 in 0 drives 1 : i128 design <{strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_bank = 1 : i32, simulation.strength_group = 14 : i64}
    simulation.driver.decl 16 in 0 drives 1 : i128 design <{strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_bank = 0 : i32, simulation.strength_group = 16 : i64}
    simulation.driver.decl 17 in 0 drives 1 : i128 design <{strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_bank = 1 : i32, simulation.strength_group = 16 : i64}
    // Net 2: 2 logical drivers (4 banks) on i128 -> direct inline without skip branch.
    simulation.net.decl 2 in 0 : i128 design <{resolution_kind = 6 : i32}>
    simulation.driver.decl 18 in 0 drives 2 : i128 design <{strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_bank = 0 : i32, simulation.strength_group = 18 : i64}
    simulation.driver.decl 19 in 0 drives 2 : i128 design <{strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_bank = 1 : i32, simulation.strength_group = 18 : i64}
    simulation.driver.decl 20 in 0 drives 2 : i128 design <{strength0 = 6 : i32, strength1 = 0 : i32}> {simulation.strength_bank = 0 : i32, simulation.strength_group = 20 : i64}
    simulation.driver.decl 21 in 0 drives 2 : i128 design <{strength0 = 0 : i32, strength1 = 6 : i32}> {simulation.strength_bank = 1 : i32, simulation.strength_group = 20 : i64}

    simulation.func @drive0(%c: !c {simulation.capture_kind = 0 : i32}, %lo: i64 {simulation.capture_kind = 2 : i32}, %hi: i64 {simulation.capture_kind = 2 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %b0 = simulation.context.driver %c[0] : !d64
      %b1 = simulation.context.driver %c[1] : !d64
      simulation.driver.drive %b0 = %lo {schedule.defer_net_resolution} : !d64, i64
      simulation.driver.drive %b1 = %hi : !d64, i64
      simulation.return
    }
    simulation.func @drive1(%c: !c {simulation.capture_kind = 0 : i32}, %lo: i64 {simulation.capture_kind = 2 : i32}, %hi: i64 {simulation.capture_kind = 2 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %b0 = simulation.context.driver %c[2] : !d64
      %b1 = simulation.context.driver %c[3] : !d64
      simulation.driver.drive %b0 = %lo {schedule.defer_net_resolution} : !d64, i64
      simulation.driver.drive %b1 = %hi : !d64, i64
      simulation.return
    }
    simulation.func @drive4_0(%c: !c {simulation.capture_kind = 0 : i32}, %lo: i128 {simulation.capture_kind = 2 : i32}, %hi: i128 {simulation.capture_kind = 2 : i32}) <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %b0 = simulation.context.driver %c[10] : !d128
      %b1 = simulation.context.driver %c[11] : !d128
      simulation.driver.drive %b0 = %lo {schedule.defer_net_resolution} : !d128, i128
      simulation.driver.drive %b1 = %hi : !d128, i128
      simulation.return
    }
    simulation.func @drive4_1(%c: !c {simulation.capture_kind = 0 : i32}, %lo: i128 {simulation.capture_kind = 2 : i32}, %hi: i128 {simulation.capture_kind = 2 : i32}) <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %b0 = simulation.context.driver %c[12] : !d128
      %b1 = simulation.context.driver %c[13] : !d128
      simulation.driver.drive %b0 = %lo {schedule.defer_net_resolution} : !d128, i128
      simulation.driver.drive %b1 = %hi : !d128, i128
      simulation.return
    }
    simulation.func @drive2_0(%c: !c {simulation.capture_kind = 0 : i32}, %lo: i128 {simulation.capture_kind = 2 : i32}, %hi: i128 {simulation.capture_kind = 2 : i32}) <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %b0 = simulation.context.driver %c[18] : !d128
      %b1 = simulation.context.driver %c[19] : !d128
      simulation.driver.drive %b0 = %lo {schedule.defer_net_resolution} : !d128, i128
      simulation.driver.drive %b1 = %hi : !d128, i128
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @drive0
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: %[[C0:.*]] = llvm.icmp "ne" %{{.*}}, %arg1 : i64
// CHECK: %[[R0:.*]] = llvm.or %[[C0]], %{{.*}} : i1
// CHECK: %[[C1:.*]] = llvm.icmp "ne" %{{.*}}, %arg2 : i64
// CHECK: %[[R1:.*]] = llvm.or %[[C1]], %{{.*}} : i1
// CHECK: %[[ANY:.*]] = llvm.or %[[R0]], %[[R1]] : i1
// CHECK: llvm.cond_br %[[ANY]], ^[[RESOLVE:bb[0-9]+]], ^[[SKIP:bb[0-9]+]]
// CHECK: ^[[RESOLVE]]:
// CHECK: llvm.call @__talos_resolve_net_chunk_0() : () -> !llvm.struct<(i64, i64)>
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @drive4_0
// CHECK-NOT: llvm.call @__talos_resolve_net_chunk
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.cond_br %{{.*}}, ^[[RESOLVE4:bb[0-9]+]], ^[[SKIP4:bb[0-9]+]]
// CHECK: ^[[RESOLVE4]]:
// CHECK-NOT: llvm.call @__talos_resolve_net_chunk
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @drive2_0
// CHECK-NOT: llvm.icmp "ne" %{{.*}}, %arg1
// CHECK-NOT: llvm.icmp "ne" %{{.*}}, %arg2
// CHECK-NOT: llvm.call @__talos_resolve_net_chunk
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.store %arg1, %{{.*}} : i128, !llvm.ptr
// CHECK: llvm.store %arg2, %{{.*}} : i128, !llvm.ptr
// CHECK-NOT: llvm.cond_br
// CHECK: llvm.store %{{.*}}, %{{.*}} : i64, !llvm.ptr
// CHECK: llvm.return

// CHECK-LABEL: llvm.func internal @__talos_resolve_net_chunk_0() -> !llvm.struct<(i64, i64)>
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.return

// -----

// Without native.two_state, five four-state drivers still outline at the four-driver threshold.
!c = !simulation.context
!l64 = !simulation.logic<64>
!dl64 = !simulation.driver<!l64>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @five_four_state_outlined {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "drive4s_0"
    simulation.code_unit.decl 2 in 0 function hierarchy "drive4s_1"
    simulation.net.decl 0 in 0 : !l64 design
    simulation.driver.decl 0 in 0 drives 0 : !l64 design
    simulation.driver.decl 1 in 0 drives 0 : !l64 design
    simulation.driver.decl 2 in 0 drives 0 : !l64 design
    simulation.driver.decl 3 in 0 drives 0 : !l64 design
    simulation.driver.decl 4 in 0 drives 0 : !l64 design
    simulation.func @drive4s_0(%c: !c {simulation.capture_kind = 0 : i32}, %v: !l64 {simulation.capture_kind = 2 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %d0 = simulation.context.driver %c[0] : !dl64
      simulation.driver.drive %d0 = %v : !dl64, !l64
      simulation.return
    }
    simulation.func @drive4s_1(%c: !c {simulation.capture_kind = 0 : i32}, %v: !l64 {simulation.capture_kind = 2 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %d1 = simulation.context.driver %c[1] : !dl64
      simulation.driver.drive %d1 = %v : !dl64, !l64
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @drive4s_0
// CHECK: llvm.call @__talos_resolve_net_chunk_0() : () -> !llvm.struct<(i64, i64)>
// CHECK: llvm.return
