// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.two_state}"},simulation.design(talos-sim-build-compute-graph),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=TWO --implicit-check-not=__talos_state_marks --implicit-check-not=native_state_bind_marks
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=FOUR

// The guard word isn't copied. One plane of 16 blocks fits the full-copy
// budget. Two planes of the same size share a single set of marks.
// TWO: llvm.mlir.global internal @__talos_state_value() {{.*}} !llvm.array<2056 x i8>
// TWO: llvm.call @talos_rt_v1_scheduler_install_aot
// FOUR: llvm.mlir.global internal @__talos_state_marks(
// FOUR: llvm.call @talos_rt_v1_scheduler_install_aot
// FOUR: llvm.call @talos_rt_v1_native_state_bind_marks
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @size {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.storage.decl 0 in 0 : !simulation.unpacked_array<0 : 511 x i32> design hierarchy "top.data"
    simulation.func @__talos_root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}
