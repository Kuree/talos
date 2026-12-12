// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off require-bytecode=true' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @loop {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.loop"
    simulation.func @loop(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %left: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
        %right: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
        %cond: i1 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      cf.br ^loop(%left, %right, %cond : !simulation.ref<i8>, !simulation.ref<i8>, i1)
    ^loop(%a: !simulation.ref<i8>, %b: !simulation.ref<i8>, %again: i1):
      cf.br ^work(%a, %b, %again : !simulation.ref<i8>, !simulation.ref<i8>, i1)
    ^work(%first: !simulation.ref<i8>, %second: !simulation.ref<i8>, %more: i1):
      %stop = arith.constant false
      cf.cond_br %more, ^loop(%second, %first, %stop : !simulation.ref<i8>, !simulation.ref<i8>, i1), ^exit
    ^exit:
      %v = simulation.ref.load %first : !simulation.ref<i8> -> i8
      simulation.ref.store %v to %second : i8, !simulation.ref<i8>
      simulation.return
    }
  }
}

// The loop header needs real registers for the backedge swap. On the way
// to ^work both handles share those registers. Only the i1 still moves.
// CHECK: 0: opcode=29 flags=0 dst=0 src0=0 src1=3
// CHECK-NEXT: 1: opcode=29 flags=0 dst=0 src0=3 src1=1
// CHECK: 3: opcode=30 flags=0 dst=7 src0=4 src1=3 src2=0 aux=0 imm=1
// CHECK-NEXT: 4: opcode=27 flags=0 dst=9 src0=4
// CHECK-NEXT: 5: opcode=28 flags=0 dst=0 src0=5 src1=9
