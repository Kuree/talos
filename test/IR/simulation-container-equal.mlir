// RUN: talos-opt %s | talos-opt | FileCheck %s
// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' | FileCheck %s --check-prefix=BYTECODE

// One runtime call compares all elements, also those of nested queues
// (IEEE 1800-2023 7.10, 11.4.5).

!row = !simulation.queue<i32, 0>
!rows = !simulation.queue<!row, 0>
!words = !simulation.dynamic_array<!simulation.logic<5>>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @container_equal {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.compare"
    // CHECK-LABEL: simulation.func @compare
    // CHECK: simulation.container.equal %{{.*}}, %{{.*}} : !simulation.queue<!simulation.queue<i32, 0>, 0>, !simulation.queue<!simulation.queue<i32, 0>, 0>
    // CHECK: simulation.container.equal case %{{.*}}, %{{.*}} : !simulation.dynamic_array<!simulation.logic<5>>, !simulation.dynamic_array<!simulation.logic<5>>
    // NATIVE: llvm.call @talos_rt_v1_container_equal(%{{.*}}, %{{.*}}, %{{.*}}) : (!llvm.ptr, !llvm.ptr, i32) -> i32
    // NATIVE: llvm.call @talos_rt_v1_container_equal(%{{.*}}, %{{.*}}, %{{.*}}) : (!llvm.ptr, !llvm.ptr, i32) -> i32
    // BYTECODE: runtime.bytecode_image
    simulation.func @compare(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !rows {simulation.capture_kind = 1 : i32},
        %b: !rows {simulation.capture_kind = 1 : i32},
        %c: !words {simulation.capture_kind = 1 : i32},
        %d: !words {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %rows = simulation.container.equal %a, %b : !rows, !rows
      %words = simulation.container.equal case %c, %d : !words, !words
      simulation.return
    }
  }
}
