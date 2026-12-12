// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off require-bytecode=true' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @forward {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.forward"
    simulation.func @forward(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %left: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
        %right: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
        %cond: i1 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      cf.cond_br %cond, ^a(%left : !simulation.ref<i8>), ^b
    ^a(%arg: !simulation.ref<i8>):
      cf.br ^join(%arg, %arg : !simulation.ref<i8>, !simulation.ref<i8>)
    ^b:
      cf.br ^join(%left, %right : !simulation.ref<i8>, !simulation.ref<i8>)
    ^join(%same: !simulation.ref<i8>, %different: !simulation.ref<i8>):
      %v = simulation.ref.load %same : !simulation.ref<i8> -> i8
      simulation.ref.store %v to %different : i8, !simulation.ref<i8>
      simulation.return
    }
  }
}

// Only %same has the same incoming register on both edges. Keep the jump
// even when all copies vanish, since the jump consumes an interpreter step.
// CHECK: 0: opcode=30 flags=0 dst=3 src0=0 src1=0
// CHECK: 2: opcode=29 flags=0 dst=0 src0=0 src1=1
// CHECK-NEXT: 3: opcode=29 flags=0 dst=0 src0=1 src1=1
// CHECK-NEXT: 4: opcode=27 flags=0 dst=5 src0=1
// CHECK-NEXT: 5: opcode=28 flags=0 dst=0 src0=4 src1=5
