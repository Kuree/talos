// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 8.4: a property access and a virtual call through a null
// handle fail with TALOS_RT_NULL_HANDLE (24), so that a caller can tell them
// from every other failure.

// CHECK-LABEL: llvm.func @load(
// CHECK: %[[THIS:.*]] = llvm.inttoptr %arg1
// CHECK: %[[IS_NULL:.*]] = llvm.icmp "eq" %[[THIS]], %{{.*}} : !llvm.ptr
// CHECK: %[[NULL_STATUS:.*]] = llvm.mlir.constant(24 : i32)
// CHECK: %[[OK:.*]] = llvm.mlir.constant(0 : i32)
// CHECK: %[[STATUS:.*]] = llvm.select %[[IS_NULL]], %[[NULL_STATUS]], %[[OK]]
// CHECK: llvm.insertvalue %[[STATUS]], %{{.*}}[1]

// CHECK-LABEL: llvm.func @dispatch(
// CHECK: %[[NOT_NULL:.*]] = llvm.icmp "ne" %{{.*}}, %{{.*}} : !llvm.ptr
// CHECK-NEXT: llvm.cond_br %[[NOT_NULL]], ^{{.*}}, ^[[NULL:bb[0-9]+]]
// CHECK: ^[[NULL]]:
// CHECK-NEXT: %[[DISPATCH_STATUS:.*]] = llvm.mlir.constant(24 : i32)
// CHECK: llvm.insertvalue %[[DISPATCH_STATUS]], %{{.*}}[1]

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @null_handle {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "__talos_root"
    simulation.code_unit.decl 2 in 0 function hierarchy "C.get"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.dispatch"
    simulation.class.decl @C id 1 <{
      is_abstract = false, is_final = false, is_interface = false
    }>
    simulation.class.field @C_value of @C at 0 : i64 <{
      is_static = false, is_weak = false
    }>
    simulation.class.method @C_get of @C slot 0 signature_id 17 implemented_by @load :
      (!simulation.context, !simulation.class_handle<@C>) -> i64 <{
        is_final = false, is_pure = false, is_static = false,
        is_task = false, is_virtual = true
      }>

    simulation.func @load(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@C> {simulation.capture_kind = 1 : i32}) -> i64
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %field = simulation.class.field_ref %this[@C_value] :
        !simulation.class_handle<@C> -> !simulation.managed_ref<i64, @C>
      %value = simulation.managed.load %field :
        !simulation.managed_ref<i64, @C> -> i64
      simulation.return %value : i64
    }

    simulation.func @dispatch(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@C> {simulation.capture_kind = 1 : i32}) -> i64
        <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      %value = simulation.class.virtual_call %this[@C_get] slot 0 signature_id 17() :
        (!simulation.class_handle<@C>) -> i64
      simulation.return %value : i64
    }

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      simulation.return
    }
  }
}
