// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 7.4.6, 11.4.5: plain-integral fixed unpacked arrays compare
// with <N x i64> vector operations and llvm.intr.vector.reduce.or (masked for
// element padding, and in 64-byte blocks with early exit for large arrays)
// without creating integers wider than 128 bits.

!byte64 = !simulation.unpacked_array<0 : 63 x !simulation.logic<8>, #simulation.storage_layout<size = 64, alignment = 1, stride = 1, offsets = []>>
!nib64 = !simulation.unpacked_array<0 : 63 x !simulation.logic<4>, #simulation.storage_layout<size = 64, alignment = 1, stride = 1, offsets = []>>
!byte256 = !simulation.unpacked_array<0 : 255 x i8, #simulation.storage_layout<size = 256, alignment = 1, stride = 1, offsets = []>>
!wide9 = !simulation.unpacked_array<0 : 8 x !simulation.logic<135>, #simulation.storage_layout<size = 216, alignment = 8, stride = 24, offsets = []>>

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
    simulation.storage.decl 4 in 0 : !byte256 design
    simulation.storage.decl 5 in 0 : !byte256 design
    simulation.storage.decl 6 in 0 : !wide9 design
    simulation.storage.decl 7 in 0 : !wide9 design
    simulation.storage.decl 8 in 0 : i1 design
    simulation.storage.decl 9 in 0 : !simulation.logic<1> design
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

      %ra256 = simulation.context.storage %ctx[4] : !simulation.ref<!byte256>
      %rb256 = simulation.context.storage %ctx[5] : !simulation.ref<!byte256>
      %a256 = simulation.ref.load %ra256 : !simulation.ref<!byte256> -> !byte256
      %b256 = simulation.ref.load %rb256 : !simulation.ref<!byte256> -> !byte256
      %eq256 = simulation.array.compare case_eq %a256, %b256 : (!byte256, !byte256) -> i1

      %raw9 = simulation.context.storage %ctx[6] : !simulation.ref<!wide9>
      %rbw9 = simulation.context.storage %ctx[7] : !simulation.ref<!wide9>
      %aw9 = simulation.ref.load %raw9 : !simulation.ref<!wide9> -> !wide9
      %bw9 = simulation.ref.load %rbw9 : !simulation.ref<!wide9> -> !wide9
      %eqw9 = simulation.array.compare case_eq %aw9, %bw9 : (!wide9, !wide9) -> i1

      %both = arith.andi %eq64, %eq256 : i1
      %all = arith.andi %both, %eqw9 : i1
      %rout = simulation.context.storage %ctx[8] : !simulation.ref<i1>
      simulation.ref.store %all to %rout : i1, !simulation.ref<i1>
      %routl = simulation.context.storage %ctx[9] : !simulation.ref<!simulation.logic<1>>
      simulation.ref.store %eqn64 to %routl : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @probe(
// CHECK-NOT: i512
// CHECK-NOT: i1728
// CHECK-NOT: i2048
// 64-byte 4-state case_eq: straight-line <8 x i64> xor/or + vector.reduce.or
// CHECK: llvm.load {{.*}} : !llvm.ptr -> vector<8xi64>
// CHECK: llvm.xor {{.*}} : vector<8xi64>
// CHECK: llvm.or {{.*}} : vector<8xi64>
// CHECK: "llvm.intr.vector.reduce.or"({{.*}}) : (vector<8xi64>) -> i64
// 64-byte padded 4-bit logical eq: repeating 0x0f0f0f0f0f0f0f0f mask
// CHECK: dense<1085102592571150095> : vector<8xi64>
// CHECK: "llvm.intr.vector.reduce.or"({{.*}}) : (vector<8xi64>) -> i64
// 256-byte array: blocked <8 x i64> loop with early exit
// CHECK: llvm.br ^[[LOOP:bb[0-9]+]](%{{.*}} : i64)
// CHECK: ^[[LOOP]](%[[OFF:.*]]: i64):
// CHECK: llvm.load {{.*}} : !llvm.ptr -> vector<8xi64>
// CHECK: "llvm.intr.vector.reduce.or"({{.*}}) : (vector<8xi64>) -> i64
// CHECK: llvm.cond_br %{{.*}}, ^[[LOOP]](%{{.*}} : i64), ^[[DONE:bb[0-9]+]](%{{.*}} : i1)
// 9x135-bit padded array (period 3 words): <6 x i64> block loop + <3 x i64> remainder
// CHECK: dense<[-1, -1, 127, -1, -1, 127]> : vector<6xi64>
// CHECK: "llvm.intr.vector.reduce.or"({{.*}}) : (vector<6xi64>) -> i64
// CHECK: dense<[-1, -1, 127]> : vector<3xi64>
// CHECK: "llvm.intr.vector.reduce.or"({{.*}}) : (vector<3xi64>) -> i64
// CHECK-NOT: i512
// CHECK-NOT: i1728
// CHECK-NOT: i2048
// CHECK: llvm.return
