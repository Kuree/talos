// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @direct_observer_signal {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 observer hierarchy "direct_observer_signal.reported"
    simulation.code_unit.decl 2 in 0 initial hierarchy "direct_observer_signal.process"

    simulation.func private @reported(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i1
        <{code_unit_id = 1 : i64, entry_kind = 14 : i32}>
        attributes {
          schedule.observer_four_state = false,
          schedule.observer_width = 1 : i32
        } {
      %true = arith.constant true
      simulation.return %true : i1
    }

    simulation.func @process(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %arr: !simulation.ref<!simulation.unpacked_array<0 : 3 x !simulation.logic<16>>>
            {simulation.capture_kind = 1 : i32},
        %raw: !simulation.net<!simulation.logic<4>>
            {simulation.capture_kind = 1 : i32},
        %ev: !simulation.event {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %obs = simulation.observer.bind @reported values(
          %arr, %raw, %ev :
          !simulation.ref<!simulation.unpacked_array<0 : 3 x !simulation.logic<16>>>,
          !simulation.net<!simulation.logic<4>>,
          !simulation.event) captures 0 direct converted 1 :
          !simulation.observer<i1>
      %false = arith.constant false
      simulation.suspend.observe %obs, %false conditions 0
          edges [0] indices [-1] to ^done : !simulation.observer<i1>, i1
    ^done:
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @process.__talos_coro_ramp
// CHECK-DAG: llvm.mlir.constant(6 : i32)
// CHECK-DAG: llvm.mlir.constant(64 : i32)
// CHECK-DAG: llvm.mlir.constant(5 : i32)
// CHECK-DAG: llvm.mlir.constant(4 : i32)
// CHECK-DAG: llvm.mlir.constant(2 : i32)
