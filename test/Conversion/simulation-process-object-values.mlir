// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' | FileCheck %s --check-prefix=BYTECODE
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' \
// RUN:   --test-talos-print-bytecode -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=PRINT

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @process_object_values {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.parent"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.child"
    simulation.code_unit.decl 4 in 0 task hierarchy "top.callee"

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
      %null = simulation.process.null
      %current = simulation.process.current
      %is_null = simulation.process.equal %current, %null
      simulation.suspend.await %child to ^after_await
    ^after_await:
      simulation.task.call @callee(%ctx, %current) arguments 1 to ^done :
          !simulation.context, !simulation.process
    ^done(%continued: !simulation.process):
      %status = simulation.process.status %continued
      simulation.return
    }

    simulation.func @child(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      simulation.return
    }

    simulation.func private @callee(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 4 : i64}> {
      simulation.return
    }
  }
}

// NATIVE-DAG: llvm.func @talos_rt_v1_process_current(!llvm.ptr) -> i64
// NATIVE-DAG: llvm.func @talos_rt_v1_process_status(!llvm.ptr, i64, !llvm.ptr) -> i32
// NATIVE-LABEL: llvm.func @parent
// NATIVE: llvm.call @child.__talos_spawn
// Conversion may place the dominating null constant in a later printed block.
// NATIVE-DAG: llvm.mlir.constant(0 : i64)
// NATIVE-DAG: llvm.call @talos_rt_v1_process_current
// NATIVE-DAG: llvm.icmp "eq"
// A null handle ends the process before the status is read (8.4).
// NATIVE: %[[STATUS:.*]] = llvm.call @talos_rt_v1_process_status
// NATIVE-NEXT: %[[OK:.*]] = llvm.mlir.constant(0 : i32)
// NATIVE-NEXT: %[[VALID:.*]] = llvm.icmp "eq" %[[STATUS]], %[[OK]]
// NATIVE-NEXT: llvm.cond_br %[[VALID]], ^[[READ:bb[0-9]+]], ^bb
// NATIVE-NEXT: ^[[READ]]:
// NATIVE-NEXT: llvm.load
// NATIVE-LABEL: llvm.func @child.__talos_spawn
// NATIVE: llvm.call @talos_rt_v1_process_spawn

// The process value is one two-state 64-bit logical token in bytecode, rather
// than the historical 32-byte generic descriptor handle. The serialized
// records pin child spawn, null/current/equality, the await token, a generic
// process continuation StoreFrame/LoadFrame pair, and status. Frame transfers
// have flags 0 and size 8; descriptor-process transfers used flags 6.
// BYTECODE: runtime.bytecode_image = array<i8:
// Spawn child (intrinsic site 1), null token, current (site 2), and equality.
// PRINT: opcode=36 flags=0 dst=0 src0=0 src1=0 src2=0 aux=0 imm=1
// PRINT-NEXT: opcode=1 flags=0 dst=2 src0=0 src1=0 src2=0 aux=0 imm=32
// PRINT-NEXT: opcode=36 flags=0 dst=0 src0=0 src1=0 src2=0 aux=0 imm=2
// PRINT-NEXT: opcode=17 flags=0 dst=4 src0=3 src1=2
// Await stores the spawned process token directly into stable_id at offset 40.
// PRINT: opcode=24 flags=0 dst=0 src0=1 src1=0 src2=0 aux=0 imm=40
// The task continuation stores current at frame offset 0, then calls
// function 3 with the interned argument run at 3 and continuation ordinal 2.
// Status is intrinsic site 3 after resumption.
// PRINT: opcode=24 flags=0 dst=0 src0=3 src1=0 src2=0 aux=8 imm=0
// PRINT-NEXT: opcode=40 flags=0 dst=0 src0=3 src1=3 src2=1 aux=0 imm=2
// PRINT-NEXT: opcode=36 flags=0 dst=0 src0=0 src1=0 src2=0 aux=0 imm=3
// PRINT: opcode=23 flags=0 dst=5 src0=0 src1=0 src2=0 aux=8 imm=0
// Intrinsic signatures: process.current 0x1022c and process.status 0x1022d.
// BYTECODE-SAME: 44, 2, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0
// BYTECODE-SAME: 45, 2, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0
// Sites map current output to register 3, and status register 3 to output 5
// (operand runs are interned, so they start at 2 and 4).
// BYTECODE-SAME: 2, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0
// BYTECODE-SAME: 3, 0, 0, 0, 4, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0
// BYTECODE: runtime.bytecode_function = 1 : i32
// BYTECODE: runtime.bytecode_scratch_size = 136 : i64
// BYTECODE: runtime.bytecode_function = 2 : i32
