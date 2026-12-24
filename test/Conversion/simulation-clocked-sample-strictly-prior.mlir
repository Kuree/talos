// RUN: talos-opt %s | talos-opt | FileCheck %s --check-prefix=IR
// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=LLVM

// With strictly_prior the ages count from the last sample of an earlier time
// step, for a reader that may run after the sampler, as $strobe does (IEEE
// 1800-2023 16.9.3). A bit in the age tells the runtime.
// IR: simulation.assert.clocked_sample_read %{{.+}} id 50 depth 2 age 1 strictly_prior
// LLVM: %[[AGE:.+]] = llvm.mlir.constant(-9223372036854775807 : i64) : i64
// LLVM: llvm.call @talos_rt_v1_clocked_sample_read({{.+}}, %[[AGE]],

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @strictly_prior {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.storage.decl 0 in 0 : i8 design hierarchy "top.o"
    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %out = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %prior = simulation.assert.clocked_sample_read %ctx id 50 depth 2 age 1
          strictly_prior : (!simulation.context) -> i8
      simulation.ref.store %prior to %out : i8, !simulation.ref<i8>
      simulation.return
    }
  }
}
