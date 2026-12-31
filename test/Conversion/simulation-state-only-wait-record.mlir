// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s '--encode-talos-sim-to-bytecode=vpi=off' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s --check-prefix=BYTECODE

// The record of a wait tells the runtime that the run after it changes only
// variables (flag 256): a wait for signals (kind 2), and one that evaluates
// expressions (kind 10, where all such records have flag 1).

// BYTECODE: constants: {{.*}}010000000200000000010000{{.*}}010000000a00000001010000

// CHECK-LABEL: llvm.mlir.global internal constant @signals.__talos_table.waits()
// CHECK: %[[SIGNALS:.*]] = llvm.mlir.constant(256 : i32)
// CHECK-NEXT: llvm.insertvalue %[[SIGNALS]], %{{.*}}[2]
// CHECK-LABEL: llvm.func @expressions.__talos_coro_ramp(
// CHECK: %[[EXPRESSIONS:.*]] = llvm.mlir.constant(257 : i32)
// CHECK-NEXT: %[[FLAGS:.*]] = llvm.getelementptr %{{.*}}[8]
// CHECK-NEXT: llvm.store %[[EXPRESSIONS]], %[[FLAGS]]

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @state_only_wait_record {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.a"
    simulation.code_unit.decl 1 in 0 observer hierarchy "top.reported"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.signals"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "top.expressions"

    simulation.func private @reported(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i1 <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> attributes {schedule.observer_four_state = false, schedule.observer_width = 1 : i32} {
      %true = arith.constant true
      simulation.return %true : i1
    }
    simulation.func @signals(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 2 : i64, entry_kind = 4 : i32}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %a to ^wait {schedule.state_only_wait} : !simulation.ref<i32>
    }
    simulation.func @expressions(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %ev: !simulation.event {simulation.capture_kind = 1 : i32}) <{code_unit_id = 3 : i64, entry_kind = 4 : i32}> {
      cf.br ^wait
    ^wait:
      %false = arith.constant false
      %obs = simulation.observer.bind @reported values(%a, %ev : !simulation.ref<i32>, !simulation.event) captures 0 direct converted 0 : !simulation.observer<i1>
      simulation.suspend.observe %obs, %false conditions 0 edges [0] indices [-1] to ^wait {schedule.state_only_wait} : !simulation.observer<i1>, i1
    }
  }
}
