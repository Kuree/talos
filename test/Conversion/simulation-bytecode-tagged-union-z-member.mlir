// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off require-bytecode=true' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 7.3.2: a tagged union expression stores both the member
// value and a tag, and 6.3.1 keeps z distinct from x. The bytecode encoder
// inserts the tag above the member bits instead of ORing it into the whole
// four-state value, where z | 0 would become x.

!unpacked = !simulation.unpacked_union<fields = [
    #simulation.field<name = "a", type = !simulation.logic<8>, ordinal = 0,
        packedOffset = 0>,
    #simulation.field<name = "b", type = i32, ordinal = 1, packedOffset = 0>
  ], isTagged = true>
!packed = !simulation.packed_union<fields = [
    #simulation.field<name = "a", type = !simulation.logic<8>, ordinal = 0,
        packedOffset = 0>,
    #simulation.field<name = "b", type = !simulation.logic<8>, ordinal = 1,
        packedOffset = 0>
  ], isTagged = true, tagBits = 1>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-i32:32-i16:16-i8:8-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @tagged_z {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "__talos_root"
    simulation.storage.decl 0 in 0 : !unpacked design hierarchy "top.u"
    simulation.storage.decl 1 in 0 : !packed design hierarchy "top.p"

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %value = simulation.logic.constant 97 : i8, -84 : i8 : !simulation.logic<8>
      %u = simulation.union.construct %value as 0 :
          (!simulation.logic<8>) -> !unpacked
      %ustorage = simulation.context.storage %ctx[0] : !simulation.ref<!unpacked>
      simulation.ref.store %u to %ustorage : !unpacked, !simulation.ref<!unpacked>
      %p = simulation.union.construct %value as 0 :
          (!simulation.logic<8>) -> !packed
      %pstorage = simulation.context.storage %ctx[1] : !simulation.ref<!packed>
      simulation.ref.store %p to %pstorage : !packed, !simulation.ref<!packed>
      simulation.return
    }
  }
}

// Opcode 1 is Constant, 22 is Insert and 5 is Or. Each construct zeroes the
// union, inserts the member at bit 0, then inserts its tag above the member
// bits: tag 1 above the unpacked union's 40 payload bits and tag 0 above the
// packed union's 8.
// CHECK-NOT: opcode=5 {{.*}}
// CHECK: opcode=22 flags=0 dst=[[U:[0-9]+]] src0=[[U]] src1={{[0-9]+}} {{.*}} imm=0
// CHECK-NEXT: opcode=1 flags=0 dst=[[UTAG:[0-9]+]] {{.*}}
// CHECK-NEXT: opcode=22 flags=0 dst=[[U]] src0=[[U]] src1=[[UTAG]] {{.*}} imm=40
// CHECK-NOT: opcode=5 {{.*}}
// CHECK: opcode=22 flags=0 dst=[[P:[0-9]+]] src0=[[P]] src1={{[0-9]+}} {{.*}} imm=0
// CHECK-NEXT: opcode=1 flags=0 dst=[[PTAG:[0-9]+]] {{.*}}
// CHECK-NEXT: opcode=22 flags=0 dst=[[P]] src0=[[P]] src1=[[PTAG]] {{.*}} imm=8
// CHECK-NOT: opcode=5 {{.*}}
