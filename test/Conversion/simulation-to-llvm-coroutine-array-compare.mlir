// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 7.4.6, 11.4.5: plain-integral fixed unpacked arrays compare
// with <N x i64> vector operations and llvm.intr.vector.reduce.or (masked for
// element padding, straight-line up to 1024 bytes, and in 64-byte blocks with
// early exit for larger arrays) without creating integers wider than 128 bits.

!byte64 = !simulation.unpacked_array<0 : 63 x !simulation.logic<8>, #simulation.storage_layout<size = 64, alignment = 1, stride = 1, offsets = []>>
!nib64 = !simulation.unpacked_array<0 : 63 x !simulation.logic<4>, #simulation.storage_layout<size = 64, alignment = 1, stride = 1, offsets = []>>
!int256 = !simulation.unpacked_array<0 : 255 x i32, #simulation.storage_layout<size = 1024, alignment = 4, stride = 4, offsets = []>>
!byte2048 = !simulation.unpacked_array<0 : 2047 x i8, #simulation.storage_layout<size = 2048, alignment = 1, stride = 1, offsets = []>>
!wide35 = !simulation.unpacked_array<0 : 34 x !simulation.logic<135>, #simulation.storage_layout<size = 840, alignment = 8, stride = 24, offsets = []>>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @array_compare_vectors {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : !byte64 design
    simulation.storage.decl 1 in 0 : !byte64 design
    simulation.storage.decl 2 in 0 : !nib64 design
    simulation.storage.decl 3 in 0 : !nib64 design
    simulation.storage.decl 4 in 0 : !int256 design
    simulation.storage.decl 5 in 0 : !int256 design
    simulation.storage.decl 6 in 0 : !byte2048 design
    simulation.storage.decl 7 in 0 : !byte2048 design
    simulation.storage.decl 8 in 0 : !wide35 design
    simulation.storage.decl 9 in 0 : !wide35 design
    simulation.storage.decl 10 in 0 : i1 design
    simulation.storage.decl 11 in 0 : !simulation.logic<1> design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.probe"

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %process = simulation.spawn @probe(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @probe(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %ra64 = simulation.context.storage %ctx[0] : !simulation.ref<!byte64>
      %rb64 = simulation.context.storage %ctx[1] : !simulation.ref<!byte64>
      %a64 = simulation.ref.load %ra64 : !simulation.ref<!byte64> -> !byte64
      %b64 = simulation.ref.load %rb64 : !simulation.ref<!byte64> -> !byte64
      %eq64 = simulation.array.compare case_eq %a64, %b64 : (!byte64, !byte64) -> i1

      %ran64 = simulation.context.storage %ctx[2] : !simulation.ref<!nib64>
      %rbn64 = simulation.context.storage %ctx[3] : !simulation.ref<!nib64>
      %an64 = simulation.ref.load %ran64 : !simulation.ref<!nib64> -> !nib64
      %bn64 = simulation.ref.load %rbn64 : !simulation.ref<!nib64> -> !nib64
      %eqn64 = simulation.array.compare eq %an64, %bn64 : (!nib64, !nib64) -> !simulation.logic<1>

      %rai256 = simulation.context.storage %ctx[4] : !simulation.ref<!int256>
      %rbi256 = simulation.context.storage %ctx[5] : !simulation.ref<!int256>
      %ai256 = simulation.ref.load %rai256 : !simulation.ref<!int256> -> !int256
      %bi256 = simulation.ref.load %rbi256 : !simulation.ref<!int256> -> !int256
      %eqi256 = simulation.array.compare case_eq %ai256, %bi256 : (!int256, !int256) -> i1

      %ra2048 = simulation.context.storage %ctx[6] : !simulation.ref<!byte2048>
      %rb2048 = simulation.context.storage %ctx[7] : !simulation.ref<!byte2048>
      %a2048 = simulation.ref.load %ra2048 : !simulation.ref<!byte2048> -> !byte2048
      %b2048 = simulation.ref.load %rb2048 : !simulation.ref<!byte2048> -> !byte2048
      %eq2048 = simulation.array.compare case_eq %a2048, %b2048 : (!byte2048, !byte2048) -> i1

      %raw35 = simulation.context.storage %ctx[8] : !simulation.ref<!wide35>
      %rbw35 = simulation.context.storage %ctx[9] : !simulation.ref<!wide35>
      %aw35 = simulation.ref.load %raw35 : !simulation.ref<!wide35> -> !wide35
      %bw35 = simulation.ref.load %rbw35 : !simulation.ref<!wide35> -> !wide35
      %eqw35 = simulation.array.compare case_eq %aw35, %bw35 : (!wide35, !wide35) -> i1

      %both = arith.andi %eq64, %eqi256 : i1
      %three = arith.andi %both, %eq2048 : i1
      %all = arith.andi %three, %eqw35 : i1
      %rout = simulation.context.storage %ctx[10] : !simulation.ref<i1>
      simulation.ref.store %all to %rout : i1, !simulation.ref<i1>
      %routl = simulation.context.storage %ctx[11] : !simulation.ref<!simulation.logic<1>>
      simulation.ref.store %eqn64 to %routl : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @probe(
// CHECK-NOT: i512
// CHECK-NOT: i8192
// CHECK-NOT: i16384
// 64-byte 4-state case_eq: straight-line <8 x i64> xor/or + vector.reduce.or
// CHECK: llvm.load {{.*}} : !llvm.ptr -> vector<8xi64>
// CHECK: llvm.xor {{.*}} : vector<8xi64>
// CHECK: llvm.or {{.*}} : vector<8xi64>
// CHECK: "llvm.intr.vector.reduce.or"({{.*}}) : (vector<8xi64>) -> i64
// 64-byte padded 4-bit logical eq: repeating 0x0f0f0f0f0f0f0f0f mask
// CHECK: dense<1085102592571150095> : vector<8xi64>
// CHECK: "llvm.intr.vector.reduce.or"({{.*}}) : (vector<8xi64>) -> i64
// 1024-byte (256-int) array: straight-line <8 x i64> accumulation with one reduction
// CHECK-NOT: llvm.cond_br
// CHECK: llvm.load {{.*}} : !llvm.ptr -> vector<8xi64>
// CHECK: llvm.or {{.*}} : vector<8xi64>
// CHECK: "llvm.intr.vector.reduce.or"({{.*}}) : (vector<8xi64>) -> i64
// 2048-byte array: blocked <8 x i64> loop with early exit
// CHECK: llvm.br ^[[LOOP:bb[0-9]+]](%{{.*}} : i64)
// CHECK: ^[[LOOP]](%[[OFF:.*]]: i64):
// CHECK: llvm.load {{.*}} : !llvm.ptr -> vector<8xi64>
// CHECK: "llvm.intr.vector.reduce.or"({{.*}}) : (vector<8xi64>) -> i64
// CHECK: llvm.cond_br %{{.*}}, ^[[LOOP]](%{{.*}} : i64), ^[[DONE:bb[0-9]+]](%{{.*}} : i1)
// 35x135-bit padded array (105 words, period 3): <6 x i64> block loop + <3 x i64> remainder
// CHECK: dense<[-1, -1, 127, -1, -1, 127]> : vector<6xi64>
// CHECK: "llvm.intr.vector.reduce.or"({{.*}}) : (vector<6xi64>) -> i64
// CHECK: dense<[-1, -1, 127]> : vector<3xi64>
// CHECK: "llvm.intr.vector.reduce.or"({{.*}}) : (vector<3xi64>) -> i64
// CHECK-NOT: i512
// CHECK-NOT: i8192
// CHECK-NOT: i16384
// CHECK: llvm.return
