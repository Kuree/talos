// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off require-bytecode=true' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off require-bytecode=false' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s --check-prefix=NATIVE

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @edges {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.edges"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.recurse"
    simulation.func @edges(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %left: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
        %right: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
        %cond: i1 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      cf.cond_br %cond, ^both(%left : !simulation.ref<i8>),
                        ^both(%right : !simulation.ref<i8>)
    ^both(%chosen: !simulation.ref<i8>):
      cf.switch %cond : i1, [
        default: ^viaSwitch(%chosen, %left : !simulation.ref<i8>, !simulation.ref<i8>),
        0: ^viaSwitch(%chosen, %right : !simulation.ref<i8>, !simulation.ref<i8>)
      ]
    ^viaSwitch(%same: !simulation.ref<i8>, %other: !simulation.ref<i8>):
      %v = simulation.ref.load %same : !simulation.ref<i8> -> i8
      simulation.ref.store %v to %other : i8, !simulation.ref<i8>
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume(%other : !simulation.ref<i8>)
    ^resume(%saved: !simulation.ref<i8>):
      cf.br ^use(%saved : !simulation.ref<i8>)
    ^use(%restored: !simulation.ref<i8>):
      simulation.call @recurse(%ctx, %restored, %cond)
          : (!simulation.context, !simulation.ref<i8>, i1) -> ()
      simulation.return
    }

    simulation.func private @recurse(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %ref: !simulation.ref<i8> {simulation.capture_kind = 2 : i32},
        %again: i1 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      cf.cond_br %again, ^call, ^exit
    ^call:
      %stop = arith.constant false
      simulation.call @recurse(%ctx, %ref, %stop)
          : (!simulation.context, !simulation.ref<i8>, i1) -> ()
      cf.br ^exit
    ^exit:
      simulation.return
    }
  }
}

// The same predecessor passes two different handles to ^both. Each edge
// still copies one argument. The switch forwards only the common handle.
// CHECK: 0: opcode=30 flags=0 dst=3 src0=0 src1=1
// CHECK-NEXT: 1: opcode=29 flags=0 dst=0 src0=1 src1=1
// CHECK: 4: opcode=30 flags=0 dst=10 src0=2 src1=1
// CHECK-NEXT: 5: opcode=29 flags=0 dst=0 src0=3 src1=1
// CHECK-NEXT: 6: opcode=27 flags=0 dst=6 src0=4
// CHECK-NEXT: 7: opcode=28 flags=0 dst=0 src0=5 src1=6

// The jump from ^resume still takes a step. The resumed handle has its
// own frame load. Both calls copy three inputs, including the self-call.
// CHECK: 15: opcode=29 flags=0 dst=0 src0=0 src1=0
// CHECK-NEXT: 16: opcode=31 flags=0 dst=0 src0=1 src1=4 src2=3
// CHECK: 27: opcode=23 flags=2 dst=8 src0=0 src1=0 src2=0 aux=8 imm=24
// CHECK: 32: opcode=31 flags=0 dst=0 src0=1 src1=7 src2=3

// A native fallback image still transfers both switch arguments.
// NATIVE: 4: opcode=30 flags=0 dst=12 src0=2 src1=2
// NATIVE-NEXT: 5: opcode=29 flags=0 dst=0 src0=4 src1=2
