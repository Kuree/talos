// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' --test-talos-print-bytecode=metadata=true -o /dev/null 2>&1 | FileCheck %s --check-prefix=BC

// IEEE 1800-2023 9.2.2.2.1, 11.5.3: always_comb y = m[-2][3:0]; waits for four
// bits of one element. The wait names the variable too, but only the element
// watch resumes the process: the slot of the variable holds no signal.

// CHECK: %[[KEY:[0-9]+]] = llvm.mlir.constant(-2 : i64) : i64
// CHECK-NEXT: %[[LOW:[0-9]+]] = llvm.mlir.constant(0 : i64) : i64
// CHECK-NEXT: %[[WIDTH:[0-9]+]] = llvm.mlir.constant(4 : i64) : i64
// CHECK-NEXT: %[[FOUR_STATE:[0-9]+]] = llvm.mlir.constant(1 : i32) : i32
// CHECK: %[[TOKEN:[0-9]+]] = llvm.call @talos_rt_v1_element_watch(%{{.*}}, %{{.*}}, %[[KEY]], %[[LOW]], %[[WIDTH]], %[[FOUR_STATE]])
// CHECK-NEXT: %[[NONE:[0-9]+]] = llvm.mlir.constant(0 : i64) : i64
// CHECK: %[[FIRST:[0-9]+]] = llvm.getelementptr %{{.*}}[32]
// CHECK-NEXT: llvm.store %[[TOKEN]], %[[FIRST]]
// CHECK: %[[SECOND:[0-9]+]] = llvm.getelementptr %{{.*}}[48]
// CHECK-NEXT: llvm.store %[[NONE]], %[[SECOND]]

// The kind of the watch, then the key, the lowest bit, the width and the domain.
// BC: constants: 0600000000000000feffffffffffffff000000000000000004000000000000000100000000000000
// BC: site 0: signature=0 {{.*}} inputs=[1, 3, 4, 5, 6, 7] outputs=[2]

!map = !simulation.ref<!simulation.assoc_array<i32, !simulation.logic<8>, true, false>>

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @element {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : !simulation.assoc_array<i32, !simulation.logic<8>, true, false> design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.comb"
    simulation.func @comb(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %map: !map {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 1 : i64, entry_kind = 4 : i32}> {
      cf.br ^wait
    ^wait:
      %watch = simulation.managed.watch element %map element [-2, 0, 4] : !map
      simulation.suspend.any %watch, %map edges [0, 0] to ^wait : !simulation.managed_watch, !map
    }
  }
}
