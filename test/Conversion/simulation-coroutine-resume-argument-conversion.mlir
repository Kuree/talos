// RUN: talos-opt %s -split-input-file --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// A process that holds a managed object prepares its root record again when it
// is resumed, but not when it reaches the resumed block without a wait. The
// block converts a value that it receives as an argument for both edges, so the
// conversion stays in the block and only the record's prologue moves into the
// resume shim.

// Polled collection: the prologue resets the record.
// CHECK-LABEL: llvm.func @wait.__talos_coro_ramp(
// CHECK: llvm.cond_br %{{.*}}, ^[[RESUME:bb[0-9]+]](%{{.*}}, %{{.*}} : i32, i32), ^{{.*}}
// CHECK: ^[[RESUME]](%[[VALUE:[0-9]+]]: i32, %{{.*}}: i32):
// CHECK-NOT: native.managed_root_activation_prologue
// CHECK: llvm.zext %[[VALUE]] : i32 to i64
// CHECK: llvm.getelementptr %{{.*}}[8] : (!llvm.ptr) -> !llvm.ptr, i8
// CHECK-NEXT: %[[LIVE:[0-9]+]] = llvm.load %{{.*}} {alignment = 4 : i64} : !llvm.ptr -> i32
// CHECK-NEXT: llvm.getelementptr %{{.*}}[12]
// CHECK-NEXT: %[[UNKNOWN:[0-9]+]] = llvm.load %{{.*}} {alignment = 4 : i64} : !llvm.ptr -> i32
// CHECK-NEXT: %[[EMPTY:[0-9]+]] = llvm.mlir.zero
// CHECK-NEXT: llvm.store %[[EMPTY]], %{{.*}} {{{.*}}native.managed_root_activation_prologue}
// CHECK-NEXT: llvm.br ^[[RESUME]](%[[LIVE]], %[[UNKNOWN]] : i32, i32)

module attributes {
  simulation.gc_polled,
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @resume_argument {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.wait"
    simulation.class.decl @Object id 1 <{
      is_abstract = false, is_final = true, is_interface = false
    }>

    simulation.func @wait(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %ready: i1 {simulation.capture_kind = 2 : i32},
        %value: i32 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %object = simulation.class.alloc %ctx :
          !simulation.context -> !simulation.class_handle<@Object>
      simulation.gc.safepoint %ctx : !simulation.context
      %is_object = simulation.class.is_instance %object is @Object :
          !simulation.class_handle<@Object>
      %logic = simulation.logic.from_bits %value : i32 -> !simulation.logic<32>
      cf.cond_br %ready, ^resume(%logic : !simulation.logic<32>), ^suspend
    ^suspend:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume(
          %logic : !simulation.logic<32>)
    ^resume(%live: !simulation.logic<32>):
      %format = simulation.bytes.constant "%0d"
      %stdout = arith.constant 1 : i32
      simulation.display %ctx to %stdout(%format, %live) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !simulation.logic<32>
      simulation.return
    }
  }
}

// -----

// Without polling the prologue clears the slots and registers the record.
// CHECK-LABEL: llvm.func @wait.__talos_coro_ramp(
// CHECK: llvm.cond_br %{{.*}}, ^[[RESUME:bb[0-9]+]](%{{.*}}, %{{.*}} : i32, i32), ^{{.*}}
// CHECK: ^[[RESUME]](%[[VALUE:[0-9]+]]: i32, %{{.*}}: i32):
// CHECK-NOT: @talos_rt_v1_gc_managed_root_range_push
// CHECK: llvm.zext %[[VALUE]] : i32 to i64
// CHECK: llvm.getelementptr %{{.*}}[8] : (!llvm.ptr) -> !llvm.ptr, i8
// CHECK-NEXT: %[[LIVE:[0-9]+]] = llvm.load %{{.*}} {alignment = 4 : i64} : !llvm.ptr -> i32
// CHECK-NEXT: llvm.getelementptr %{{.*}}[12]
// CHECK-NEXT: %[[UNKNOWN:[0-9]+]] = llvm.load %{{.*}} {alignment = 4 : i64} : !llvm.ptr -> i32
// CHECK: llvm.call @talos_rt_v1_gc_managed_root_range_push
// CHECK: llvm.br ^[[RESUME]](%[[LIVE]], %[[UNKNOWN]] : i32, i32)

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @resume_argument {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.wait"
    simulation.class.decl @Object id 1 <{
      is_abstract = false, is_final = true, is_interface = false
    }>

    simulation.func @wait(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %ready: i1 {simulation.capture_kind = 2 : i32},
        %value: i32 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %object = simulation.class.alloc %ctx :
          !simulation.context -> !simulation.class_handle<@Object>
      simulation.gc.safepoint %ctx : !simulation.context
      %is_object = simulation.class.is_instance %object is @Object :
          !simulation.class_handle<@Object>
      %logic = simulation.logic.from_bits %value : i32 -> !simulation.logic<32>
      cf.cond_br %ready, ^resume(%logic : !simulation.logic<32>), ^suspend
    ^suspend:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume(
          %logic : !simulation.logic<32>)
    ^resume(%live: !simulation.logic<32>):
      %format = simulation.bytes.constant "%0d"
      %stdout = arith.constant 1 : i32
      simulation.display %ctx to %stdout(%format, %live) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !simulation.logic<32>
      simulation.return
    }
  }
}
