// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --implicit-check-not='llvm.call @talos_rt_v1_native_state_store'

// A packed structure is one vector (IEEE 1800-2023 7.2.1), so the 128-bit
// field `data` starts at bit 71 of its root, inside a byte. The activation
// assembles the value in a private slot, which holds it as bytes, and assigns
// it continuously. That copy is stored without the runtime call, which the
// generated eval scheduler does not admit in its hot path: split at the
// field's byte boundaries, a 1-bit head merges into bit 7 of byte 25, the next
// 64 bits fill bytes 26 to 33 whole, and the last 63 bits merge into bytes 34
// to 41. All pieces are read before any is stored. The head and the tail
// bytes reach this body as arguments, the eval body's loaded ranges.
// CHECK-LABEL: llvm.func internal @copy.__talos_eval_body_0.__talos_eval_values(
// CHECK: %[[HEAD:.*]] = llvm.load %[[SLOT:[0-9]+]] {alignment = 1 : i64} : !llvm.ptr -> i8
// CHECK-NEXT: %[[HEAD_BIT:.*]] = llvm.trunc %[[HEAD]] : i8 to i1
// CHECK-NEXT: %[[FIRST:.*]] = llvm.load %[[SLOT]] {alignment = 1 : i64} : !llvm.ptr -> i72
// CHECK-NEXT: %[[ONE:.*]] = llvm.mlir.constant(1 : i72) : i72
// CHECK-NEXT: %[[FIRST_SHIFTED:.*]] = llvm.lshr %[[FIRST]], %[[ONE]] : i72
// CHECK-NEXT: %[[MIDDLE:.*]] = llvm.trunc %[[FIRST_SHIFTED]] : i72 to i64
// CHECK-NEXT: %[[SECOND_ADDRESS:.*]] = llvm.getelementptr %[[SLOT]][8]
// CHECK-NEXT: %[[SECOND:.*]] = llvm.load %[[SECOND_ADDRESS]] {alignment = 1 : i64} : !llvm.ptr -> i64
// CHECK-NEXT: %[[SHIFT:.*]] = llvm.mlir.constant(1 : i64) : i64
// CHECK-NEXT: %[[SECOND_SHIFTED:.*]] = llvm.lshr %[[SECOND]], %[[SHIFT]] : i64
// CHECK-NEXT: %[[TAIL:.*]] = llvm.trunc %[[SECOND_SHIFTED]] : i64 to i63
// CHECK: %[[KEEP_LOW:.*]] = llvm.mlir.constant(127 : i8) : i8
// CHECK-NEXT: llvm.and %{{.*}}, %[[KEEP_LOW]] : i8
// CHECK-NEXT: llvm.zext %[[HEAD_BIT]] : i1 to i8
// CHECK-NEXT: llvm.mlir.constant(7 : i8) : i8
// CHECK: %[[PLANE:.*]] = llvm.mlir.addressof @__talos_state_value
// CHECK-NEXT: %[[BYTES:.*]] = llvm.getelementptr %[[PLANE]][26]
// CHECK-NEXT: llvm.store %[[MIDDLE]], %[[BYTES]] {alignment = 1 : i64} : i64, !llvm.ptr
// CHECK: %[[KEEP_HIGH:.*]] = llvm.mlir.constant(-9223372036854775808 : i64) : i64
// CHECK-NEXT: llvm.and %{{.*}}, %[[KEEP_HIGH]] : i64
// CHECK-NEXT: llvm.zext %[[TAIL]] : i63 to i64
// CHECK: llvm.return

!words = !simulation.packed_array<3 : 0 x !simulation.packed_array<31 : 0 x i1>>
!req = !simulation.packed_struct<[
  #simulation.field<name = "hi", type = !simulation.logic<57>, ordinal = 0, packedOffset = 199>,
  #simulation.field<name = "data", type = !words, ordinal = 1, packedOffset = 71>,
  #simulation.field<name = "lo", type = !simulation.logic<71>, ordinal = 2, packedOffset = 0>
]>
module attributes {
  native.closed_executable,
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @unaligned {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !words design
    simulation.storage.decl 2 in 0 : !req design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "copy"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      %levels = arith.constant 0 : i64
      %scope = simulation.bytes.constant ""
      simulation.dump.vars %ctx, %levels, %scope :
          (!simulation.context, i64, !simulation.bytes) -> ()
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<1>>
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      %w = simulation.spawn @copy(%ctx, %clk) : !simulation.context, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      simulation.return
    }
    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        attributes {entry_kind = 3 : i32, code_unit_id = 2 : i64} {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %next = simulation.logic.unary bit_not %old : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %next to %clk : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      cf.br ^wait
    }
    simulation.func @copy(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        attributes {entry_kind = 3 : i32, code_unit_id = 3 : i64} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clk to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      %source = simulation.context.storage %ctx[1] : !simulation.ref<!words>
      %destination = simulation.context.storage %ctx[2] : !simulation.ref<!req>
      %field = simulation.ref.subelement %destination[[1]] : !simulation.ref<!req> -> !simulation.ref<!words>
      %zero = arith.constant 0 : i128
      %initial = simulation.packed.unflatten %zero : (i128) -> !words
      %slot = simulation.ref.alloc %initial : !words -> !simulation.ref<!words>
      %first = simulation.ref.subelement %source[[0]] : !simulation.ref<!words> -> !simulation.ref<!simulation.packed_array<31 : 0 x i1>>
      %word = simulation.ref.load %first : !simulation.ref<!simulation.packed_array<31 : 0 x i1>> -> !simulation.packed_array<31 : 0 x i1>
      %bits = simulation.packed.flatten %word : (!simulation.packed_array<31 : 0 x i1>) -> i32
      %low = arith.trunci %bits : i32 to i24
      %piece = simulation.packed.unflatten %low : (i24) -> !simulation.packed_array<31 : 8 x i1>
      %lane = simulation.ref.subelement %slot[[3]] : !simulation.ref<!words> -> !simulation.ref<!simulation.packed_array<31 : 0 x i1>>
      %upper = simulation.ref.extract %lane from 8 : !simulation.ref<!simulation.packed_array<31 : 0 x i1>> -> !simulation.ref<!simulation.packed_array<31 : 8 x i1>>
      simulation.ref.store %piece to %upper : !simulation.packed_array<31 : 8 x i1>, !simulation.ref<!simulation.packed_array<31 : 8 x i1>>
      %value = simulation.ref.load %slot : !simulation.ref<!words> -> !words
      simulation.ref.store %value to %field {simulation.continuous_store} : !words, !simulation.ref<!words>
      cf.br ^wait
    }
  }
}

// -----

// A four-state field takes the same pieces in both planes. Another process
// reads 8 bits of the field, so a two-state proof covers the bytes of the
// middle piece and of the tail. Each unknown-plane piece store publishes its
// exact X/Z change to that proof (6.3.1), as a scalar store does.
// CHECK-LABEL: llvm.func @copy_logic.__talos_eval_body_0(
// CHECK: %[[UNKNOWN:.*]] = llvm.mlir.addressof @__talos_state_unknown
// CHECK: %[[MIDDLE:.*]] = llvm.getelementptr %[[UNKNOWN]][26]
// CHECK-NEXT: %[[OLD:.*]] = llvm.load %[[MIDDLE]] {alignment = 1 : i64} : !llvm.ptr -> i64
// CHECK: %[[CHANGED:.*]] = llvm.xor %[[OLD]], %[[NEW:.*]] : i64
// CHECK-NEXT: llvm.store %[[NEW]], %[[MIDDLE]] {alignment = 1 : i64} : i64, !llvm.ptr
// CHECK: llvm.mlir.addressof @__talos_eval_promotion_window_208_v1
// CHECK: llvm.call preserve_mostcc @__talos_eval_promotion_publish_window_v1(%{{.*}}, %{{.*}}, %[[CHANGED]], %[[NEW]])
// CHECK: %[[TAIL:.*]] = llvm.getelementptr %{{.*}}[34]
// CHECK-NEXT: %[[TAIL_OLD:.*]] = llvm.load %[[TAIL]] {alignment = 1 : i64} : !llvm.ptr -> i64
// CHECK: %[[TAIL_CHANGED:.*]] = llvm.xor %[[TAIL_OLD]], %[[TAIL_NEW:.*]] : i64
// CHECK-NEXT: llvm.store %[[TAIL_NEW]], %[[TAIL]] {alignment = 1 : i64} : i64, !llvm.ptr
// CHECK: llvm.mlir.addressof @__talos_eval_promotion_window_272_v1
// CHECK: llvm.call preserve_mostcc @__talos_eval_promotion_publish_window_v1(%{{.*}}, %{{.*}}, %[[TAIL_CHANGED]], %[[TAIL_NEW]])

!bits = !simulation.logic<128>
!req = !simulation.packed_struct<[
  #simulation.field<name = "hi", type = !simulation.logic<57>, ordinal = 0, packedOffset = 199>,
  #simulation.field<name = "data", type = !bits, ordinal = 1, packedOffset = 71>,
  #simulation.field<name = "lo", type = !simulation.logic<71>, ordinal = 2, packedOffset = 0>
]>
module attributes {
  native.closed_executable,
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @unaligned {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !bits design
    simulation.storage.decl 2 in 0 : !req design
    simulation.storage.decl 3 in 0 : !simulation.logic<8> design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "copy_logic"
    simulation.code_unit.decl 4 in 0 always hierarchy "use"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      %levels = arith.constant 0 : i64
      %scope = simulation.bytes.constant ""
      simulation.dump.vars %ctx, %levels, %scope :
          (!simulation.context, i64, !simulation.bytes) -> ()
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<1>>
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      %w = simulation.spawn @copy_logic(%ctx, %clk) : !simulation.context, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      %u = simulation.spawn @use(%ctx, %clk) : !simulation.context, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      simulation.return
    }
    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        attributes {entry_kind = 3 : i32, code_unit_id = 2 : i64} {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %next = simulation.logic.unary bit_not %old : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %next to %clk : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      cf.br ^wait
    }
    simulation.func @copy_logic(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        attributes {entry_kind = 3 : i32, code_unit_id = 3 : i64} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clk to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      %source = simulation.context.storage %ctx[1] : !simulation.ref<!bits>
      %destination = simulation.context.storage %ctx[2] : !simulation.ref<!req>
      %field = simulation.ref.subelement %destination[[1]] : !simulation.ref<!req> -> !simulation.ref<!bits>
      %initial = simulation.ref.load %source : !simulation.ref<!bits> -> !bits
      %slot = simulation.ref.alloc %initial : !bits -> !simulation.ref<!bits>
      %lowBits = simulation.ref.extract %source from 0 : !simulation.ref<!bits> -> !simulation.ref<!simulation.logic<24>>
      %piece = simulation.ref.load %lowBits : !simulation.ref<!simulation.logic<24>> -> !simulation.logic<24>
      %upper = simulation.ref.extract %slot from 8 : !simulation.ref<!bits> -> !simulation.ref<!simulation.logic<24>>
      simulation.ref.store %piece to %upper : !simulation.logic<24>, !simulation.ref<!simulation.logic<24>>
      %value = simulation.ref.load %slot : !simulation.ref<!bits> -> !bits
      simulation.ref.store %value to %field {simulation.continuous_store} : !bits, !simulation.ref<!bits>
      cf.br ^wait
    }
    simulation.func @use(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        attributes {entry_kind = 3 : i32, code_unit_id = 4 : i64} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clk to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      %destination = simulation.context.storage %ctx[2] : !simulation.ref<!req>
      %field = simulation.ref.subelement %destination[[1]] : !simulation.ref<!req> -> !simulation.ref<!bits>
      %part = simulation.ref.extract %field from 60 : !simulation.ref<!bits> -> !simulation.ref<!simulation.logic<8>>
      %v = simulation.ref.load %part : !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
      %out = simulation.context.storage %ctx[3] : !simulation.ref<!simulation.logic<8>>
      simulation.ref.store %v to %out : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      cf.br ^wait
    }
  }
}
