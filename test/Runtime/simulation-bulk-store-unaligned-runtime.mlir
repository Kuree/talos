// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph,talos-sim-specialize-static-state-nba),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines,materialize-runtime-byte-globals)' -o %t.mlir
// RUN: FileCheck %s --check-prefix=LOWER --implicit-check-not='llvm.call @talos_rt_v1_native_state_store' < %t.mlir
// RUN: talos-translate --mlir-to-llvmir %t.mlir | %llvm_dist/bin/opt -passes='coro-early,coro-split<reuse-storage>,coro-cleanup' | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.exe
// RUN: %t.exe --execution-tier=native | FileCheck %s
// RUN: %t.exe --execution-tier=bytecode | FileCheck %s

// A packed structure is one vector (IEEE 1800-2023 7.2.1), so a field can
// start inside a byte. Each field below starts at bit 71 of its root and is
// stored from a value held as bytes, without the runtime: a head inside the
// field's first byte, then pieces of up to 64 bits starting on byte
// boundaries. Only the head and a partial last piece read/modify/write their
// bytes. The neighboring fields are all ones and must stay so.
//
// A two-state 128-bit field: head 1 bit, then 64 bits, then 63 bits. The
// most significant word's low 24 bits replace bits 31:8 of the value.
// LOWER-LABEL: llvm.func @copy(
// LOWER: llvm.load %[[BUFFER:[0-9]+]] {alignment = 1 : i64} : !llvm.ptr -> i8
// LOWER-NEXT: llvm.trunc %{{.*}} : i8 to i1
// LOWER-NEXT: llvm.load %[[BUFFER]] {alignment = 1 : i64} : !llvm.ptr -> i72
// LOWER: %[[HEAD:.*]] = llvm.getelementptr %[[PLANE:[0-9]+]][25]
// LOWER-NEXT: llvm.load %[[HEAD]] {alignment = 1 : i64} : !llvm.ptr -> i8
// LOWER: llvm.store %{{.*}}, %[[HEAD]] {alignment = 1 : i64} : i8, !llvm.ptr
// LOWER-NEXT: %[[MIDDLE:.*]] = llvm.getelementptr %[[PLANE]][26]
// LOWER-NEXT: llvm.store %{{.*}}, %[[MIDDLE]] {alignment = 1 : i64} : i64, !llvm.ptr
// LOWER-NEXT: %[[TAIL:.*]] = llvm.getelementptr %[[PLANE]][34]
// LOWER-NEXT: llvm.load %[[TAIL]] {alignment = 1 : i64} : !llvm.ptr -> i64
// LOWER: llvm.store %{{.*}}, %[[TAIL]] {alignment = 1 : i64} : i64, !llvm.ptr
// A four-state 100-bit field, X/Z bits included (6.3.1): both planes take a
// 1-bit head, 64 bits and a 35-bit tail. Bit 90 of the value becomes x.
// LOWER: llvm.getelementptr %{{.*}}[70]
// LOWER: llvm.getelementptr %{{.*}}[71]
// LOWER-NEXT: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i64, !llvm.ptr
// LOWER-NEXT: %[[TAIL4:.*]] = llvm.getelementptr %{{.*}}[79]
// LOWER-NEXT: llvm.load %[[TAIL4]] {alignment = 1 : i64} : !llvm.ptr -> i40
// LOWER: llvm.return
// CHECK: ffffffffffffff8091a2b3c4d5e6f7ff6e5d4c11a2b3887fffffffffffffffff
// CHECK-NEXT: 11111xzxz10100x01101001011010010110100101101001011010010110100101101001011010010110100101101001011010xzxz11111111111111111111111111111111111111111111111111111111111111111111111

!bit = !simulation.logic<1>
!words = !simulation.packed_array<3 : 0 x !simulation.packed_array<31 : 0 x i1>>
!word = !simulation.packed_array<31 : 0 x i1>
!upper = !simulation.packed_array<31 : 8 x i1>
!req = !simulation.packed_struct<[
  #simulation.field<name = "hi", type = !simulation.logic<57>, ordinal = 0, packedOffset = 199>,
  #simulation.field<name = "data", type = !words, ordinal = 1, packedOffset = 71>,
  #simulation.field<name = "lo", type = !simulation.logic<71>, ordinal = 2, packedOffset = 0>
]>
!vec = !simulation.logic<100>
!rec = !simulation.packed_struct<[
  #simulation.field<name = "hi", type = !simulation.logic<5>, ordinal = 0, packedOffset = 171>,
  #simulation.field<name = "data", type = !vec, ordinal = 1, packedOffset = 71>,
  #simulation.field<name = "lo", type = !simulation.logic<71>, ordinal = 2, packedOffset = 0>
]>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", native.optimization_level = 3 : i32} {
  simulation.design @unaligned {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !words design
    simulation.storage.decl 2 in 0 : !req design
    simulation.storage.decl 3 in 0 : !vec design
    simulation.storage.decl 4 in 0 : !rec design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 3 in 0 function hierarchy "copy"
    simulation.code_unit.decl 4 in 0 initial hierarchy "check"
    simulation.func @__talos_root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      %k = simulation.spawn @check(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @copy(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 3 : i64} {
      %source = simulation.context.storage %ctx[1] : !simulation.ref<!words>
      %destination = simulation.context.storage %ctx[2] : !simulation.ref<!req>
      %field = simulation.ref.subelement %destination[[1]] : !simulation.ref<!req> -> !simulation.ref<!words>
      %initial = simulation.ref.load %source : !simulation.ref<!words> -> !words
      %slot = simulation.ref.alloc %initial : !words -> !simulation.ref<!words>
      %first = simulation.ref.subelement %source[[0]] : !simulation.ref<!words> -> !simulation.ref<!word>
      %word = simulation.ref.load %first : !simulation.ref<!word> -> !word
      %bits = simulation.packed.flatten %word : (!word) -> i32
      %low = arith.trunci %bits : i32 to i24
      %piece = simulation.packed.unflatten %low : (i24) -> !upper
      %lane = simulation.ref.subelement %slot[[3]] : !simulation.ref<!words> -> !simulation.ref<!word>
      %top = simulation.ref.extract %lane from 8 : !simulation.ref<!word> -> !simulation.ref<!upper>
      simulation.ref.store %piece to %top : !upper, !simulation.ref<!upper>
      %value = simulation.ref.load %slot : !simulation.ref<!words> -> !words
      simulation.ref.store %value to %field {simulation.continuous_store} : !words, !simulation.ref<!words>
      %source4 = simulation.context.storage %ctx[3] : !simulation.ref<!vec>
      %destination4 = simulation.context.storage %ctx[4] : !simulation.ref<!rec>
      %field4 = simulation.ref.subelement %destination4[[1]] : !simulation.ref<!rec> -> !simulation.ref<!vec>
      %initial4 = simulation.ref.load %source4 : !simulation.ref<!vec> -> !vec
      %slot4 = simulation.ref.alloc %initial4 : !vec -> !simulation.ref<!vec>
      %clkv = simulation.logic.constant 0 : i1, 1 : i1 : !bit
      %bit90 = simulation.ref.extract %slot4 from 90 : !simulation.ref<!vec> -> !simulation.ref<!bit>
      simulation.ref.store %clkv to %bit90 : !bit, !simulation.ref<!bit>
      %value4 = simulation.ref.load %slot4 : !simulation.ref<!vec> -> !vec
      simulation.ref.store %value4 to %field4 : !vec, !simulation.ref<!vec>
      simulation.return
    }
    simulation.func @check(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 4 : i64} {
      %source = simulation.context.storage %ctx[1] : !simulation.ref<!words>
      %destination = simulation.context.storage %ctx[2] : !simulation.ref<!req>
      %source4 = simulation.context.storage %ctx[3] : !simulation.ref<!vec>
      %destination4 = simulation.context.storage %ctx[4] : !simulation.ref<!rec>
      %pattern = arith.constant 1512366075204170947332355369683137040 : i128
      %words = simulation.packed.unflatten %pattern : (i128) -> !words
      simulation.ref.store %words to %source : !words, !simulation.ref<!words>
      %ones = simulation.logic.constant -1 : i256, 0 : i256 : !simulation.logic<256>
      %req = simulation.packed.unflatten %ones : (!simulation.logic<256>) -> !req
      simulation.ref.store %req to %destination : !req, !simulation.ref<!req>
      %v4 = simulation.logic.constant 447406094198198612292954072485 : i100, 1188422437713965063903159255055 : i100 : !vec
      simulation.ref.store %v4 to %source4 : !vec, !simulation.ref<!vec>
      %ones4 = simulation.logic.constant -1 : i176, 0 : i176 : !simulation.logic<176>
      %rec = simulation.packed.unflatten %ones4 : (!simulation.logic<176>) -> !rec
      simulation.ref.store %rec to %destination4 : !rec, !simulation.ref<!rec>
      simulation.call @copy(%ctx) : (!simulation.context) -> ()
      %out = arith.constant 1 : i32
      %fmt = simulation.bytes.constant "%h\n%b"
      %d = simulation.ref.load %destination : !simulation.ref<!req> -> !req
      %d4 = simulation.ref.load %destination4 : !simulation.ref<!rec> -> !rec
      %f = simulation.packed.flatten %d : (!req) -> !simulation.logic<256>
      %f4 = simulation.packed.flatten %d4 : (!rec) -> !simulation.logic<176>
      simulation.display %ctx to %out(%fmt, %f, %f4) newline = true radix = <binary> flags = [0, 0, 0] : !simulation.bytes, !simulation.logic<256>, !simulation.logic<176>
      %status = arith.constant 0 : i32
      simulation.finish %ctx, %status
      simulation.return
    }
  }
}
