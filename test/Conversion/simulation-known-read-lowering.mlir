// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// A read whose location the executing path proved known loads only the value
// plane; the same read without the proof also loads the unknown plane. The
// steady pattern of a root is a guess: a tested read of such a root is known in
// all bits, and only a steady read loads the bits of the pattern as X.

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @known_read_lowering {
    simulation.code_unit.decl 80 in 0 function hierarchy "top.known"
    simulation.code_unit.decl 81 in 0 function hierarchy "top.canonical"
    simulation.code_unit.decl 82 in 0 initial hierarchy "top.root"
    simulation.code_unit.decl 83 in 0 function hierarchy "top.tested"
    simulation.code_unit.decl 84 in 0 function hierarchy "top.steady"
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : !simulation.logic<16> design
        hierarchy "top.source"
    simulation.storage.decl 1 in 0 : !simulation.logic<16> design
        hierarchy "top.guessed" {simulation.steady_unknown = array<i64: 8, 8>}
    simulation.storage.decl 2 in 0 : !simulation.logic<16> design
        hierarchy "top.copy"

    simulation.func @known(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        -> i16 <{code_unit_id = 80 : i64, entry_kind = 8 : i32}> {
      %source = simulation.context.storage %ctx[0] :
          !simulation.ref<!simulation.logic<16>>
      %value = simulation.ref.load %source {schedule.native.known_read} :
          !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      %bits = simulation.logic.to_bits %value : !simulation.logic<16> -> i16
      simulation.return %bits : i16
    }

    simulation.func @canonical(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        -> i16 <{code_unit_id = 81 : i64, entry_kind = 8 : i32}> {
      %source = simulation.context.storage %ctx[0] :
          !simulation.ref<!simulation.logic<16>>
      %value = simulation.ref.load %source :
          !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      %bits = simulation.logic.to_bits %value : !simulation.logic<16> -> i16
      simulation.return %bits : i16
    }

    simulation.func @tested(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 83 : i64, entry_kind = 8 : i32}> {
      %guessed = simulation.context.storage %ctx[1] :
          !simulation.ref<!simulation.logic<16>>
      %copy = simulation.context.storage %ctx[2] :
          !simulation.ref<!simulation.logic<16>>
      %value = simulation.ref.load %guessed {schedule.native.known_read} :
          !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      simulation.ref.store %value to %copy :
          !simulation.logic<16>, !simulation.ref<!simulation.logic<16>>
      simulation.return
    }

    simulation.func @steady(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 84 : i64, entry_kind = 8 : i32}> {
      %guessed = simulation.context.storage %ctx[1] :
          !simulation.ref<!simulation.logic<16>>
      %copy = simulation.context.storage %ctx[2] :
          !simulation.ref<!simulation.logic<16>>
      %value = simulation.ref.load %guessed {schedule.native.known_read, schedule.native.steady_read} :
          !simulation.ref<!simulation.logic<16>> -> !simulation.logic<16>
      simulation.ref.store %value to %copy :
          !simulation.logic<16>, !simulation.ref<!simulation.logic<16>>
      simulation.return
    }

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 82 : i64, entry_kind = 1 : i32}> {
      %a = simulation.call @known(%ctx) : (!simulation.context) -> i16
      %b = simulation.call @canonical(%ctx) : (!simulation.context) -> i16
      simulation.call @tested(%ctx) : (!simulation.context) -> ()
      simulation.call @steady(%ctx) : (!simulation.context) -> ()
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @known(
// CHECK-NOT: __talos_state_unknown
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @canonical(
// CHECK: __talos_state_unknown
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @tested(
// CHECK: %[[BITS:.*]] = llvm.mlir.constant(0 : i16) : i16
// CHECK: %[[PLANE:.*]] = llvm.mlir.addressof @__talos_state_unknown :
// CHECK: llvm.store %[[BITS]], %[[BUFFER:[0-9]+]] {{.*}} : i16, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_native_state_store_plane(%{{.*}}, %[[PLANE]], %{{.*}}, %{{.*}}, %{{.*}}, %{{.*}}, %[[BUFFER]],
// CHECK-LABEL: llvm.func @steady(
// CHECK: %[[BITS:.*]] = llvm.mlir.constant(-256 : i16) : i16
// CHECK: %[[PLANE:.*]] = llvm.mlir.addressof @__talos_state_unknown :
// CHECK: llvm.store %[[BITS]], %[[BUFFER:[0-9]+]] {{.*}} : i16, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_native_state_store_plane(%{{.*}}, %[[PLANE]], %{{.*}}, %{{.*}}, %{{.*}}, %{{.*}}, %[[BUFFER]],
