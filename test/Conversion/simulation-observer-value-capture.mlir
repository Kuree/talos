// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s '--encode-talos-sim-to-bytecode=vpi=off' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s --check-prefix=BYTECODE

// A value capture (TALOS_RT_OBSERVER_CAPTURE_VALUE) fills the low bits of
// its record's first word: the binding zero-extends it, and the evaluator
// thunk truncates it back. A 64-bit value passes as is. Bytecode copies each
// value register (1 and 2) into the record as one 8-byte word.

// BYTECODE: : opcode=24 flags=0 dst=0 src0=1 src1=0 src2=0 aux=8 imm=
// BYTECODE-NEXT: : opcode=24 flags=0 dst=0 src0=2 src1=0 src2=0 aux=8 imm=

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @value_capture {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 observer hierarchy "value_capture.evaluate"
    simulation.code_unit.decl 2 in 0 initial hierarchy "value_capture.process"

    simulation.func private @evaluate(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %narrow: i8 {simulation.capture_kind = 2 : i32},
        %wide: i64 {simulation.capture_kind = 2 : i32},
        %state: !simulation.ref<i8> {simulation.capture_kind = 2 : i32}) -> i1
        <{code_unit_id = 1 : i64, entry_kind = 14 : i32}> attributes {
          schedule.observer_four_state = false,
          schedule.observer_width = 1 : i32
        } {
      %0 = simulation.ref.load %state : !simulation.ref<i8> -> i8
      %1 = arith.cmpi eq, %0, %narrow : i8
      %2 = arith.trunci %wide : i64 to i1
      %3 = arith.andi %1, %2 : i1
      simulation.return %3 : i1
    }

    simulation.func @process(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %narrow: i8 {simulation.capture_kind = 1 : i32},
        %wide: i64 {simulation.capture_kind = 1 : i32},
        %state: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %observer = simulation.observer.bind @evaluate values(
          %narrow, %wide, %state, %state : i8, i64, !simulation.ref<i8>,
          !simulation.ref<i8>) captures 3 : !simulation.observer<i1>
      %false = arith.constant false
      simulation.suspend.observe %observer, %false conditions 0
          edges [0] indices [-1] to ^done : !simulation.observer<i1>, i1
    ^done:
      simulation.return
    }
  }
}

// Capture ABI: two value captures (kind 8) of 8 and 64 bits, then storage.
// CHECK-LABEL: llvm.mlir.global internal constant @__talos_observer_capture_1()
// CHECK: llvm.mlir.constant(8 : i32)
// CHECK: llvm.mlir.constant(8 : i32)
// CHECK: llvm.mlir.constant(8 : i32)
// CHECK: llvm.mlir.constant(64 : i32)
// CHECK: llvm.mlir.constant(1 : i32)
// CHECK: llvm.mlir.constant(8 : i32)
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @evaluate.__talos_observer(
// CHECK-SAME: %[[CONTEXT:[^:]+]]: !llvm.ptr, %[[CAPTURES:[^:]+]]: !llvm.ptr
// CHECK-NEXT: %[[NARROW_SLOT:.+]] = llvm.getelementptr %[[CAPTURES]][0]
// CHECK-NEXT: %[[NARROW_WORD:.+]] = llvm.load %[[NARROW_SLOT]] {alignment = 8 : i64} : !llvm.ptr -> i64
// CHECK-NEXT: %[[NARROW:.+]] = llvm.trunc %[[NARROW_WORD]] : i64 to i8
// CHECK-NEXT: %[[WIDE_SLOT:.+]] = llvm.getelementptr %[[CAPTURES]][32]
// CHECK-NEXT: %[[WIDE:.+]] = llvm.load %[[WIDE_SLOT]] {alignment = 8 : i64} : !llvm.ptr -> i64
// CHECK-NEXT: %[[STATE_SLOT:.+]] = llvm.getelementptr %[[CAPTURES]][64]
// CHECK-NEXT: %[[STATE:.+]] = llvm.load %[[STATE_SLOT]] {alignment = 8 : i64} : !llvm.ptr -> i64
// CHECK-NEXT: llvm.call @evaluate(%[[CONTEXT]], %[[NARROW]], %[[WIDE]], %[[STATE]]) : (!llvm.ptr, i8, i64, i64) -> i1

// CHECK-LABEL: llvm.func @process.__talos_coro_ramp(
// CHECK: %[[EXTENDED:.+]] = llvm.zext %{{.+}} : i8 to i64
// CHECK: llvm.store %[[EXTENDED]], %{{.+}} {alignment = 8 : i64} : i64, !llvm.ptr
