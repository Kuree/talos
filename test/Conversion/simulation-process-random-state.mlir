// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' | FileCheck %s --check-prefix=BYTECODE

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @process_random_state {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.parent"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.child"

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %parent = simulation.spawn @parent(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func @parent(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %child = simulation.spawn @child(%ctx) :
          !simulation.context -> !simulation.process
      simulation.suspend.await %child to ^after_child
    ^after_child:
      // Process identity and its two RNG words survive FINISHED as tombstone
      // metadata, so the same typed operations remain valid after await.
      %state, %increment = simulation.process.random_state %child
      simulation.monitor.read random %child : !simulation.process
      simulation.process.set_random_state %child, %state, %increment
      simulation.return
    }

    simulation.func @child(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      simulation.return
    }
  }
}

// NATIVE-DAG: llvm.func @talos_rt_v1_process_random_get(!llvm.ptr, i64, !llvm.ptr) -> i32
// NATIVE-DAG: llvm.func @talos_rt_v1_process_random_set(!llvm.ptr, i64, !llvm.ptr) -> i32
// NATIVE-LABEL: llvm.func @parent
// NATIVE: ^{{.*}}(%[[PROCESS:.*]]: i64):
// NATIVE: %[[GET_STATUS:.*]] = llvm.call @talos_rt_v1_process_random_get({{.*}}, %[[PROCESS]], {{.*}}) : (!llvm.ptr, i64, !llvm.ptr) -> i32
// The process ends at once where the handle is null, as in the bytecode, and
// doesn't run on with a random state of 0 (IEEE 1800-2023 8.4).
// NATIVE-NEXT: %[[OK:.*]] = llvm.mlir.constant(0 : i32)
// NATIVE-NEXT: %[[GOT:.*]] = llvm.icmp "eq" %[[GET_STATUS]], %[[OK]]
// NATIVE-NEXT: llvm.cond_br %[[GOT]], ^[[READ:bb[0-9]+]], ^bb
// NATIVE-NEXT: ^[[READ]]:
// NATIVE: %[[STATE:.*]] = llvm.load {{.*}} : !llvm.ptr -> i64
// NATIVE: %[[INCREMENT:.*]] = llvm.load {{.*}} : !llvm.ptr -> i64
// NATIVE: %[[RANDOM:.*]] = llvm.mlir.constant(4 : i32)
// NATIVE: llvm.call @talos_rt_v1_monitor_read({{.*}}, %[[RANDOM]], %[[PROCESS]], {{.*}})
// NATIVE: llvm.store %[[STATE]], {{.*}} : i64, !llvm.ptr
// NATIVE: llvm.store %[[INCREMENT]], {{.*}} : i64, !llvm.ptr
// NATIVE: %[[SET_STATUS:.*]] = llvm.call @talos_rt_v1_process_random_set({{.*}}, %[[PROCESS]], {{.*}}) : (!llvm.ptr, i64, !llvm.ptr) -> i32
// NATIVE-NEXT: %[[OK2:.*]] = llvm.mlir.constant(0 : i32)
// NATIVE-NEXT: %[[SET:.*]] = llvm.icmp "eq" %[[SET_STATUS]], %[[OK2]]
// NATIVE-NEXT: llvm.cond_br %[[SET]], ^bb

// The append-only process RNG intrinsic IDs are 0x1022e and 0x1022f.
// Their serialized signatures pin the typed two-state ABI:
// get(process)->(state,increment) and set(process,state,increment).
// BYTECODE: runtime.bytecode_image = array<i8:
// BYTECODE-SAME: 46, 2, 1, 0, 1, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0
// A monitor reports the process whose state it reads (21.2.3): one input, and
// the kind 4 as the flags.
// BYTECODE-SAME: 109, 2, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 4, 0, 0, 0
// BYTECODE-SAME: 47, 2, 1, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
