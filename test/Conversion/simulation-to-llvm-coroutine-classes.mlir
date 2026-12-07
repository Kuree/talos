// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s --talos-sim-plan-native-partitions \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines \
// RUN:   | FileCheck %s --check-prefix=PARTITION

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @classes {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "__talos_root"
    simulation.code_unit.decl 2 in 0 function hierarchy "Base.get"
    simulation.code_unit.decl 3 in 0 function hierarchy "Base.tag"

    simulation.class.decl @I id 1 <{
      is_abstract = true, is_final = false, is_interface = true
    }>
    simulation.class.decl @J id 4 implements [@I] <{
      is_abstract = true, is_final = false, is_interface = true
    }>
    // Deliberately precede the base declaration. Native descriptor emission
    // must still share the base's managed trace layout.
    simulation.class.decl @Derived id 3 extends @Base implements [@J] <{
      is_abstract = false, is_final = true, is_interface = false
    }>
    simulation.class.decl @Base id 2 <{
      is_abstract = false, is_final = false, is_interface = false
    }>
    simulation.class.field @Base_value of @Base at 0 : i64 <{
      is_static = false, is_weak = false
    }>
    simulation.class.field @Base_next of @Base at 1 :
        !simulation.class_handle<@Base> <{
      is_static = false, is_weak = false
    }>
    simulation.class.field @Base_bits of @Base at 2 :
        !simulation.packed_array<32767 : 0 x i1> <{
      is_static = false, is_weak = false
    }>
    simulation.class.method @I_get of @I slot 4294967295 signature_id 17
        interface_ordinal 0 :
      (!simulation.context, !simulation.class_handle<@I>) -> i64 <{
        is_final = false, is_pure = true, is_static = false,
        is_task = false, is_virtual = true
      }>
    simulation.class.method @J_tag of @J slot 4294967295 signature_id 18
        interface_ordinal 0 :
      (!simulation.context, !simulation.class_handle<@J>) -> i64 <{
        is_final = false, is_pure = true, is_static = false,
        is_task = false, is_virtual = true
      }>
    simulation.class.method @Base_get of @Base slot 0 signature_id 17 implemented_by @base_get :
      (!simulation.context, !simulation.class_handle<@Base>) -> i64 <{
        is_final = false, is_pure = false, is_static = false,
        is_task = false, is_virtual = true
      }>
    simulation.class.method @Base_tag of @Base slot 1 signature_id 18
        implemented_by @base_tag :
      (!simulation.context, !simulation.class_handle<@Base>) -> i64 <{
        is_final = false, is_pure = false, is_static = false,
        is_task = false, is_virtual = true
      }>

    simulation.func @base_get(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@Base>
          {simulation.capture_kind = 1 : i32}) -> i64
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %field = simulation.class.field_ref %this[@Base_value] :
        !simulation.class_handle<@Base> ->
        !simulation.managed_ref<i64, @Base>
      %value = simulation.managed.load %field :
        !simulation.managed_ref<i64, @Base> -> i64
      simulation.return %value : i64
    }

    simulation.func @base_tag(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@Base>
          {simulation.capture_kind = 1 : i32}) -> i64
        <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      %zero = arith.constant 0 : i64
      simulation.return %zero : i64
    }

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %null = simulation.class.null :
        !simulation.class_handle<@Derived>
      %object = simulation.class.alloc %ctx :
        !simulation.context -> !simulation.class_handle<@Derived>
      %copy = simulation.class.copy %ctx, %object :
        !simulation.context, !simulation.class_handle<@Derived> ->
        !simulation.class_handle<@Derived>
      %is_base = simulation.class.is_instance %object is @Base :
        !simulation.class_handle<@Derived>
      %base = simulation.class.cast %object :
        !simulation.class_handle<@Derived> to
        !simulation.class_handle<@Base>
      // The runtime copy preserves the dynamic Derived type even though this
      // source and result are statically Base handles.
      %polymorphic_copy = simulation.class.copy %ctx, %base :
        !simulation.context, !simulation.class_handle<@Base> ->
        !simulation.class_handle<@Base>
      %field = simulation.class.field_ref %base[@Base_value] :
        !simulation.class_handle<@Base> ->
        !simulation.managed_ref<i64, @Base>
      %one = arith.constant 1 : i64
      simulation.managed.store %one to %field :
        i64, !simulation.managed_ref<i64, @Base>
      %bits_field = simulation.class.field_ref %base[@Base_bits] :
        !simulation.class_handle<@Base> ->
        !simulation.managed_ref<
          !simulation.packed_array<32767 : 0 x i1>, @Base>
      %bits = simulation.managed.load %bits_field :
        !simulation.managed_ref<
          !simulation.packed_array<32767 : 0 x i1>, @Base> ->
        !simulation.packed_array<32767 : 0 x i1>
      %flat = simulation.packed.flatten %bits :
        (!simulation.packed_array<32767 : 0 x i1>) -> i32768
      %byte = arith.constant 42 : i8
      %low = arith.constant 17 : i66
      %inserted = simulation.bits.dyn_insert %byte into %flat at %low :
        (i32768, i8, i66) -> i32768
      %updated = simulation.packed.unflatten %inserted :
        (i32768) -> !simulation.packed_array<32767 : 0 x i1>
      simulation.managed.store %updated to %bits_field :
        !simulation.packed_array<32767 : 0 x i1>,
        !simulation.managed_ref<
          !simulation.packed_array<32767 : 0 x i1>, @Base>
      // Four-state indices retain the generic read/modify/write lowering so
      // an unknown index preserves the original field.
      %bits_again = simulation.managed.load %bits_field :
        !simulation.managed_ref<
          !simulation.packed_array<32767 : 0 x i1>, @Base> ->
        !simulation.packed_array<32767 : 0 x i1>
      %flat_again = simulation.packed.flatten %bits_again :
        (!simulation.packed_array<32767 : 0 x i1>) -> i32768
      %unknown_low = simulation.logic.constant 0 : i66, 1 : i66 :
        !simulation.logic<66>
      %unknown_inserted = simulation.bits.dyn_insert %byte into
        %flat_again at %unknown_low :
        (i32768, i8, !simulation.logic<66>) -> i32768
      %unknown_updated = simulation.packed.unflatten %unknown_inserted :
        (i32768) -> !simulation.packed_array<32767 : 0 x i1>
      simulation.managed.store %unknown_updated to %bits_field :
        !simulation.packed_array<32767 : 0 x i1>,
        !simulation.managed_ref<
          !simulation.packed_array<32767 : 0 x i1>, @Base>
      // An intervening heap effect prevents moving the read to an atomic RMW
      // at the final store.
      %bits_before_effect = simulation.managed.load %bits_field :
        !simulation.managed_ref<
          !simulation.packed_array<32767 : 0 x i1>, @Base> ->
        !simulation.packed_array<32767 : 0 x i1>
      %flat_before_effect = simulation.packed.flatten %bits_before_effect :
        (!simulation.packed_array<32767 : 0 x i1>) -> i32768
      simulation.managed.store %one to %field :
        i64, !simulation.managed_ref<i64, @Base>
      %inserted_after_effect = simulation.bits.dyn_insert %byte into
        %flat_before_effect at %low : (i32768, i8, i66) -> i32768
      %updated_after_effect = simulation.packed.unflatten
        %inserted_after_effect :
        (i32768) -> !simulation.packed_array<32767 : 0 x i1>
      simulation.managed.store %updated_after_effect to %bits_field :
        !simulation.packed_array<32767 : 0 x i1>,
        !simulation.managed_ref<
          !simulation.packed_array<32767 : 0 x i1>, @Base>
      // A pure but non-speculatable operation also preserves the original
      // read position and therefore blocks fusion.
      %bits_before_div = simulation.managed.load %bits_field :
        !simulation.managed_ref<
          !simulation.packed_array<32767 : 0 x i1>, @Base> ->
        !simulation.packed_array<32767 : 0 x i1>
      %flat_before_div = simulation.packed.flatten %bits_before_div :
        (!simulation.packed_array<32767 : 0 x i1>) -> i32768
      %zero_byte = arith.constant 0 : i8
      %unsafe_div = arith.divui %byte, %zero_byte : i8
      %inserted_after_div = simulation.bits.dyn_insert %unsafe_div into
        %flat_before_div at %low : (i32768, i8, i66) -> i32768
      %updated_after_div = simulation.packed.unflatten %inserted_after_div :
        (i32768) -> !simulation.packed_array<32767 : 0 x i1>
      simulation.managed.store %updated_after_div to %bits_field :
        !simulation.packed_array<32767 : 0 x i1>,
        !simulation.managed_ref<
          !simulation.packed_array<32767 : 0 x i1>, @Base>
      %delay = simulation.time.constant 2
      simulation.managed.nba.enqueue %one to %field after %delay :
        (i64, !simulation.managed_ref<i64, @Base>, !simulation.time) -> ()
      %direct = simulation.class.direct_call @base_get %base() :
        (!simulation.class_handle<@Base>) -> i64
      %virtual = simulation.class.virtual_call
        %base[@Base_get] slot 0 signature_id 17() :
        (!simulation.class_handle<@Base>) -> i64
      %interface = simulation.class.cast %object :
        !simulation.class_handle<@Derived> to
        !simulation.class_handle<@I>
      %interface_virtual = simulation.class.virtual_call
        %interface[@I_get] slot 4294967295 signature_id 17() :
        (!simulation.class_handle<@I>) -> i64
      simulation.gc.safepoint %ctx : !simulation.context
      simulation.return
    }
  }
}

// A failing implementation returns its status through the typed entry.
// CHECK-LABEL: llvm.func internal @Base_get.__talos_typed_entry(
// CHECK: %[[CALL:.*]] = llvm.call @base_get
// CHECK: %[[STATUS:.*]] = llvm.extractvalue %[[CALL]][1]
// CHECK: llvm.insertvalue %[[STATUS]], {{.*}}[1]
// CHECK: llvm.return
// CHECK: llvm.func @talos_rt_v1_object_bits_insert(!llvm.ptr, i64, i64, i64, i32, i64, i32) -> i32
// CHECK-LABEL: llvm.mlir.global internal constant @Derived.__talos_class_descriptor
// CHECK-LABEL: llvm.mlir.global internal constant @Derived.__talos_interfaces
// CHECK: llvm.mlir.constant(4 : i64)
// CHECK: llvm.mlir.addressof @J.__talos_interface_signatures
// CHECK: llvm.mlir.addressof @J.__talos_interface_bases
// CHECK-LABEL: llvm.mlir.global internal constant @Derived.__talos_trace_entries
// CHECK: llvm.mlir.constant(3 : i32)
// CHECK: llvm.mlir.addressof @Base.__talos_trace_layout
// CHECK-LABEL: llvm.mlir.global internal constant @Base.__talos_class_descriptor
// CHECK-LABEL: llvm.mlir.global internal constant @J.__talos_interface_bases
// CHECK: llvm.mlir.addressof @I.__talos_interface
// CHECK-LABEL: llvm.func internal @Base_get.__talos_native_thunk
// PARTITION: module attributes {
// PARTITION-SAME: native.physical_partition_manifest = [
// PARTITION-SAME: id = "unit:2"
// PARTITION-SAME: members = [@Base_get.__talos_native_thunk, @Base_get.__talos_typed_entry, @base_get]
// PARTITION-SAME: id = "unit:3"
// PARTITION-SAME: members = [@Base_tag.__talos_native_thunk, @base_tag]
// PARTITION: llvm.func internal @Base_get.__talos_native_thunk
// PARTITION-SAME: native.partition = "unit:2"
// PARTITION: llvm.func internal @Base_tag.__talos_native_thunk
// PARTITION-SAME: native.partition = "unit:3"
// CHECK-LABEL: llvm.func @root(
// CHECK: llvm.call @talos_rt_v1_object_allocate
// CHECK: llvm.call @talos_rt_v1_object_shallow_copy
// CHECK: llvm.call @talos_rt_v1_object_is_instance
// CHECK: llvm.call @talos_rt_v1_object_cast
// CHECK: llvm.call @talos_rt_v1_object_shallow_copy
// CHECK: llvm.call @talos_rt_v1_object_write
// CHECK-NOT: llvm.shl {{.*}} : i327
// CHECK: %[[BIT_OFFSET:.*]] = llvm.mlir.constant(24 : i64) : i64
// CHECK: %[[LOW:.*]] = llvm.mlir.constant(17 : i64) : i64
// CHECK: %[[REPLACEMENT:.*]] = llvm.mlir.constant(42 : i64) : i64
// CHECK: %[[VALID:.*]] = llvm.zext {{.*}} : i1 to i32
// CHECK: %[[OBJECT:.*]] = llvm.inttoptr {{.*}} : i64 to !llvm.ptr
// CHECK: %[[FIELD_WIDTH:.*]] = llvm.mlir.constant(32768 : i64) : i64
// CHECK: %[[REPLACEMENT_WIDTH:.*]] = llvm.mlir.constant(8 : i32) : i32
// CHECK: llvm.call @talos_rt_v1_object_bits_insert(%[[OBJECT]], %[[BIT_OFFSET]], %[[FIELD_WIDTH]], %[[LOW]], %[[VALID]], %[[REPLACEMENT]], %[[REPLACEMENT_WIDTH]])
// Field loads read the object in place. A property that holds no managed
// word, at any width, is stored in place while the object's write-hooks word
// is zero, and through the runtime once it is set.
// CHECK-NOT: llvm.call @talos_rt_v1_object_bits_insert
// CHECK-NOT: llvm.call @talos_rt_v1_object_read
// CHECK: llvm.load {{.*}} -> vector<512xi64>
// CHECK: llvm.icmp "ne" %{{.*}}, %{{.*}} : i32
// CHECK-NEXT: llvm.cond_br
// CHECK-NEXT: ^{{bb[0-9]+}}:
// CHECK-NEXT: llvm.store {{.*}} : vector<512xi64>, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_object_write
// CHECK: llvm.load {{.*}} -> i32768
// CHECK: llvm.icmp "ne" %{{.*}}, %{{.*}} : i32
// CHECK-NEXT: llvm.cond_br
// CHECK-NEXT: ^{{bb[0-9]+}}:
// CHECK-NEXT: llvm.store {{.*}} : i64, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_object_write
// CHECK: llvm.icmp "ne" %{{.*}}, %{{.*}} : i32
// CHECK-NEXT: llvm.cond_br
// CHECK-NEXT: ^{{bb[0-9]+}}:
// CHECK-NEXT: llvm.store {{.*}} : i32768, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_object_write
// CHECK-NOT: llvm.call @talos_rt_v1_object_read
// CHECK: llvm.load {{.*}} -> i32768
// CHECK: llvm.udiv
// CHECK: llvm.call @talos_rt_v1_object_write
// CHECK-NOT: llvm.call @talos_rt_v1_object_bits_insert
// CHECK: llvm.call @talos_rt_v1_scheduler_managed_nba
// CHECK: llvm.call @base_get
// CHECK: llvm.getelementptr {{.*}}[0, 21]
// CHECK: llvm.call %
// CHECK: llvm.call @talos_rt_v1_object_cast
// CHECK: llvm.getelementptr {{.*}}[0, 21]
// CHECK: llvm.call %
// CHECK: llvm.call @talos_rt_v1_gc_safepoint
// CHECK-NOT: simulation.class
// CHECK-NOT: simulation.managed
