// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-sampled-calls))' | FileCheck %s --check-prefix=ALLOC
// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// 16.5.1. The class layout supplies the ranges once, including the unknown
// plane. The unused queue and duplicate field read add no range.
!ctx = !simulation.context
!h = !simulation.class_handle<@C>
!pa = !simulation.packed_array<2 : 0 x i32>
!ps = !simulation.packed_struct<[
  #simulation.field<name = "x", type = !simulation.logic<160>, ordinal = 0, packedOffset = 0>]>
!pu = !simulation.packed_union<fields = [
  #simulation.field<name = "x", type = i8, ordinal = 0, packedOffset = 0>], isTagged = false>
!ua = !simulation.unpacked_array<0 : 1 x !simulation.logic<8>>
!us = !simulation.unpacked_struct<[
  #simulation.field<name = "x", type = i160, ordinal = 0, packedOffset = 0>]>
!uu = !simulation.unpacked_union<fields = [
  #simulation.field<name = "x", type = !simulation.logic<96>, ordinal = 0, packedOffset = 0>], isTagged = false>
!q = !simulation.queue<i32, 0>
module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top"
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @a of @C at 0 : !pa <{is_static = false, is_weak = false}>
    simulation.class.field @b of @C at 1 : !ps <{is_static = false, is_weak = false}>
    simulation.class.field @c of @C at 2 : !pu <{is_static = false, is_weak = false}>
    simulation.class.field @unused of @C at 3 : !q <{is_static = false, is_weak = false}>
    simulation.class.field @d1 of @C at 4 : !ua <{is_static = false, is_weak = false}>
    simulation.class.field @e of @C at 5 : !us <{is_static = false, is_weak = false}>
    simulation.class.field @g of @C at 6 : !uu <{is_static = false, is_weak = false}>
    simulation.class.field @q of @C at 7 : !q <{is_static = false, is_weak = false}>
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      // ALLOC: simulation.class.alloc
      // ALLOC-NEXT: simulation.class.copy
      // ALLOC-NEXT: simulation.class.sampled
      // ALLOC-NEXT: simulation.class.field_ref
      %o = simulation.class.alloc %ctx : !ctx -> !h
      %copy = simulation.class.copy %ctx, %o : !ctx, !h -> !h
      %s = simulation.class.sampled %ctx, %copy : !ctx, !h -> !h
      %a = simulation.class.field_ref %s[@a] : !h -> !simulation.managed_ref<!pa, @C>
      %b = simulation.class.field_ref %s[@b] : !h -> !simulation.managed_ref<!ps, @C>
      %c = simulation.class.field_ref %s[@c] : !h -> !simulation.managed_ref<!pu, @C>
      %d = simulation.class.field_ref %s[@d1] : !h -> !simulation.managed_ref<!ua, @C>
      %e = simulation.class.field_ref %s[@e] : !h -> !simulation.managed_ref<!us, @C>
      %g = simulation.class.field_ref %s[@g] : !h -> !simulation.managed_ref<!uu, @C>
      %q = simulation.class.field_ref %s[@q] : !h -> !simulation.managed_ref<!q, @C>
      %va = simulation.managed.load %a : !simulation.managed_ref<!pa, @C> -> !pa
      %vb = simulation.managed.load %b : !simulation.managed_ref<!ps, @C> -> !ps
      %vc = simulation.managed.load %c : !simulation.managed_ref<!pu, @C> -> !pu
      %vd = simulation.managed.load %d : !simulation.managed_ref<!ua, @C> -> !ua
      %ve = simulation.managed.load %e : !simulation.managed_ref<!us, @C> -> !us
      %vg = simulation.managed.load %g : !simulation.managed_ref<!uu, @C> -> !uu
      %vq = simulation.managed.load %q : !simulation.managed_ref<!q, @C> -> !q
      %again = simulation.class.field_ref %s[@a] : !h -> !simulation.managed_ref<!pa, @C>
      %v = simulation.managed.load %again : !simulation.managed_ref<!pa, @C> -> !pa
      simulation.return
    }
  }
}
// CHECK-LABEL: llvm.func @main(
// CHECK: llvm.call @talos_rt_v1_class_register
// CHECK: llvm.mlir.constant(8 : i64)
// CHECK-NEXT: llvm.mlir.constant(12 : i64)
// CHECK-NEXT: llvm.call @talos_rt_v1_sampled_property_register
// CHECK: llvm.mlir.constant(24 : i64)
// CHECK-NEXT: llvm.mlir.constant(40 : i64)
// CHECK-NEXT: llvm.call @talos_rt_v1_sampled_property_register
// CHECK: llvm.mlir.constant(64 : i64)
// CHECK-NEXT: llvm.mlir.constant(1 : i64)
// CHECK-NEXT: llvm.call @talos_rt_v1_sampled_property_register
// CHECK-NOT: llvm.call @talos_rt_v1_sampled_property_register
// CHECK: llvm.mlir.constant(80 : i64)
// CHECK-NEXT: llvm.mlir.constant(4 : i64)
// CHECK-NEXT: llvm.call @talos_rt_v1_sampled_property_register
// CHECK: llvm.mlir.constant(88 : i64)
// CHECK-NEXT: llvm.mlir.constant(20 : i64)
// CHECK-NEXT: llvm.call @talos_rt_v1_sampled_property_register
// CHECK: llvm.mlir.constant(112 : i64)
// CHECK-NEXT: llvm.mlir.constant(24 : i64)
// CHECK-NEXT: llvm.call @talos_rt_v1_sampled_property_register
// CHECK: llvm.mlir.constant(136 : i64)
// CHECK-NEXT: llvm.mlir.constant(8 : i64)
// CHECK-NEXT: llvm.call @talos_rt_v1_sampled_property_register
// CHECK-NOT: llvm.call @talos_rt_v1_sampled_property_register
