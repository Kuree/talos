// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' | FileCheck %s --check-prefix=BYTECODE

// The process tells the runtime where the updates that it schedules are not its
// own (IEEE 1800-2023 9.2.2.2.1).

// NATIVE: llvm.func @talos_rt_v1_process_own_updates(!llvm.ptr, i32)
// NATIVE-LABEL: llvm.func @block
// NATIVE: %[[OWN:.*]] = llvm.zext %{{.*}} : i1 to i32
// NATIVE: llvm.call @talos_rt_v1_process_own_updates(%{{.*}}, %[[OWN]]) : (!llvm.ptr, i32) -> ()

// The image names TALOS_RT_INTRINSIC_V1_PROCESS_OWN_UPDATES (0x0001026f).
// BYTECODE: runtime.bytecode_image = array<i8:
// BYTECODE-SAME: 111, 2, 1, 0,

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @own_updates {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.block"

    simulation.func @block(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %own = simulation.ref.load %ref : !simulation.ref<i1> -> i1
      simulation.process.own_updates %own
      simulation.return
    }
  }
}
