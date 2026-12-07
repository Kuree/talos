// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// A real property is compared bit for bit with the stored value, as the
// runtime compares its bytes: the store calls the runtime only when a bit
// changes, so -0.0 over +0.0 still writes. The load reads it in place.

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
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @process
// CHECK: %[[OLD:.*]] = llvm.load %{{.*}} {alignment = 8 : i64} : !llvm.ptr -> f64
// CHECK-NEXT: %[[NEW_BITS:.*]] = llvm.bitcast %[[NEW:.*]] : f64 to i64
// CHECK-NEXT: %[[OLD_BITS:.*]] = llvm.bitcast %[[OLD]] : f64 to i64
// CHECK-NEXT: %[[SAME:.*]] = llvm.icmp "eq" %[[OLD_BITS]], %[[NEW_BITS]] : i64
// CHECK-NEXT: llvm.cond_br %[[SAME]], ^[[RESUME:bb[0-9]+]], ^[[WRITE:bb[0-9]+]]
// CHECK-NEXT: ^[[WRITE]]:
// CHECK: llvm.call @talos_rt_v1_object_write
// CHECK: ^[[RESUME]]:
// CHECK-NOT: llvm.call @talos_rt_v1_object_read
// CHECK: %[[LOADED:.*]] = llvm.load %{{.*}} {alignment = 8 : i64} : !llvm.ptr -> f64
// CHECK: %[[OLD_AGAIN:.*]] = llvm.load %{{.*}} {alignment = 8 : i64} : !llvm.ptr -> f64
// CHECK-NEXT: %[[LOADED_BITS:.*]] = llvm.bitcast %[[LOADED]] : f64 to i64
// CHECK-NEXT: %[[OLD_AGAIN_BITS:.*]] = llvm.bitcast %[[OLD_AGAIN]] : f64 to i64
// CHECK-NEXT: llvm.icmp "eq" %[[OLD_AGAIN_BITS]], %[[LOADED_BITS]] : i64
// CHECK: llvm.call @talos_rt_v1_object_write
