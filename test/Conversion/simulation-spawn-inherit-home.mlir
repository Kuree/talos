// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s --check-prefix=BYTECODE

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @spawn {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 fork hierarchy "spawn.child"
    simulation.code_unit.decl 2 in 0 task hierarchy "spawn.parent"
    simulation.func private @child(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 13 : i32}> attributes {schedule.inherit_home} {
      simulation.return
    }
    simulation.func @parent(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 12 : i32}> {
      %p = simulation.spawn @child(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
  }
}
// NATIVE-LABEL: llvm.mlir.global internal constant @child.__talos_spawn_plan
// NATIVE: %[[OPTIONS:.*]] = llvm.mlir.constant(16 : i32)
// NATIVE-NEXT: llvm.insertvalue %[[OPTIONS]], %{{.*}}[11]
// BYTECODE: intrinsic {{.*}}id=0x0001025e
