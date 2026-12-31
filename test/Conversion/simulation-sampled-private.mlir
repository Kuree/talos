// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-sampled-calls))' | FileCheck %s

// 16.5.1. A fresh receiver and its exact aliases stay live. The method
// that also reads an external variable still needs a sampled copy.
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
module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 always hierarchy "top"
    simulation.code_unit.decl 2 in 0 function hierarchy "f"
    simulation.code_unit.decl 3 in 0 function hierarchy "get"
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @a of @C at 0 : !pa <{is_static = false, is_weak = false}>
    simulation.class.field @b of @C at 1 : !ps <{is_static = false, is_weak = false}>
    simulation.class.field @c of @C at 2 : !pu <{is_static = false, is_weak = false}>
    simulation.class.field @d1 of @C at 3 : !ua <{is_static = false, is_weak = false}>
    simulation.class.field @e of @C at 4 : !us <{is_static = false, is_weak = false}>
    simulation.class.field @g of @C at 5 : !uu <{is_static = false, is_weak = false}>
    simulation.func @top(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %receiver = simulation.class.null : !h
      %v = simulation.class.direct_call @get %receiver() {simulation.reads_sampled_values} : (!h) -> i32
      simulation.call @f(%ctx) {simulation.reads_sampled_defaults} : (!ctx) -> ()
      simulation.return
    }
    simulation.func @f(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %o = simulation.class.alloc %ctx : !ctx -> !h
      %a = simulation.class.field_ref %o[@a] : !h -> !simulation.managed_ref<!pa, @C>
      %b = simulation.class.field_ref %o[@b] : !h -> !simulation.managed_ref<!ps, @C>
      %c = simulation.class.field_ref %o[@c] : !h -> !simulation.managed_ref<!pu, @C>
      %d = simulation.class.field_ref %o[@d1] : !h -> !simulation.managed_ref<!ua, @C>
      %e = simulation.class.field_ref %o[@e] : !h -> !simulation.managed_ref<!us, @C>
      %g = simulation.class.field_ref %o[@g] : !h -> !simulation.managed_ref<!uu, @C>
      %ra = simulation.argument_ref.from_managed %a : !simulation.managed_ref<!pa, @C> -> !simulation.argument_ref<!pa>
      %rb = simulation.argument_ref.from_managed %b : !simulation.managed_ref<!ps, @C> -> !simulation.argument_ref<!ps>
      %rc = simulation.argument_ref.from_managed %c : !simulation.managed_ref<!pu, @C> -> !simulation.argument_ref<!pu>
      %rd = simulation.argument_ref.from_managed %d : !simulation.managed_ref<!ua, @C> -> !simulation.argument_ref<!ua>
      %re = simulation.argument_ref.from_managed %e : !simulation.managed_ref<!us, @C> -> !simulation.argument_ref<!us>
      %rg = simulation.argument_ref.from_managed %g : !simulation.managed_ref<!uu, @C> -> !simulation.argument_ref<!uu>
      %va = simulation.managed.load %a : !simulation.managed_ref<!pa, @C> -> !pa
      %vb = simulation.managed.load %b : !simulation.managed_ref<!ps, @C> -> !ps
      %vc = simulation.managed.load %c : !simulation.managed_ref<!pu, @C> -> !pu
      %vd = simulation.managed.load %d : !simulation.managed_ref<!ua, @C> -> !ua
      %ve = simulation.managed.load %e : !simulation.managed_ref<!us, @C> -> !us
      %vg = simulation.managed.load %g : !simulation.managed_ref<!uu, @C> -> !uu
      %copy = simulation.class.copy %ctx, %o : !ctx, !h -> !h
      %v = simulation.class.direct_call @get %copy() : (!h) -> i32
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @f.$sample_default(
    // CHECK-COUNT-6: simulation.argument_ref.from_managed
    // CHECK-COUNT-6: simulation.managed.load
    // CHECK: simulation.class.direct_call @get.$sample_default
    simulation.func @get(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                         %o: !h {simulation.capture_kind = 1 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %a = simulation.class.field_ref %o[@a] : !h -> !simulation.managed_ref<!pa, @C>
      %b = simulation.class.field_ref %o[@b] : !h -> !simulation.managed_ref<!ps, @C>
      %c = simulation.class.field_ref %o[@c] : !h -> !simulation.managed_ref<!pu, @C>
      %d = simulation.class.field_ref %o[@d1] : !h -> !simulation.managed_ref<!ua, @C>
      %e = simulation.class.field_ref %o[@e] : !h -> !simulation.managed_ref<!us, @C>
      %g = simulation.class.field_ref %o[@g] : !h -> !simulation.managed_ref<!uu, @C>
      %va = simulation.managed.load %a : !simulation.managed_ref<!pa, @C> -> !pa
      %vb = simulation.managed.load %b : !simulation.managed_ref<!ps, @C> -> !ps
      %vc = simulation.managed.load %c : !simulation.managed_ref<!pu, @C> -> !pu
      %vd = simulation.managed.load %d : !simulation.managed_ref<!ua, @C> -> !ua
      %ve = simulation.managed.load %e : !simulation.managed_ref<!us, @C> -> !us
      %vg = simulation.managed.load %g : !simulation.managed_ref<!uu, @C> -> !uu
      %x = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %n = simulation.ref.load %x : !simulation.ref<i32> -> i32
      simulation.return %n : i32
    }
    // CHECK-LABEL: simulation.func private @get.$sample_default(
    // CHECK-COUNT-6: simulation.managed.load
    // CHECK: arith.constant 0 : i32

    // With an external receiver all six loads need a time-zero default.
    // CHECK-LABEL: simulation.func private @get.$sampled(
    // CHECK-NOT: simulation.time.now
    // CHECK: cf.cond_br
    // CHECK: simulation.aggregate.default : !simulation.packed_array
    // CHECK: simulation.managed.load
    // CHECK: simulation.aggregate.default : !simulation.packed_struct
    // CHECK: simulation.aggregate.default : !simulation.packed_union
    // CHECK: simulation.aggregate.default : !simulation.unpacked_array
    // CHECK: simulation.aggregate.default : !simulation.unpacked_struct
    // CHECK: simulation.aggregate.default : !simulation.unpacked_union
  }
}
