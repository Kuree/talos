// RUN: talos-opt %s --split-input-file \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines --canonicalize --cse \
// RUN:   | FileCheck %s

// IEEE 1800-2023 6.6.1, 28.12: strong wire drivers resolve word-wise from
// (~v, v ^ u) pairs even above four drivers, sharing one resolver helper across
// multiple drive sites so compile cost stays linear in the driver count.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @six_strong_wire {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "drive0"
    simulation.code_unit.decl 2 in 0 function hierarchy "drive1"
    simulation.net.decl 0 in 0 : !simulation.logic<64> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<64> design
    simulation.driver.decl 1 in 0 drives 0 : !simulation.logic<64> design
    simulation.driver.decl 2 in 0 drives 0 : !simulation.logic<64> design
    simulation.driver.decl 3 in 0 drives 0 : !simulation.logic<64> design
    simulation.driver.decl 4 in 0 drives 0 : !simulation.logic<64> design
    simulation.driver.decl 5 in 0 drives 0 : !simulation.logic<64> design
    simulation.func @drive0(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: !simulation.logic<64> {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %driver = simulation.context.driver %ctx[0] :
          !simulation.driver<!simulation.logic<64>>
      simulation.driver.drive %driver = %value :
          !simulation.driver<!simulation.logic<64>>, !simulation.logic<64>
      simulation.return
    }
    simulation.func @drive1(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: !simulation.logic<64> {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %driver = simulation.context.driver %ctx[1] :
          !simulation.driver<!simulation.logic<64>>
      simulation.driver.drive %driver = %value :
          !simulation.driver<!simulation.logic<64>>, !simulation.logic<64>
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @drive0
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.call @__talos_resolve_net_chunk_0() : () -> !llvm.struct<(i64, i64)>
// CHECK: llvm.call @talos_rt_v1_scheduler_static_transition
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @drive1
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.call @__talos_resolve_net_chunk_0() : () -> !llvm.struct<(i64, i64)>
// CHECK: llvm.call @talos_rt_v1_scheduler_static_transition
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.return

// CHECK-LABEL: llvm.func internal @__talos_resolve_net_chunk_0() -> !llvm.struct<(i64, i64)>
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.return

// -----

// IEEE 1800-2023 6.6.5, 28.10: strong drivers on tri0/tri1 and pullup/pulldown
// resolve word-wise across 65 bits (one i64 chunk and one i1 chunk).
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @five_tri1_pull {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "drive_tri1"
    simulation.net.decl 0 in 0 : !simulation.logic<65> design <{
      resolution_kind = 6 : i32
    }>
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<65> design
    simulation.driver.decl 1 in 0 drives 0 : !simulation.logic<65> design
    simulation.driver.decl 2 in 0 drives 0 : !simulation.logic<65> design
    simulation.driver.decl 3 in 0 drives 0 : !simulation.logic<65> design
    simulation.driver.decl 4 in 0 drives 0 : !simulation.logic<65> design <{
      strength0 = 5 : i32, strength1 = 5 : i32
    }>
    simulation.func @drive_tri1(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: !simulation.logic<65> {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %driver = simulation.context.driver %ctx[0] :
          !simulation.driver<!simulation.logic<65>>
      simulation.driver.drive %driver = %value :
          !simulation.driver<!simulation.logic<65>>, !simulation.logic<65>
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @drive_tri1
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK-COUNT-2: llvm.call @talos_rt_v1_scheduler_static_transition
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_static_transition
// CHECK-NOT: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.return

// -----

// IEEE 1800-2023 6.6.4: trireg retains charge storage on the scalar resolver.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @trireg_keeps_scalar {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "drive_trireg"
    simulation.net.decl 0 in 0 : !simulation.logic<1> design <{
      resolution_kind = 9 : i32
    }>
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<1> design
    simulation.driver.decl 1 in 0 drives 0 : !simulation.logic<1> design
    simulation.driver.decl 2 in 0 drives 0 : !simulation.logic<1> design
    simulation.driver.decl 3 in 0 drives 0 : !simulation.logic<1> design
    simulation.driver.decl 4 in 0 drives 0 : !simulation.logic<1> design
    simulation.func @drive_trireg(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: !simulation.logic<1> {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %driver = simulation.context.driver %ctx[0] :
          !simulation.driver<!simulation.logic<1>>
      simulation.driver.drive %driver = %value :
          !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @drive_trireg
// CHECK-COUNT-6: llvm.call @talos_rt_v1_strength_resolve_kind
// CHECK: llvm.return
