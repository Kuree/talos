// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// A real property holds no managed word. While the object's write-hooks word
// is zero, the store goes in place. Once a watch or an override has set it,
// the runtime checks for repeated NaNs. The load reads in place. A handle
// property is written by the runtime, which validates the handle, unless the
// store leaves its bits as they are (IEEE 1800-2023 9.4.2: no value change).

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @real_field {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.process"

    simulation.class.decl @Holder id 1 <{
      is_abstract = false, is_final = false, is_interface = false
    }>
    simulation.class.field @Holder_value of @Holder at 0 : f64 <{
      is_static = false, is_weak = false
    }>
    simulation.class.field @Holder_next of @Holder at 1 :
        !simulation.class_handle<@Holder> <{
      is_static = false, is_weak = false
    }>

    simulation.func @process(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %object = simulation.class.alloc %ctx :
          !simulation.context -> !simulation.class_handle<@Holder>
      %field = simulation.class.field_ref %object[@Holder_value] :
          !simulation.class_handle<@Holder> ->
          !simulation.managed_ref<f64, @Holder>
      %negative_zero = arith.constant -0.0 : f64
      simulation.managed.store %negative_zero to %field :
          f64, !simulation.managed_ref<f64, @Holder>
      %loaded = simulation.managed.load %field :
          !simulation.managed_ref<f64, @Holder> -> f64
      simulation.managed.store %loaded to %field :
          f64, !simulation.managed_ref<f64, @Holder>
      %next = simulation.class.field_ref %object[@Holder_next] :
          !simulation.class_handle<@Holder> ->
          !simulation.managed_ref<!simulation.class_handle<@Holder>, @Holder>
      simulation.managed.store %object to %next :
          !simulation.class_handle<@Holder>,
          !simulation.managed_ref<!simulation.class_handle<@Holder>, @Holder>
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @process
// A null handle leaves before the write-hooks word is read.
// CHECK: llvm.icmp "eq" %[[OBJECT:[0-9]+]], %{{[0-9]+}} : !llvm.ptr
// CHECK: llvm.cond_br %{{[0-9]+}}, ^[[NONNULL:bb[0-9]+]], ^{{bb[0-9]+}}
// CHECK-NEXT: ^[[NONNULL]]:
// CHECK-NEXT: %[[FIELD:[0-9]+]] = llvm.getelementptr %[[OBJECT]][%{{[0-9]+}}] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// CHECK-NEXT: %[[HOOKS_ADDRESS:[0-9]+]] = llvm.getelementptr %[[OBJECT]][-4] : (!llvm.ptr) -> !llvm.ptr, i8
// CHECK-NEXT: %[[HOOKS:[0-9]+]] = llvm.load %[[HOOKS_ADDRESS]] {alignment = 4 : i64} : !llvm.ptr -> i32
// CHECK-NEXT: %[[ZERO:[0-9]+]] = llvm.mlir.constant(0 : i32) : i32
// CHECK-NEXT: %[[HOOKED:[0-9]+]] = llvm.icmp "ne" %[[HOOKS]], %[[ZERO]] : i32
// CHECK-NEXT: llvm.cond_br %[[HOOKED]], ^[[WRITE:bb[0-9]+]], ^[[DIRECT:bb[0-9]+]]
// CHECK-NEXT: ^[[DIRECT]]:
// CHECK-NEXT: llvm.store %[[NEGATIVE_ZERO:[0-9]+]], %[[FIELD]] {alignment = 8 : i64} : f64, !llvm.ptr
// CHECK-NEXT: llvm.br ^[[RESUME:bb[0-9]+]]
// CHECK-NEXT: ^[[WRITE]]:
// CHECK: llvm.store %[[NEGATIVE_ZERO]], %[[BUFFER:[0-9]+]] {alignment = 8 : i64} : f64, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_object_write_real(%[[OBJECT]], %{{[0-9]+}}, %[[BUFFER]], %{{[0-9]+}}, %{{[0-9]+}}, %{{[0-9]+}}, %{{[0-9]+}})
// CHECK: ^[[RESUME]]:
// CHECK-NOT: llvm.call @talos_rt_v1_object_read
// CHECK: %[[LOADED:[0-9]+]] = llvm.load %{{[0-9]+}} {alignment = 8 : i64} : !llvm.ptr -> f64
// CHECK-NOT: llvm.load {{.*}} -> f64
// CHECK: llvm.icmp "ne" %{{[0-9]+}}, %{{[0-9]+}} : i32
// CHECK-NEXT: llvm.cond_br
// CHECK-NEXT: ^{{bb[0-9]+}}:
// CHECK-NEXT: llvm.store %[[LOADED]], %{{[0-9]+}} {alignment = 8 : i64} : f64, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_object_write_real(
// CHECK-NOT: llvm.getelementptr {{.*}}[-4]
// CHECK: %[[NEXT:[0-9]+]] = llvm.getelementptr %{{[0-9]+}}[%{{[0-9]+}}] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// CHECK-NEXT: %[[OLD_HANDLE:[0-9]+]] = llvm.load %[[NEXT]] {alignment = 8 : i64} : !llvm.ptr -> i64
// CHECK-NEXT: %[[SAME_HANDLE:[0-9]+]] = llvm.icmp "eq" %[[OLD_HANDLE]], %[[HANDLE:[0-9]+]] : i64
// CHECK-NEXT: llvm.cond_br %[[SAME_HANDLE]], ^[[DONE:bb[0-9]+]], ^[[WRITE_HANDLE:bb[0-9]+]]
// CHECK-NEXT: ^[[WRITE_HANDLE]]:
// CHECK: llvm.store %[[HANDLE]], %[[HANDLE_BUFFER:[0-9]+]] {alignment = 8 : i64} : i64, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_object_write(%{{[0-9]+}}, %{{[0-9]+}}, %[[HANDLE_BUFFER]], %{{[0-9]+}})
// CHECK: ^[[DONE]]:
// CHECK-NEXT: llvm.mlir.constant(0 : i32)
// CHECK-NEXT: llvm.return
