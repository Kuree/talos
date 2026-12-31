// RUN: talos-opt %s --split-input-file \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   --canonicalize --cse | FileCheck %s

// IEEE 1800-2023 6.6.1, 28.12: two-state masked high-Z drivers use paired
// (strong0, highz1) and (highz0, strong1) strength banks. Up to four logical
// drivers (eight banks, matching four four-state drivers' eight planes) resolve
// inline; five or more logical drivers outline to a shared helper. Only three
// or more logical drivers emit the unchanged-value skip branch.

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.two_state
} {
  simulation.design @five_bank_pairs_outlined {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "drive0"
    simulation.code_unit.decl 2 in 0 function hierarchy "drive1"
    simulation.net.decl 0 in 0 : i64 design
    simulation.driver.decl 0 in 0 drives 0 : i64 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 0 : i64}
    simulation.driver.decl 1 in 0 drives 0 : i64 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 0 : i64}
    simulation.driver.decl 2 in 0 drives 0 : i64 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 2 : i64}
    simulation.driver.decl 3 in 0 drives 0 : i64 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 2 : i64}
    simulation.driver.decl 4 in 0 drives 0 : i64 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 4 : i64}
    simulation.driver.decl 5 in 0 drives 0 : i64 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 4 : i64}
    simulation.driver.decl 6 in 0 drives 0 : i64 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 6 : i64}
    simulation.driver.decl 7 in 0 drives 0 : i64 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 6 : i64}
    simulation.driver.decl 8 in 0 drives 0 : i64 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 8 : i64}
    simulation.driver.decl 9 in 0 drives 0 : i64 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 8 : i64}

    simulation.func @drive0(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %lo: i64 {simulation.capture_kind = 2 : i32},
        %hi: i64 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %b0 = simulation.context.driver %ctx[0] : !simulation.driver<i64>
      %b1 = simulation.context.driver %ctx[1] : !simulation.driver<i64>
      simulation.driver.drive %b0 = %lo {schedule.defer_net_resolution} :
          !simulation.driver<i64>, i64
      simulation.driver.drive %b1 = %hi : !simulation.driver<i64>, i64
      simulation.return
    }
    simulation.func @drive1(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %lo: i64 {simulation.capture_kind = 2 : i32},
        %hi: i64 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %b0 = simulation.context.driver %ctx[2] : !simulation.driver<i64>
      %b1 = simulation.context.driver %ctx[3] : !simulation.driver<i64>
      simulation.driver.drive %b0 = %lo {schedule.defer_net_resolution} :
          !simulation.driver<i64>, i64
      simulation.driver.drive %b1 = %hi : !simulation.driver<i64>, i64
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

// CHECK-LABEL: llvm.func internal @__talos_resolve_net_chunk_0() -> !llvm.struct<(i64, i64)>
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.return

// -----

// Four logical two-state drivers (eight banks) resolve inline at 128 bits while
// keeping the unchanged-driver skip branch.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.two_state
} {
  simulation.design @four_bank_pairs_inlined {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "drive4_0"
    simulation.code_unit.decl 2 in 0 function hierarchy "drive4_1"
    simulation.net.decl 0 in 0 : i128 design <{resolution_kind = 6 : i32}>
    simulation.driver.decl 0 in 0 drives 0 : i128 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 0 : i64}
    simulation.driver.decl 1 in 0 drives 0 : i128 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 0 : i64}
    simulation.driver.decl 2 in 0 drives 0 : i128 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 2 : i64}
    simulation.driver.decl 3 in 0 drives 0 : i128 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 2 : i64}
    simulation.driver.decl 4 in 0 drives 0 : i128 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 4 : i64}
    simulation.driver.decl 5 in 0 drives 0 : i128 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 4 : i64}
    simulation.driver.decl 6 in 0 drives 0 : i128 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 6 : i64}
    simulation.driver.decl 7 in 0 drives 0 : i128 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 6 : i64}

    simulation.func @drive4_0(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %lo: i128 {simulation.capture_kind = 2 : i32},
        %hi: i128 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %b0 = simulation.context.driver %ctx[0] : !simulation.driver<i128>
      %b1 = simulation.context.driver %ctx[1] : !simulation.driver<i128>
      simulation.driver.drive %b0 = %lo {schedule.defer_net_resolution} :
          !simulation.driver<i128>, i128
      simulation.driver.drive %b1 = %hi : !simulation.driver<i128>, i128
      simulation.return
    }
    simulation.func @drive4_1(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %lo: i128 {simulation.capture_kind = 2 : i32},
        %hi: i128 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %b0 = simulation.context.driver %ctx[2] : !simulation.driver<i128>
      %b1 = simulation.context.driver %ctx[3] : !simulation.driver<i128>
      simulation.driver.drive %b0 = %lo {schedule.defer_net_resolution} :
          !simulation.driver<i128>, i128
      simulation.driver.drive %b1 = %hi : !simulation.driver<i128>, i128
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @drive4_0
// CHECK-NOT: llvm.call @__talos_resolve_net_chunk
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.cond_br %{{.*}}, ^[[RESOLVE4:bb[0-9]+]], ^[[SKIP4:bb[0-9]+]]
// CHECK: ^[[RESOLVE4]]:
// CHECK-NOT: llvm.call @__talos_resolve_net_chunk
// CHECK: llvm.return

// -----

// Two logical two-state drivers (four banks) resolve inline without the
// unchanged-value branch.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.two_state
} {
  simulation.design @two_bank_pairs_direct {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "drive2_0"
    simulation.net.decl 0 in 0 : i128 design <{resolution_kind = 6 : i32}>
    simulation.driver.decl 0 in 0 drives 0 : i128 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 0 : i64}
    simulation.driver.decl 1 in 0 drives 0 : i128 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 0 : i64}
    simulation.driver.decl 2 in 0 drives 0 : i128 design <{
      strength0 = 6 : i32, strength1 = 0 : i32
    }> {simulation.strength_bank = 0 : i32, simulation.strength_group = 2 : i64}
    simulation.driver.decl 3 in 0 drives 0 : i128 design <{
      strength0 = 0 : i32, strength1 = 6 : i32
    }> {simulation.strength_bank = 1 : i32, simulation.strength_group = 2 : i64}

    simulation.func @drive2_0(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %lo: i128 {simulation.capture_kind = 2 : i32},
        %hi: i128 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %b0 = simulation.context.driver %ctx[0] : !simulation.driver<i128>
      %b1 = simulation.context.driver %ctx[1] : !simulation.driver<i128>
      simulation.driver.drive %b0 = %lo {schedule.defer_net_resolution} :
          !simulation.driver<i128>, i128
      simulation.driver.drive %b1 = %hi : !simulation.driver<i128>, i128
      simulation.return
    }
  }
}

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

// -----

// Without native.two_state, five four-state drivers still outline at the
// four-driver threshold.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @five_four_state_outlined {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "drive4s_0"
    simulation.code_unit.decl 2 in 0 function hierarchy "drive4s_1"
    simulation.net.decl 0 in 0 : !simulation.logic<64> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<64> design
    simulation.driver.decl 1 in 0 drives 0 : !simulation.logic<64> design
    simulation.driver.decl 2 in 0 drives 0 : !simulation.logic<64> design
    simulation.driver.decl 3 in 0 drives 0 : !simulation.logic<64> design
    simulation.driver.decl 4 in 0 drives 0 : !simulation.logic<64> design

    simulation.func @drive4s_0(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.logic<64> {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %d0 = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.logic<64>>
      simulation.driver.drive %d0 = %v : !simulation.driver<!simulation.logic<64>>, !simulation.logic<64>
      simulation.return
    }
    simulation.func @drive4s_1(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.logic<64> {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %d1 = simulation.context.driver %ctx[1] : !simulation.driver<!simulation.logic<64>>
      simulation.driver.drive %d1 = %v : !simulation.driver<!simulation.logic<64>>, !simulation.logic<64>
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @drive4s_0
// CHECK: llvm.call @__talos_resolve_net_chunk_0() : () -> !llvm.struct<(i64, i64)>
// CHECK: llvm.return
