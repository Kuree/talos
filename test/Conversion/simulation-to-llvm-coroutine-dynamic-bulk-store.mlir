// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --implicit-check-not='llvm.call @talos_rt_v1_native_state_store' --implicit-check-not='llvm.call @talos_rt_v1_native_state_load_plane'

// Dynamic bulk splat stores (IEEE 1800-2023 7.4.5, 10.9.1) across 4-state
// (unwatched and watched) and 2-state packed/unpacked arrays, packed/unpacked
// structs and unions, narrow (64b, 96b), odd byte width (136b), const-place
// memcpy, unaligned packedOffset=1, dyn_extract, and >512B (1024B) loop stores.
// All lower to vector/scalar LLVM stores or memcpy without wide ints or RT calls.

// CHECK-LABEL: llvm.func @store_all.__talos_eval_body_0(
// CHECK-NOT: i256
// CHECK-NOT: i136
// CHECK-NOT: i8192
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : vector<4xi64>, !llvm.ptr
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : vector<4xi64>, !llvm.ptr
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : vector<2xi64>, !llvm.ptr
// CHECK: "llvm.intr.memcpy"(
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i64, !llvm.ptr
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : vector<8xi64>, !llvm.ptr
// CHECK-NOT: i256
// CHECK-NOT: i136
// CHECK-NOT: i8192
// CHECK: llvm.return

!c = !simulation.context
!p = !simulation.process
!bit = !simulation.logic<1>
!idx = !simulation.logic<2>
!w2 = !simulation.packed_array<31 : 0 x i1>
!w4 = !simulation.packed_array<31 : 0 x !bit>
!r4 = !simulation.packed_array<7 : 0 x !w4>
!m4 = !simulation.unpacked_array<0 : 3 x !r4>
!pr2 = !simulation.packed_array<7 : 0 x !w2>
!pm2 = !simulation.packed_array<3 : 0 x !pr2>
!ur2 = !simulation.unpacked_array<0 : 7 x i32>
!um2 = !simulation.unpacked_array<0 : 3 x !ur2>
!ur4 = !simulation.unpacked_array<0 : 7 x !w4>
!um4 = !simulation.unpacked_array<0 : 3 x !ur4>
!ps = !simulation.packed_struct<[#simulation.field<name = "a", type = !simulation.logic<16>, ordinal = 0, packedOffset = 16>, #simulation.field<name = "b", type = i16, ordinal = 1, packedOffset = 0>]>
!psr = !simulation.packed_array<7 : 0 x !ps>
!psm = !simulation.unpacked_array<0 : 3 x !psr>
!us = !simulation.unpacked_struct<[#simulation.field<name = "a", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = i32, ordinal = 1, packedOffset = 0>]>
!usr = !simulation.unpacked_array<0 : 3 x !us>
!usm = !simulation.unpacked_array<0 : 3 x !usr>
!pu = !simulation.packed_union<fields = [#simulation.field<name = "a", type = !simulation.logic<32>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>
!pur = !simulation.packed_array<7 : 0 x !pu>
!pum = !simulation.unpacked_array<0 : 3 x !pur>
!uu = !simulation.unpacked_union<fields = [#simulation.field<name = "a", type = i64, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>
!uur = !simulation.unpacked_array<0 : 3 x !uu>
!uum = !simulation.unpacked_array<0 : 3 x !uur>
!b2 = !simulation.packed_array<7 : 0 x i1>
!o136 = !simulation.packed_array<16 : 0 x !b2>
!om = !simulation.unpacked_array<0 : 3 x !o136>
!r64 = !simulation.packed_array<1 : 0 x !w2>
!m64 = !simulation.unpacked_array<0 : 3 x !r64>
!r96 = !simulation.packed_array<2 : 0 x !w2>
!m96 = !simulation.unpacked_array<0 : 3 x !r96>
!ust = !simulation.packed_struct<[#simulation.field<name = "rows", type = !pm2, ordinal = 0, packedOffset = 1>, #simulation.field<name = "flag", type = !bit, ordinal = 1, packedOffset = 0>]>
!v512 = !simulation.packed_array<511 : 0 x !bit>
!br = !simulation.unpacked_array<0 : 255 x i32>
!bm = !simulation.unpacked_array<0 : 1 x !br>

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32} {
  simulation.design @dynamic_bulk_store {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !idx design
    simulation.storage.decl 2 in 0 : i2 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 4 in 0 : !w2 design
    simulation.storage.decl 5 in 0 : !w4 design
    simulation.storage.decl 6 in 0 : !ps design
    simulation.storage.decl 7 in 0 : !us design
    simulation.storage.decl 8 in 0 : !pu design
    simulation.storage.decl 9 in 0 : !uu design
    simulation.storage.decl 10 in 0 : !b2 design
    simulation.storage.decl 11 in 0 : !m4 design
    simulation.storage.decl 12 in 0 : !m4 design
    simulation.storage.decl 13 in 0 : !w4 design
    simulation.storage.decl 14 in 0 : !pm2 design
    simulation.storage.decl 15 in 0 : !um2 design
    simulation.storage.decl 16 in 0 : !um4 design
    simulation.storage.decl 17 in 0 : !psm design
    simulation.storage.decl 18 in 0 : !usm design
    simulation.storage.decl 19 in 0 : !pum design
    simulation.storage.decl 20 in 0 : !uum design
    simulation.storage.decl 21 in 0 : !om design
    simulation.storage.decl 22 in 0 : !m64 design
    simulation.storage.decl 23 in 0 : !m96 design
    simulation.storage.decl 24 in 0 : !ust design
    simulation.storage.decl 25 in 0 : !v512 design
    simulation.storage.decl 26 in 0 : !bm design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "store_all"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "watch"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %c[0] : !simulation.ref<!bit>
      %m1 = simulation.context.storage %c[12] : !simulation.ref<!m4>
      %out = simulation.context.storage %c[13] : !simulation.ref<!w4>
      %a = simulation.spawn @clock(%c, %clk) : !c, !simulation.ref<!bit> -> !p
      %b = simulation.spawn @store_all(%c, %clk) : !c, !simulation.ref<!bit> -> !p
      %w = simulation.spawn @watch(%c, %m1, %out) : !c, !simulation.ref<!m4>, !simulation.ref<!w4> -> !p
      simulation.return
    }
    simulation.func @store_all(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<!bit> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %clk to ^r <{site = #schedule.continuation<id = 2>}> : !simulation.ref<!bit>
    ^r:
      %ir4 = simulation.context.storage %c[1] : !simulation.ref<!idx>
      %i4 = simulation.ref.load %ir4 : !simulation.ref<!idx> -> !idx
      %i65 = simulation.logic.resize %i4 signed = false : !idx -> !simulation.logic<65>
      %ir2 = simulation.context.storage %c[2] : !simulation.ref<i2>
      %i2 = simulation.ref.load %ir2 : !simulation.ref<i2> -> i2
      %i32 = arith.extui %i2 : i2 to i32
      %or = simulation.context.storage %c[3] : !simulation.ref<i32>
      %off = simulation.ref.load %or : !simulation.ref<i32> -> i32
      %w2r = simulation.context.storage %c[4] : !simulation.ref<!w2>
      %w2 = simulation.ref.load %w2r : !simulation.ref<!w2> -> !w2
      %w2i = simulation.packed.flatten %w2 : (!w2) -> i32
      %w4r = simulation.context.storage %c[5] : !simulation.ref<!w4>
      %w4 = simulation.ref.load %w4r : !simulation.ref<!w4> -> !w4

      // 4-state 256b unwatched + watched dynamic stores.
      %r4 = simulation.aggregate.splat %w4 : (!w4) -> !r4
      %m0 = simulation.context.storage %c[11] : !simulation.ref<!m4>
      %e0 = simulation.ref.array_element %m0[%i65] : (!simulation.ref<!m4>, !simulation.logic<65>) -> !simulation.ref<!r4>
      simulation.ref.store %r4 to %e0 : !r4, !simulation.ref<!r4>
      %m1 = simulation.context.storage %c[12] : !simulation.ref<!m4>
      %e1 = simulation.ref.array_element %m1[%i65] : (!simulation.ref<!m4>, !simulation.logic<65>) -> !simulation.ref<!r4>
      simulation.ref.store %r4 to %e1 : !r4, !simulation.ref<!r4>

      // 2-state/4-state packed/unpacked arrays, structs, unions, odd/narrow widths, const memcpy.
      %pm2 = simulation.context.storage %c[14] : !simulation.ref<!pm2>
      %pr2 = simulation.aggregate.splat %w2 : (!w2) -> !pr2
      %ep2 = simulation.ref.array_element %pm2[%i32] : (!simulation.ref<!pm2>, i32) -> !simulation.ref<!pr2>
      simulation.ref.store %pr2 to %ep2 : !pr2, !simulation.ref<!pr2>
      %ec2 = simulation.ref.subelement %pm2[[1]] : !simulation.ref<!pm2> -> !simulation.ref<!pr2>
      simulation.ref.store %pr2 to %ec2 : !pr2, !simulation.ref<!pr2>
      %um2 = simulation.context.storage %c[15] : !simulation.ref<!um2>
      %ur2 = simulation.aggregate.splat %w2i : (i32) -> !ur2
      %eu2 = simulation.ref.array_element %um2[%i32] : (!simulation.ref<!um2>, i32) -> !simulation.ref<!ur2>
      simulation.ref.store %ur2 to %eu2 : !ur2, !simulation.ref<!ur2>
      %um4 = simulation.context.storage %c[16] : !simulation.ref<!um4>
      %ur4 = simulation.aggregate.splat %w4 : (!w4) -> !ur4
      %eu4 = simulation.ref.array_element %um4[%i32] : (!simulation.ref<!um4>, i32) -> !simulation.ref<!ur4>
      simulation.ref.store %ur4 to %eu4 : !ur4, !simulation.ref<!ur4>
      %psr = simulation.context.storage %c[6] : !simulation.ref<!ps>
      %ps = simulation.ref.load %psr : !simulation.ref<!ps> -> !ps
      %psm = simulation.context.storage %c[17] : !simulation.ref<!psm>
      %sps = simulation.aggregate.splat %ps : (!ps) -> !psr
      %eps = simulation.ref.array_element %psm[%i32] : (!simulation.ref<!psm>, i32) -> !simulation.ref<!psr>
      simulation.ref.store %sps to %eps : !psr, !simulation.ref<!psr>
      %usr = simulation.context.storage %c[7] : !simulation.ref<!us>
      %us = simulation.ref.load %usr : !simulation.ref<!us> -> !us
      %usm = simulation.context.storage %c[18] : !simulation.ref<!usm>
      %sus = simulation.aggregate.splat %us : (!us) -> !usr
      %eus = simulation.ref.array_element %usm[%i32] : (!simulation.ref<!usm>, i32) -> !simulation.ref<!usr>
      simulation.ref.store %sus to %eus : !usr, !simulation.ref<!usr>
      %pur = simulation.context.storage %c[8] : !simulation.ref<!pu>
      %pu = simulation.ref.load %pur : !simulation.ref<!pu> -> !pu
      %pum = simulation.context.storage %c[19] : !simulation.ref<!pum>
      %spu = simulation.aggregate.splat %pu : (!pu) -> !pur
      %epu = simulation.ref.array_element %pum[%i32] : (!simulation.ref<!pum>, i32) -> !simulation.ref<!pur>
      simulation.ref.store %spu to %epu : !pur, !simulation.ref<!pur>
      %uur = simulation.context.storage %c[9] : !simulation.ref<!uu>
      %uu = simulation.ref.load %uur : !simulation.ref<!uu> -> !uu
      %uum = simulation.context.storage %c[20] : !simulation.ref<!uum>
      %suu = simulation.aggregate.splat %uu : (!uu) -> !uur
      %euu = simulation.ref.array_element %uum[%i32] : (!simulation.ref<!uum>, i32) -> !simulation.ref<!uur>
      simulation.ref.store %suu to %euu : !uur, !simulation.ref<!uur>
      %b2r = simulation.context.storage %c[10] : !simulation.ref<!b2>
      %b2 = simulation.ref.load %b2r : !simulation.ref<!b2> -> !b2
      %om = simulation.context.storage %c[21] : !simulation.ref<!om>
      %so = simulation.aggregate.splat %b2 : (!b2) -> !o136
      %eo = simulation.ref.array_element %om[%i32] : (!simulation.ref<!om>, i32) -> !simulation.ref<!o136>
      simulation.ref.store %so to %eo : !o136, !simulation.ref<!o136>
      %m64 = simulation.context.storage %c[22] : !simulation.ref<!m64>
      %s64 = simulation.aggregate.splat %w2 : (!w2) -> !r64
      %e64 = simulation.ref.array_element %m64[%i32] : (!simulation.ref<!m64>, i32) -> !simulation.ref<!r64>
      simulation.ref.store %s64 to %e64 : !r64, !simulation.ref<!r64>
      %m96 = simulation.context.storage %c[23] : !simulation.ref<!m96>
      %s96 = simulation.aggregate.splat %w2 : (!w2) -> !r96
      %e96 = simulation.ref.array_element %m96[%i32] : (!simulation.ref<!m96>, i32) -> !simulation.ref<!r96>
      simulation.ref.store %s96 to %e96 : !r96, !simulation.ref<!r96>

      // Unaligned packedOffset=1, dyn_extract, and 1024B (>512B) loop store.
      %st = simulation.context.storage %c[24] : !simulation.ref<!ust>
      %rr = simulation.ref.subelement %st[[0]] : !simulation.ref<!ust> -> !simulation.ref<!pm2>
      %re = simulation.ref.array_element %rr[%i32] : (!simulation.ref<!pm2>, i32) -> !simulation.ref<!pr2>
      simulation.ref.store %pr2 to %re : !pr2, !simulation.ref<!pr2>
      %vec = simulation.context.storage %c[25] : !simulation.ref<!v512>
      %sl = simulation.ref.dyn_extract %vec from %off : (!simulation.ref<!v512>, i32) -> !simulation.ref<!r4>
      simulation.ref.store %r4 to %sl : !r4, !simulation.ref<!r4>
      %bm = simulation.context.storage %c[26] : !simulation.ref<!bm>
      %bi1 = arith.trunci %i2 : i2 to i1
      %bi = arith.extui %bi1 : i1 to i32
      %be = simulation.ref.array_element %bm[%bi] : (!simulation.ref<!bm>, i32) -> !simulation.ref<!br>
      %bs = simulation.aggregate.splat %w2i : (i32) -> !br
      simulation.ref.store %bs to %be : !br, !simulation.ref<!br>
      cf.br ^w
    }
    simulation.func @watch(%c: !c {simulation.capture_kind = 0 : i32}, %m1: !simulation.ref<!m4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 12 : i64}, %out: !simulation.ref<!w4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 13 : i64}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      cf.br ^r
    ^r:
      %el = simulation.ref.subelement %m1[[0, 0]] : !simulation.ref<!m4> -> !simulation.ref<!w4>
      %v = simulation.ref.load %el : !simulation.ref<!w4> -> !w4
      simulation.ref.store %v to %out : !w4, !simulation.ref<!w4>
      simulation.suspend.change %m1 to ^r <{site = #schedule.continuation<id = 3>}> : !simulation.ref<!m4>
    }
    simulation.func @clock(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<!bit> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^t <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^t:
      %o = simulation.ref.load %clk : !simulation.ref<!bit> -> !bit
      %n = simulation.logic.unary bit_not %o : (!bit) -> !bit
      simulation.ref.store %n to %clk : !bit, !simulation.ref<!bit>
      cf.br ^w
    }
  }
}
