// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// A replicated packed value wider than 128 bits is kept in memory. A
// nonblocking assignment passes that memory to the runtime, not the address of
// a slot that holds its address (IEEE 1800-2023 10.4.2).

!entry = !simulation.packed_array<127 : 0 x !simulation.logic<1>>
!table = !simulation.packed_array<15 : 0 x !entry>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu"
} {
  simulation.design @packed_splat_nba {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "packed_splat_nba.clear"

    simulation.func @clear(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %table: !simulation.ref<!table> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %zero = simulation.logic.constant 0 : i128, 0 : i128 : !simulation.logic<128>
      %entry = simulation.packed.unflatten %zero : (!simulation.logic<128>) -> !entry
      %value = simulation.aggregate.splat %entry : (!entry) -> !table
      simulation.nba.enqueue %value to %table : (!table, !simulation.ref<!table>) -> ()
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @clear(
// CHECK-NOT: x !llvm.ptr
// CHECK: %[[UNKNOWN:.*]] = llvm.alloca %{{.*}} x i8 {alignment = 8 : i64}
// CHECK: %[[VALUE:.*]] = llvm.alloca %{{.*}} x i8 {alignment = 8 : i64}
// CHECK-NOT: x !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_scheduler_nba({{.*}}%[[VALUE]], %[[UNKNOWN]]{{.*}})
