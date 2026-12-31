// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(talos-sim-merge-unit-outlines),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s '--encode-talos-sim-to-bytecode=vpi=off' | FileCheck %s --check-prefix=BYTECODE

// Verify that schedule.detached_random encodes TALOS_RT_SCHEDULE_DETACHED_RANDOM
// (512) plus NO_RANDOM_STREAM (1024) for an empty helper. A helper that
// takes its handle keeps TALOS_RT_SCHEDULE_DETACHED_CONTROLS alone
// (64), and an ordinary user fork leaves both bits clear (0) in the native
// spawn plan, while bytecode encoding accepts all three.

// NATIVE-LABEL: llvm.mlir.global internal constant @detached_random_fork.__talos_spawn_plan
// NATIVE: %[[DR_FLAGS:.*]] = llvm.mlir.constant(1536 : i32)
// NATIVE-NEXT: llvm.insertvalue %[[DR_FLAGS]], {{.*}}[6]

// NATIVE-LABEL: llvm.mlir.global internal constant @detached_controls_fork.__talos_spawn_plan
// NATIVE: %[[DC_FLAGS:.*]] = llvm.mlir.constant(64 : i32)
// NATIVE-NEXT: llvm.insertvalue %[[DC_FLAGS]], {{.*}}[6]

// NATIVE-LABEL: llvm.mlir.global internal constant @plain_fork.__talos_spawn_plan
// NATIVE: %[[PLAIN_FLAGS:.*]] = llvm.mlir.constant(0 : i32)
// NATIVE-NEXT: llvm.insertvalue %[[PLAIN_FLAGS]], {{.*}}[6]

// BYTECODE: simulation.design @detached_random_flags

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @detached_random_flags {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 fork hierarchy "plain_fork" <{internal}>
    simulation.code_unit.decl 3 in 0 fork hierarchy "detached_controls_fork" <{internal}>
    simulation.code_unit.decl 4 in 0 fork hierarchy "detached_random_fork" <{internal}>

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @plain_fork(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @detached_controls_fork(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @detached_random_fork(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @plain_fork(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64, home_region = 2 : i32, internal}> {
      simulation.return
    }

    simulation.func private @detached_controls_fork(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, internal}>
        attributes {schedule.detached_controls} {
      %self = simulation.process.current
      simulation.return
    }

    simulation.func private @detached_random_fork(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, internal}>
        attributes {schedule.detached_random} {
      simulation.return
    }
  }
}
