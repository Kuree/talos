// RUN: talos-opt %s --talos-sim-plan-native-partitions \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   | FileCheck %s
// RUN: talos-opt %s --talos-sim-plan-native-partitions \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   | talos-translate --mlir-to-llvmir | opt -passes=verify -disable-output

// Native module assembly has textual symbol ownership that the semantic
// planner cannot rewrite safely. Keep compiling on the unsplit path, but do
// not publish a physical manifest that an object emitter could consume.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.module_asm = ["nop"],
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @fallback {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}

// CHECK: module attributes {
// CHECK-SAME: llvm.module_asm = ["nop"]
// CHECK-SAME: native.partition_manifests
// CHECK-NOT: native.physical_partition_manifest
