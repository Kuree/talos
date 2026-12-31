// RUN: talos-opt %s --test-talos-activation-support -o /dev/null 2>&1 | FileCheck %s

// Type and operation coverage for ActivationSupportAnalysis:
// packed vectors (2-state and 4-state, <=64, 65..128, >128 bits), unpacked
// arrays, structs, and unions (stack-sized vs >16 KiB), strings vs other
// managed handles, across load, store, copy, alloc, net/driver read, nba,
// calls, and random operations.

!arr2 = !simulation.unpacked_array<0 : 3 x i32>
!arr4 = !simulation.unpacked_array<0 : 3 x !simulation.logic<64>>
!struct2 = !simulation.unpacked_struct<[
    #simulation.field<name = "a", type = i64, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "b", type = i80, ordinal = 1, packedOffset = 0>]>
!struct4 = !simulation.unpacked_struct<[
    #simulation.field<name = "a", type = !simulation.logic<32>, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "b", type = !simulation.logic<128>, ordinal = 1, packedOffset = 0>]>
!union2 = !simulation.unpacked_union<fields = [
    #simulation.field<name = "x", type = i32, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "y", type = i96, ordinal = 1, packedOffset = 0>], isTagged = false>
!union4 = !simulation.unpacked_union<fields = [
    #simulation.field<name = "x", type = !simulation.logic<64>, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "y", type = !simulation.logic<160>, ordinal = 1, packedOffset = 0>], isTagged = false>
!huge_arr = !simulation.unpacked_array<0 : 2048 x i64>
!huge_struct = !simulation.unpacked_struct<[
    #simulation.field<name = "buf", type = !huge_arr, ordinal = 0, packedOffset = 0>]>
!huge_union = !simulation.unpacked_union<fields = [
    #simulation.field<name = "buf", type = !huge_arr, ordinal = 0, packedOffset = 0>,
    #simulation.field<name = "tag", type = i64, ordinal = 1, packedOffset = 0>], isTagged = false>
!queue = !simulation.queue<i32, 0>

// CHECK: ops: load_i32 = depends
// CHECK: ops: load_i64 = depends
// CHECK: ops: load_i96 = depends
// CHECK: ops: load_i160 = depends
// CHECK: ops: load_l32 = depends
// CHECK: ops: load_l64 = depends
// CHECK: ops: load_l96 = depends
// CHECK: ops: load_l160 = depends
// CHECK: ops: load_arr2 = depends
// CHECK: ops: load_arr4 = depends
// CHECK: ops: load_s2 = depends
// CHECK: ops: load_s4 = depends
// CHECK: ops: load_u2 = depends
// CHECK: ops: load_u4 = depends
// CHECK: ops: load_huge_arr = runtime
// CHECK: ops: load_huge_s = runtime
// CHECK: ops: load_huge_u = runtime
// CHECK: ops: copy_arr2 = depends
// CHECK: ops: copy_huge_arr = runtime
// CHECK: ops: copy_str = runtime
// CHECK: ops: load_str = depends
// CHECK: ops: store_str = depends
// CHECK: ops: load_queue = runtime
// CHECK: ops: store_queue = runtime
// CHECK: ops: alloc_i64 = depends
// CHECK: ops: alloc_str = runtime
// CHECK: ops: alloc_queue = runtime
// CHECK: ops: nba_i64 = depends
// CHECK: ops: nba_str = runtime
// CHECK: ops: net_l64 = depends
// CHECK: ops: driver_l64 = depends
// CHECK: ops: legacy_rand = generated
// CHECK: ops: dist_rand = generated
// CHECK: ops: urandom = generated
// CHECK: ops: urandom_range = generated
// CHECK: ops: srandom = generated
// CHECK: ops: rand_state = runtime
// CHECK: ops: pure_call = depends
// CHECK: ops: managed_call = runtime
// CHECK: pure_caller: find_runtime = none
// CHECK: rand_caller: find_runtime = none
// CHECK: state_caller: find_runtime = simulation.random.state
module {
  simulation.design @support_types {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : i96 design
    simulation.storage.decl 3 in 0 : i160 design
    simulation.storage.decl 4 in 0 : !simulation.logic<32> design
    simulation.storage.decl 5 in 0 : !simulation.logic<64> design
    simulation.storage.decl 6 in 0 : !simulation.logic<96> design
    simulation.storage.decl 7 in 0 : !simulation.logic<160> design
    simulation.storage.decl 8 in 0 : !arr2 design
    simulation.storage.decl 9 in 0 : !arr4 design
    simulation.storage.decl 10 in 0 : !struct2 design
    simulation.storage.decl 11 in 0 : !struct4 design
    simulation.storage.decl 12 in 0 : !union2 design
    simulation.storage.decl 13 in 0 : !union4 design
    simulation.storage.decl 14 in 0 : !huge_arr design
    simulation.storage.decl 15 in 0 : !huge_struct design
    simulation.storage.decl 16 in 0 : !huge_union design
    simulation.storage.decl 17 in 0 : !simulation.string design
    simulation.storage.decl 18 in 0 : !queue design
    simulation.net.decl 0 in 0 : !simulation.logic<64> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<64> design
    simulation.code_unit.decl 1 in 0 function hierarchy "ops"
    simulation.code_unit.decl 2 in 0 function hierarchy "pure_fn"
    simulation.code_unit.decl 3 in 0 function hierarchy "str_fn"
    simulation.code_unit.decl 4 in 0 function hierarchy "rand_fn"
    simulation.code_unit.decl 5 in 0 function hierarchy "pure_caller"
    simulation.code_unit.decl 6 in 0 function hierarchy "rand_caller"
    simulation.code_unit.decl 7 in 0 function hierarchy "state_fn"
    simulation.code_unit.decl 8 in 0 function hierarchy "state_caller"

    simulation.func private @ops(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %r0 = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %r1 = simulation.context.storage %ctx[1] : !simulation.ref<i64>
      %r2 = simulation.context.storage %ctx[2] : !simulation.ref<i96>
      %r3 = simulation.context.storage %ctx[3] : !simulation.ref<i160>
      %r4 = simulation.context.storage %ctx[4] : !simulation.ref<!simulation.logic<32>>
      %r5 = simulation.context.storage %ctx[5] : !simulation.ref<!simulation.logic<64>>
      %r6 = simulation.context.storage %ctx[6] : !simulation.ref<!simulation.logic<96>>
      %r7 = simulation.context.storage %ctx[7] : !simulation.ref<!simulation.logic<160>>
      %r8 = simulation.context.storage %ctx[8] : !simulation.ref<!arr2>
      %r9 = simulation.context.storage %ctx[9] : !simulation.ref<!arr4>
      %r10 = simulation.context.storage %ctx[10] : !simulation.ref<!struct2>
      %r11 = simulation.context.storage %ctx[11] : !simulation.ref<!struct4>
      %r12 = simulation.context.storage %ctx[12] : !simulation.ref<!union2>
      %r13 = simulation.context.storage %ctx[13] : !simulation.ref<!union4>
      %r14 = simulation.context.storage %ctx[14] : !simulation.ref<!huge_arr>
      %r15 = simulation.context.storage %ctx[15] : !simulation.ref<!huge_struct>
      %r16 = simulation.context.storage %ctx[16] : !simulation.ref<!huge_union>
      %r17 = simulation.context.storage %ctx[17] : !simulation.ref<!simulation.string>
      %r18 = simulation.context.storage %ctx[18] : !simulation.ref<!queue>
      %net = simulation.context.net %ctx[0] : !simulation.net<!simulation.logic<64>>
      %drv = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.logic<64>>

      %v0 = simulation.ref.load %r0 {test.support = "load_i32"} : !simulation.ref<i32> -> i32
      %v1 = simulation.ref.load %r1 {test.support = "load_i64"} : !simulation.ref<i64> -> i64
      %v2 = simulation.ref.load %r2 {test.support = "load_i96"} : !simulation.ref<i96> -> i96
      %v3 = simulation.ref.load %r3 {test.support = "load_i160"} : !simulation.ref<i160> -> i160
      %v4 = simulation.ref.load %r4 {test.support = "load_l32"} : !simulation.ref<!simulation.logic<32>> -> !simulation.logic<32>
      %v5 = simulation.ref.load %r5 {test.support = "load_l64"} : !simulation.ref<!simulation.logic<64>> -> !simulation.logic<64>
      %v6 = simulation.ref.load %r6 {test.support = "load_l96"} : !simulation.ref<!simulation.logic<96>> -> !simulation.logic<96>
      %v7 = simulation.ref.load %r7 {test.support = "load_l160"} : !simulation.ref<!simulation.logic<160>> -> !simulation.logic<160>
      %v8 = simulation.ref.load %r8 {test.support = "load_arr2"} : !simulation.ref<!arr2> -> !arr2
      %v9 = simulation.ref.load %r9 {test.support = "load_arr4"} : !simulation.ref<!arr4> -> !arr4
      %v10 = simulation.ref.load %r10 {test.support = "load_s2"} : !simulation.ref<!struct2> -> !struct2
      %v11 = simulation.ref.load %r11 {test.support = "load_s4"} : !simulation.ref<!struct4> -> !struct4
      %v12 = simulation.ref.load %r12 {test.support = "load_u2"} : !simulation.ref<!union2> -> !union2
      %v13 = simulation.ref.load %r13 {test.support = "load_u4"} : !simulation.ref<!union4> -> !union4
      %v14 = simulation.ref.load %r14 {test.support = "load_huge_arr"} : !simulation.ref<!huge_arr> -> !huge_arr
      %v15 = simulation.ref.load %r15 {test.support = "load_huge_s"} : !simulation.ref<!huge_struct> -> !huge_struct
      %v16 = simulation.ref.load %r16 {test.support = "load_huge_u"} : !simulation.ref<!huge_union> -> !huge_union

      simulation.ref.copy %r8 to %r8 {test.support = "copy_arr2"} : !simulation.ref<!arr2>
      simulation.ref.copy %r14 to %r14 {test.support = "copy_huge_arr"} : !simulation.ref<!huge_arr>
      simulation.ref.copy %r17 to %r17 {test.support = "copy_str"} : !simulation.ref<!simulation.string>

      %s = simulation.ref.load %r17 {test.support = "load_str"} : !simulation.ref<!simulation.string> -> !simulation.string
      simulation.ref.store %s to %r17 {test.support = "store_str"} : !simulation.string, !simulation.ref<!simulation.string>
      %q = simulation.ref.load %r18 {test.support = "load_queue"} : !simulation.ref<!queue> -> !queue
      simulation.ref.store %q to %r18 {test.support = "store_queue"} : !queue, !simulation.ref<!queue>

      %a0 = simulation.ref.alloc %v1 {test.support = "alloc_i64"} : i64 -> !simulation.ref<i64>
      %a1 = simulation.ref.alloc %s {test.support = "alloc_str"} : !simulation.string -> !simulation.ref<!simulation.string>
      %a2 = simulation.ref.alloc %q {test.support = "alloc_queue"} : !queue -> !simulation.ref<!queue>

      simulation.nba.enqueue %v1 to %r1 {test.support = "nba_i64"} : (i64, !simulation.ref<i64>) -> ()
      simulation.nba.enqueue %s to %r17 {test.support = "nba_str"} : (!simulation.string, !simulation.ref<!simulation.string>) -> ()

      %nv = simulation.net.read %net {test.support = "net_l64"} : !simulation.net<!simulation.logic<64>> -> !simulation.logic<64>
      %dv = simulation.driver.read %drv {test.support = "driver_l64"} : !simulation.driver<!simulation.logic<64>> -> !simulation.logic<64>

      %lr = simulation.random.legacy %ctx {test.support = "legacy_rand"} : (!simulation.context) -> i32
      %c0 = arith.constant 0 : i32
      %c9 = arith.constant 9 : i32
      %du, %ds = simulation.random.distribution %ctx, %v0, %c0, %c9 <{distribution = #simulation.random_distribution<uniform>}> {test.support = "dist_rand"} : (!simulation.context, i32, i32, i32) -> (i32, i32)
      %ur = simulation.random.next %ctx {test.support = "urandom"} : (!simulation.context) -> i64
      %c10 = arith.constant 10 : i64
      %ub = simulation.random.bounded %ctx, %c10 {test.support = "urandom_range"} : (!simulation.context, i64) -> i64
      simulation.random.seed %ctx, %c10 {test.support = "srandom"} : (!simulation.context, i64) -> ()
      %rs, %ri = simulation.random.state %ctx {test.support = "rand_state"} : (!simulation.context) -> (i64, i64)

      %pc = simulation.call @pure_fn(%ctx, %v1) {test.support = "pure_call"} : (!simulation.context, i64) -> i64
      %mc = simulation.call @str_fn(%ctx) {test.support = "managed_call"} : (!simulation.context) -> !simulation.string
      simulation.return
    }

    simulation.func private @pure_fn(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: i64 {simulation.capture_kind = 1 : i32}) -> i64 <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %one = arith.constant 1 : i64
      %next = arith.addi %x, %one : i64
      simulation.return %next : i64
    }

    simulation.func private @str_fn(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> !simulation.string <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %r = simulation.context.storage %ctx[17] : !simulation.ref<!simulation.string>
      %s = simulation.ref.load %r : !simulation.ref<!simulation.string> -> !simulation.string
      simulation.return %s : !simulation.string
    }

    simulation.func private @rand_fn(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i64 <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %c5 = arith.constant 5 : i64
      %d = simulation.random.bounded %ctx, %c5 : (!simulation.context, i64) -> i64
      simulation.return %d : i64
    }

    simulation.func private @pure_caller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: i64 {simulation.capture_kind = 1 : i32}) -> i64 <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> attributes {test.find_runtime} {
      %v = simulation.call @pure_fn(%ctx, %x) : (!simulation.context, i64) -> i64
      simulation.return %v : i64
    }

    simulation.func private @rand_caller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i64 <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> attributes {test.find_runtime} {
      %v = simulation.call @rand_fn(%ctx) : (!simulation.context) -> i64
      simulation.return %v : i64
    }

    simulation.func private @state_fn(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i64 <{entry_kind = 8 : i32, code_unit_id = 7 : i64}> {
      %s, %i = simulation.random.state %ctx : (!simulation.context) -> (i64, i64)
      simulation.return %s : i64
    }

    simulation.func private @state_caller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i64 <{entry_kind = 8 : i32, code_unit_id = 8 : i64}> attributes {test.find_runtime} {
      %v = simulation.call @state_fn(%ctx) : (!simulation.context) -> i64
      simulation.return %v : i64
    }
  }
}
