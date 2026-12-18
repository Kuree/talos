// RUN: talos-opt %s --encode-talos-sim-to-bytecode=vpi=off --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 10.10.1: a replication such as '{2{e}} makes each element a
// copy of the event handle. A handle word enters an aggregate's bits only
// through a managed insert, so the splat places it in a 64-bit word first and
// then replicates that word.
!events = !simulation.unpacked_array<0 : 1 x !simulation.event>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @handle_splat {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.splat"
    simulation.func @splat(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %event: !simulation.event {simulation.capture_kind = 1 : i32})
        -> !events
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %events = simulation.aggregate.splat %event : (!simulation.event) -> !events
      simulation.return %events : !events
    }
  }
}

// Constant (1) zeroes the word, a managed insert (22, flags 2) puts the event
// (register 1) in it, and replicate (61) copies it into both elements.
// CHECK: 0: opcode=1 flags=0 dst=[[WORD:[0-9]+]] src0=0
// CHECK-NEXT: 1: opcode=22 flags=2 dst=[[WORD]] src0=[[WORD]] src1=1 src2=0 aux=0 imm=0
// CHECK-NEXT: 2: opcode=61 flags=0 dst={{[0-9]+}} src0=[[WORD]] src1=0 src2=0 aux=0 imm=2
