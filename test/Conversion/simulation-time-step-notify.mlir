// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' \
// RUN:   --test-talos-print-bytecode -o /dev/null 2>&1 \
// RUN:   | FileCheck %s
// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   | FileCheck %s --check-prefix=NATIVE

// Both tiers register the bit that changes as each time step begins (IEEE
// 1800-2023 4.4).
// CHECK: intrinsic {{.*}} id=0x00010266 inputs=1 outputs=0
// CHECK: intrinsic {{.*}} id=0x00010266 inputs=1 outputs=0
// NATIVE-LABEL: llvm.func @root
// NATIVE: %[[LOAD:.+]] = llvm.load
// NATIVE-NEXT: %[[EACH:.+]] = llvm.mlir.constant(0 : i32)
// NATIVE-NEXT: llvm.call @talos_rt_v1_time_step_notify(%[[LOAD]], %{{.+}}, %[[EACH]])
// NATIVE: %[[ONCE:.+]] = llvm.mlir.constant(1 : i32)
// NATIVE-NEXT: llvm.call @talos_rt_v1_time_step_notify(%{{.+}}, %{{.+}}, %[[ONCE]])
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @time_step {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.storage.decl 0 in 0 : i1 design hierarchy "top.step"
    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %step = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      simulation.time_step.notify %step : !simulation.ref<i1>
      simulation.time_step.notify once %step : !simulation.ref<i1>
      simulation.return
    }
  }
}
