// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --implicit-check-not='llvm.call @talos_rt_v1_native_state_store' --implicit-check-not='llvm.call @talos_rt_v1_native_state_load_plane'

// Case 1: 4-state packed array (>128 bits, 256 bits) splat stored to a dynamic
// element of an unpacked array, both unwatched and watched by another process
// (IEEE 1800-2023 7.4.5, 10.9.1). Uses vector<4xi64> stores without i256 or
// runtime calls.
// CHECK-LABEL: llvm.func @store_packed_4s.__talos_eval_body_0(
// CHECK-NOT: i256
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : vector<4xi64>, !llvm.ptr
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : vector<4xi64>, !llvm.ptr
// CHECK-NOT: i256
// CHECK: llvm.return
!bit = !simulation.logic<1>
!word = !simulation.packed_array<31 : 0 x !bit>
!row = !simulation.packed_array<7 : 0 x !word>
!mem = !simulation.unpacked_array<0 : 3 x !row>
!index = !simulation.logic<2>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32} {
  simulation.design @packed_4s_dynamic {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !index design
    simulation.storage.decl 2 in 0 : !word design
    simulation.storage.decl 3 in 0 : !mem design
    simulation.storage.decl 4 in 0 : !mem design
    simulation.storage.decl 5 in 0 : !word design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "store_packed_4s"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "watch"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<!bit>
      %idx = simulation.context.storage %ctx[1] : !simulation.ref<!index>
      %w = simulation.context.storage %ctx[2] : !simulation.ref<!word>
      %m0 = simulation.context.storage %ctx[3] : !simulation.ref<!mem>
      %m1 = simulation.context.storage %ctx[4] : !simulation.ref<!mem>
      %out = simulation.context.storage %ctx[5] : !simulation.ref<!word>
      %a = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<!bit> -> !simulation.process
      %b = simulation.spawn @store_packed_4s(%ctx, %clk, %idx, %w, %m0, %m1) : !simulation.context, !simulation.ref<!bit>, !simulation.ref<!index>, !simulation.ref<!word>, !simulation.ref<!mem>, !simulation.ref<!mem> -> !simulation.process
      %c = simulation.spawn @watch(%ctx, %m1, %out) : !simulation.context, !simulation.ref<!mem>, !simulation.ref<!word> -> !simulation.process
      simulation.return
    }
    simulation.func @store_packed_4s(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<!bit> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %idx: !simulation.ref<!index> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %w: !simulation.ref<!word> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %m0: !simulation.ref<!mem> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %m1: !simulation.ref<!mem> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^run <{site = #schedule.continuation<id = 2>}> : !simulation.ref<!bit>
    ^run:
      %v = simulation.ref.load %w : !simulation.ref<!word> -> !word
      %row = simulation.aggregate.splat %v : (!word) -> !row
      %i = simulation.ref.load %idx : !simulation.ref<!index> -> !index
      %wide = simulation.logic.resize %i signed = false : !index -> !simulation.logic<65>
      %to0 = simulation.ref.array_element %m0[%wide] : (!simulation.ref<!mem>, !simulation.logic<65>) -> !simulation.ref<!row>
      simulation.ref.store %row to %to0 : !row, !simulation.ref<!row>
      %to1 = simulation.ref.array_element %m1[%wide] : (!simulation.ref<!mem>, !simulation.logic<65>) -> !simulation.ref<!row>
      simulation.ref.store %row to %to1 : !row, !simulation.ref<!row>
      cf.br ^wait
    }
    simulation.func @watch(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %m1: !simulation.ref<!mem> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, %out: !simulation.ref<!word> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      cf.br ^run
    ^run:
      %elem = simulation.ref.subelement %m1[[0, 0]] : !simulation.ref<!mem> -> !simulation.ref<!word>
      %v = simulation.ref.load %elem : !simulation.ref<!word> -> !word
      simulation.ref.store %v to %out : !word, !simulation.ref<!word>
      simulation.suspend.change %m1 to ^run <{site = #schedule.continuation<id = 3>}> : !simulation.ref<!mem>
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<!bit> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<!bit> -> !bit
      %new = simulation.logic.unary bit_not %old : (!bit) -> !bit
      simulation.ref.store %new to %clk : !bit, !simulation.ref<!bit>
      cf.br ^wait
    }
  }
}

// -----

// Case 2: 2-state packed array (>128 bits), unpacked array (2-state and
// 4-state), packed/unpacked structs, packed/unpacked unions, narrow (<=64 and
// 96 bits), odd byte width (17 bytes = 136 bits), and constant-place memcpy.
// CHECK-LABEL: llvm.func @store_types.__talos_eval_body_0(
// CHECK-NOT: i256
// CHECK-NOT: i136
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : vector<4xi64>, !llvm.ptr
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : vector<2xi64>, !llvm.ptr
// CHECK: "llvm.intr.memcpy"(
// CHECK-NOT: i256
// CHECK-NOT: i136
// CHECK: llvm.return
!bit = !simulation.logic<1>
!word2 = !simulation.packed_array<31 : 0 x i1>
!word4 = !simulation.packed_array<31 : 0 x !bit>
!prow2 = !simulation.packed_array<7 : 0 x !word2>
!pmem2 = !simulation.packed_array<3 : 0 x !prow2>
!urow2 = !simulation.unpacked_array<0 : 7 x i32>
!umem2 = !simulation.unpacked_array<0 : 3 x !urow2>
!urow4 = !simulation.unpacked_array<0 : 7 x !word4>
!umem4 = !simulation.unpacked_array<0 : 3 x !urow4>
!pstruct = !simulation.packed_struct<[
  #simulation.field<name = "a", type = !simulation.logic<16>, ordinal = 0, packedOffset = 16>,
  #simulation.field<name = "b", type = i16, ordinal = 1, packedOffset = 0>
]>
!psrow = !simulation.packed_array<7 : 0 x !pstruct>
!psmem = !simulation.unpacked_array<0 : 3 x !psrow>
!ustruct = !simulation.unpacked_struct<[
  #simulation.field<name = "a", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i32, ordinal = 1, packedOffset = 0>
]>
!usrow = !simulation.unpacked_array<0 : 3 x !ustruct>
!usmem = !simulation.unpacked_array<0 : 3 x !usrow>
!punion = !simulation.packed_union<fields = [
  #simulation.field<name = "a", type = !simulation.logic<32>, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i32, ordinal = 1, packedOffset = 0>
], isTagged = false>
!purow = !simulation.packed_array<7 : 0 x !punion>
!pumem = !simulation.unpacked_array<0 : 3 x !purow>
!uunion = !simulation.unpacked_union<fields = [
  #simulation.field<name = "a", type = i64, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i32, ordinal = 1, packedOffset = 0>
], isTagged = false>
!uurow = !simulation.unpacked_array<0 : 3 x !uunion>
!uumem = !simulation.unpacked_array<0 : 3 x !uurow>
!byte2 = !simulation.packed_array<7 : 0 x i1>
!odd136 = !simulation.packed_array<16 : 0 x !byte2>
!oddmem = !simulation.unpacked_array<0 : 3 x !odd136>
!row64 = !simulation.packed_array<1 : 0 x !word2>
!mem64 = !simulation.unpacked_array<0 : 3 x !row64>
!row96 = !simulation.packed_array<2 : 0 x !word2>
!mem96 = !simulation.unpacked_array<0 : 3 x !row96>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32} {
  simulation.design @type_coverage {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : i2 design
    simulation.storage.decl 2 in 0 : !word2 design
    simulation.storage.decl 3 in 0 : !word4 design
    simulation.storage.decl 4 in 0 : !pstruct design
    simulation.storage.decl 5 in 0 : !ustruct design
    simulation.storage.decl 6 in 0 : !punion design
    simulation.storage.decl 7 in 0 : !uunion design
    simulation.storage.decl 8 in 0 : !byte2 design
    simulation.storage.decl 9 in 0 : !pmem2 design
    simulation.storage.decl 10 in 0 : !umem2 design
    simulation.storage.decl 11 in 0 : !umem4 design
    simulation.storage.decl 12 in 0 : !psmem design
    simulation.storage.decl 13 in 0 : !usmem design
    simulation.storage.decl 14 in 0 : !pumem design
    simulation.storage.decl 15 in 0 : !uumem design
    simulation.storage.decl 16 in 0 : !oddmem design
    simulation.storage.decl 17 in 0 : !mem64 design
    simulation.storage.decl 18 in 0 : !mem96 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "store_types"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<!bit>
      %a = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<!bit> -> !simulation.process
      %b = simulation.spawn @store_types(%ctx, %clk) : !simulation.context, !simulation.ref<!bit> -> !simulation.process
      simulation.return
    }
    simulation.func @store_types(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<!bit> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^run <{site = #schedule.continuation<id = 2>}> : !simulation.ref<!bit>
    ^run:
      %idxRef = simulation.context.storage %ctx[1] : !simulation.ref<i2>
      %i = simulation.ref.load %idxRef : !simulation.ref<i2> -> i2
      %i32 = arith.extui %i : i2 to i32

      %w2Ref = simulation.context.storage %ctx[2] : !simulation.ref<!word2>
      %w2 = simulation.ref.load %w2Ref : !simulation.ref<!word2> -> !word2
      %w2i = simulation.packed.flatten %w2 : (!word2) -> i32
      %pm2 = simulation.context.storage %ctx[9] : !simulation.ref<!pmem2>
      %pr2 = simulation.aggregate.splat %w2 : (!word2) -> !prow2
      %pm2Elem = simulation.ref.array_element %pm2[%i32] : (!simulation.ref<!pmem2>, i32) -> !simulation.ref<!prow2>
      simulation.ref.store %pr2 to %pm2Elem : !prow2, !simulation.ref<!prow2>
      %pm2Const = simulation.ref.subelement %pm2[[1]] : !simulation.ref<!pmem2> -> !simulation.ref<!prow2>
      simulation.ref.store %pr2 to %pm2Const : !prow2, !simulation.ref<!prow2>

      %um2 = simulation.context.storage %ctx[10] : !simulation.ref<!umem2>
      %ur2 = simulation.aggregate.splat %w2i : (i32) -> !urow2
      %um2Elem = simulation.ref.array_element %um2[%i32] : (!simulation.ref<!umem2>, i32) -> !simulation.ref<!urow2>
      simulation.ref.store %ur2 to %um2Elem : !urow2, !simulation.ref<!urow2>

      %w4Ref = simulation.context.storage %ctx[3] : !simulation.ref<!word4>
      %w4 = simulation.ref.load %w4Ref : !simulation.ref<!word4> -> !word4
      %um4 = simulation.context.storage %ctx[11] : !simulation.ref<!umem4>
      %ur4 = simulation.aggregate.splat %w4 : (!word4) -> !urow4
      %um4Elem = simulation.ref.array_element %um4[%i32] : (!simulation.ref<!umem4>, i32) -> !simulation.ref<!urow4>
      simulation.ref.store %ur4 to %um4Elem : !urow4, !simulation.ref<!urow4>

      %psRef = simulation.context.storage %ctx[4] : !simulation.ref<!pstruct>
      %ps = simulation.ref.load %psRef : !simulation.ref<!pstruct> -> !pstruct
      %psm = simulation.context.storage %ctx[12] : !simulation.ref<!psmem>
      %psr = simulation.aggregate.splat %ps : (!pstruct) -> !psrow
      %psmElem = simulation.ref.array_element %psm[%i32] : (!simulation.ref<!psmem>, i32) -> !simulation.ref<!psrow>
      simulation.ref.store %psr to %psmElem : !psrow, !simulation.ref<!psrow>

      %usRef = simulation.context.storage %ctx[5] : !simulation.ref<!ustruct>
      %us = simulation.ref.load %usRef : !simulation.ref<!ustruct> -> !ustruct
      %usm = simulation.context.storage %ctx[13] : !simulation.ref<!usmem>
      %usr = simulation.aggregate.splat %us : (!ustruct) -> !usrow
      %usmElem = simulation.ref.array_element %usm[%i32] : (!simulation.ref<!usmem>, i32) -> !simulation.ref<!usrow>
      simulation.ref.store %usr to %usmElem : !usrow, !simulation.ref<!usrow>

      %puRef = simulation.context.storage %ctx[6] : !simulation.ref<!punion>
      %pu = simulation.ref.load %puRef : !simulation.ref<!punion> -> !punion
      %pum = simulation.context.storage %ctx[14] : !simulation.ref<!pumem>
      %pur = simulation.aggregate.splat %pu : (!punion) -> !purow
      %pumElem = simulation.ref.array_element %pum[%i32] : (!simulation.ref<!pumem>, i32) -> !simulation.ref<!purow>
      simulation.ref.store %pur to %pumElem : !purow, !simulation.ref<!purow>

      %uuRef = simulation.context.storage %ctx[7] : !simulation.ref<!uunion>
      %uu = simulation.ref.load %uuRef : !simulation.ref<!uunion> -> !uunion
      %uum = simulation.context.storage %ctx[15] : !simulation.ref<!uumem>
      %uur = simulation.aggregate.splat %uu : (!uunion) -> !uurow
      %uumElem = simulation.ref.array_element %uum[%i32] : (!simulation.ref<!uumem>, i32) -> !simulation.ref<!uurow>
      simulation.ref.store %uur to %uumElem : !uurow, !simulation.ref<!uurow>

      %b2Ref = simulation.context.storage %ctx[8] : !simulation.ref<!byte2>
      %b2 = simulation.ref.load %b2Ref : !simulation.ref<!byte2> -> !byte2
      %oddm = simulation.context.storage %ctx[16] : !simulation.ref<!oddmem>
      %oddr = simulation.aggregate.splat %b2 : (!byte2) -> !odd136
      %oddElem = simulation.ref.array_element %oddm[%i32] : (!simulation.ref<!oddmem>, i32) -> !simulation.ref<!odd136>
      simulation.ref.store %oddr to %oddElem : !odd136, !simulation.ref<!odd136>

      %m64 = simulation.context.storage %ctx[17] : !simulation.ref<!mem64>
      %r64 = simulation.aggregate.splat %w2 : (!word2) -> !row64
      %m64Elem = simulation.ref.array_element %m64[%i32] : (!simulation.ref<!mem64>, i32) -> !simulation.ref<!row64>
      simulation.ref.store %r64 to %m64Elem : !row64, !simulation.ref<!row64>

      %m96 = simulation.context.storage %ctx[18] : !simulation.ref<!mem96>
      %r96 = simulation.aggregate.splat %w2 : (!word2) -> !row96
      %m96Elem = simulation.ref.array_element %m96[%i32] : (!simulation.ref<!mem96>, i32) -> !simulation.ref<!row96>
      simulation.ref.store %r96 to %m96Elem : !row96, !simulation.ref<!row96>
      cf.br ^wait
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<!bit> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<!bit> -> !bit
      %new = simulation.logic.unary bit_not %old : (!bit) -> !bit
      simulation.ref.store %new to %clk : !bit, !simulation.ref<!bit>
      cf.br ^wait
    }
  }
}

// -----

// Case 3: Unaligned dynamic store (packed array at packedOffset = 1 inside a
// packed struct), dynamic part-select (overhanging/partial), and wide >512B
// loop store (1024 bytes = 256 x i32). No runtime store calls or integers
// wider than 64 bits.
// CHECK-LABEL: llvm.func @store_special.__talos_eval_body_0(
// CHECK-NOT: i256
// CHECK-NOT: i8192
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i64, !llvm.ptr
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : vector<8xi64>, !llvm.ptr
// CHECK-NOT: i256
// CHECK-NOT: i8192
// CHECK: llvm.return
!bit = !simulation.logic<1>
!word2 = !simulation.packed_array<31 : 0 x i1>
!row256 = !simulation.packed_array<7 : 0 x !word2>
!rows4 = !simulation.packed_array<3 : 0 x !row256>
!unaligned_struct = !simulation.packed_struct<[
  #simulation.field<name = "rows", type = !rows4, ordinal = 0, packedOffset = 1>,
  #simulation.field<name = "flag", type = !bit, ordinal = 1, packedOffset = 0>
]>
!vec512 = !simulation.packed_array<511 : 0 x !bit>
!word4 = !simulation.packed_array<31 : 0 x !bit>
!row4 = !simulation.packed_array<7 : 0 x !word4>
!bigrow = !simulation.unpacked_array<0 : 255 x i32>
!bigmem = !simulation.unpacked_array<0 : 1 x !bigrow>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32} {
  simulation.design @special_geometries {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : i2 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : !word2 design
    simulation.storage.decl 4 in 0 : !word4 design
    simulation.storage.decl 5 in 0 : !unaligned_struct design
    simulation.storage.decl 6 in 0 : !vec512 design
    simulation.storage.decl 7 in 0 : !bigmem design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "store_special"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<!bit>
      %a = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<!bit> -> !simulation.process
      %b = simulation.spawn @store_special(%ctx, %clk) : !simulation.context, !simulation.ref<!bit> -> !simulation.process
      simulation.return
    }
    simulation.func @store_special(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<!bit> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^run <{site = #schedule.continuation<id = 2>}> : !simulation.ref<!bit>
    ^run:
      %iRef = simulation.context.storage %ctx[1] : !simulation.ref<i2>
      %i = simulation.ref.load %iRef : !simulation.ref<i2> -> i2
      %i32 = arith.extui %i : i2 to i32
      %offRef = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %off = simulation.ref.load %offRef : !simulation.ref<i32> -> i32

      %w2Ref = simulation.context.storage %ctx[3] : !simulation.ref<!word2>
      %w2 = simulation.ref.load %w2Ref : !simulation.ref<!word2> -> !word2
      %w2i = simulation.packed.flatten %w2 : (!word2) -> i32
      %st = simulation.context.storage %ctx[5] : !simulation.ref<!unaligned_struct>
      %rowsRef = simulation.ref.subelement %st[[0]] : !simulation.ref<!unaligned_struct> -> !simulation.ref<!rows4>
      %rowElem = simulation.ref.array_element %rowsRef[%i32] : (!simulation.ref<!rows4>, i32) -> !simulation.ref<!row256>
      %r256 = simulation.aggregate.splat %w2 : (!word2) -> !row256
      simulation.ref.store %r256 to %rowElem : !row256, !simulation.ref<!row256>

      %w4Ref = simulation.context.storage %ctx[4] : !simulation.ref<!word4>
      %w4 = simulation.ref.load %w4Ref : !simulation.ref<!word4> -> !word4
      %vec = simulation.context.storage %ctx[6] : !simulation.ref<!vec512>
      %slice = simulation.ref.dyn_extract %vec from %off : (!simulation.ref<!vec512>, i32) -> !simulation.ref<!row4>
      %r4 = simulation.aggregate.splat %w4 : (!word4) -> !row4
      simulation.ref.store %r4 to %slice : !row4, !simulation.ref<!row4>

      %big = simulation.context.storage %ctx[7] : !simulation.ref<!bigmem>
      %bigIdx = arith.trunci %i : i2 to i1
      %bigIdx32 = arith.extui %bigIdx : i1 to i32
      %bigElem = simulation.ref.array_element %big[%bigIdx32] : (!simulation.ref<!bigmem>, i32) -> !simulation.ref<!bigrow>
      %bigSplat = simulation.aggregate.splat %w2i : (i32) -> !bigrow
      simulation.ref.store %bigSplat to %bigElem : !bigrow, !simulation.ref<!bigrow>
      cf.br ^wait
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<!bit> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<!bit> -> !bit
      %new = simulation.logic.unary bit_not %old : (!bit) -> !bit
      simulation.ref.store %new to %clk : !bit, !simulation.ref<!bit>
      cf.br ^wait
    }
  }
}
