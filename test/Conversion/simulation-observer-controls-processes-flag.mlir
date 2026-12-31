// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 4.5, 9.4.3: a waiting process evaluates its event expression
// when it runs. An observer that may control a process (9.6, 9.7), here one
// calling a function that kills one, carries
// TALOS_RT_OBSERVER_CONTROLS_PROCESSES (16): its computed waiter evaluates it
// as itself rather than inside the publication of a write. An observer that
// only reads state does not. One marked `simulation.observer_reads_only`
// carries TALOS_RT_OBSERVER_READS_ONLY (32). One marked
// `simulation.observer_follows_time`, a $monitor argument that uses the time
// (21.2.3), carries TALOS_RT_OBSERVER_FOLLOWS_TIME (8), and one marked
// `simulation.observer_has_effects`, for example an argument that reads a file,
// carries TALOS_RT_OBSERVER_HAS_EFFECTS (128).

module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "aarch64-unknown-linux-gnu"} {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.process design hierarchy "d.p" debug "p"
    simulation.storage.decl 1 in 0 : !simulation.logic<1> design hierarchy "d.go" debug "go"
    simulation.code_unit.decl 1 in 0 function hierarchy "d.die"
    simulation.code_unit.decl 2 in 0 observer hierarchy "d.kills"
    simulation.code_unit.decl 3 in 0 observer hierarchy "d.reads"
    simulation.code_unit.decl 4 in 0 observer hierarchy "d.time"
    simulation.code_unit.decl 5 in 0 observer hierarchy "d.effect"
    simulation.func private @die(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      simulation.process.control kill %target to ^done
    ^done:
      simulation.return
    }
    simulation.func private @kills(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %p: !simulation.ref<!simulation.process> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        -> i1 <{code_unit_id = 2 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> attributes {schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.observer_result = 2 : i32} {
      %target = simulation.ref.load %p : !simulation.ref<!simulation.process> -> !simulation.process
      simulation.call @die(%ctx, %target) : (!simulation.context, !simulation.process) -> ()
      %true = arith.constant true
      simulation.return %true : i1
    }
    simulation.func private @reads(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %go: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        -> !simulation.logic<1> <{code_unit_id = 3 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> attributes {schedule.observer_four_state = true, schedule.observer_width = 1 : i32, simulation.observer_reads_only, simulation.observer_result = 1 : i32} {
      %v = simulation.ref.load %go : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      simulation.return %v : !simulation.logic<1>
    }
    simulation.func private @time(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        -> i64 <{code_unit_id = 4 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> attributes {schedule.observer_four_state = false, schedule.observer_width = 64 : i32, simulation.observer_follows_time, simulation.observer_result = 1 : i32} {
      %t = simulation.time.now %ctx
      simulation.return %t : i64
    }
    simulation.func private @effect(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        -> i1 <{code_unit_id = 5 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> attributes {schedule.observer_four_state = false, schedule.observer_width = 1 : i32, simulation.observer_has_effects, simulation.observer_result = 1 : i32} {
      %true = arith.constant true
      simulation.return %true : i1
    }
  }
}

// CHECK-LABEL: llvm.mlir.global internal constant @__talos_observers_v1
// CHECK: llvm.mlir.constant(2 : i64)
// CHECK: llvm.insertvalue {{.*}}[3]
// CHECK-NEXT: llvm.mlir.constant(16 : i32)
// CHECK-NEXT: llvm.insertvalue {{.*}}[4]
// CHECK: llvm.mlir.constant(3 : i64)
// CHECK: llvm.insertvalue {{.*}}[3]
// CHECK-NEXT: llvm.mlir.constant(33 : i32)
// CHECK-NEXT: llvm.insertvalue {{.*}}[4]
// CHECK: llvm.mlir.constant(4 : i64)
// CHECK: llvm.insertvalue {{.*}}[3]
// CHECK-NEXT: llvm.mlir.constant(8 : i32)
// CHECK-NEXT: llvm.insertvalue {{.*}}[4]
// CHECK: llvm.mlir.constant(5 : i64)
// CHECK: llvm.insertvalue {{.*}}[3]
// CHECK-NEXT: llvm.mlir.constant(128 : i32)
// CHECK-NEXT: llvm.insertvalue {{.*}}[4]
