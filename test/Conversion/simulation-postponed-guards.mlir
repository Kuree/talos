// RUN: talos-opt %s --talos-sim-private-argument-copies | FileCheck %s

// 4.4.2.9. Check the reference before writing, independently of the
// representation of its contents. An NBA must also check the scheduling
// effect, even when the object belongs to the evaluation.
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
    simulation.code_unit.decl 1 in 0 initial hierarchy "top"
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @a of @C at 0 : !pa <{debug_name = "a", is_static = false, is_weak = false}>
    simulation.class.field @b of @C at 1 : !ps <{debug_name = "b", is_static = false, is_weak = false}>
    simulation.class.field @c of @C at 2 : !pu <{debug_name = "c", is_static = false, is_weak = false}>
    simulation.class.field @d1 of @C at 3 : !ua <{debug_name = "d", is_static = false, is_weak = false}>
    simulation.class.field @e of @C at 4 : !us <{debug_name = "e", is_static = false, is_weak = false}>
    simulation.class.field @f of @C at 5 : !uu <{debug_name = "f", is_static = false, is_weak = false}>
    simulation.storage.decl 0 in 0 : !pa design hierarchy "top.a"
    simulation.storage.decl 1 in 0 : !ps design hierarchy "top.b"
    simulation.storage.decl 2 in 0 : !pu design hierarchy "top.c"
    simulation.storage.decl 3 in 0 : !ua design hierarchy "top.d"
    simulation.storage.decl 4 in 0 : !us design hierarchy "top.e"
    simulation.storage.decl 5 in 0 : !uu design hierarchy "top.f"
    simulation.func @report(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                            %o: !h {simulation.capture_kind = 1 : i32},
                            %do: i1 {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64, home_region = 16 : i32}> {
      cf.cond_br %do, ^write, ^done
    ^write:
      %a = simulation.class.field_ref %o[@a] : !h -> !simulation.managed_ref<!pa, @C>
      %b = simulation.class.field_ref %o[@b] : !h -> !simulation.managed_ref<!ps, @C>
      %c = simulation.class.field_ref %o[@c] : !h -> !simulation.managed_ref<!pu, @C>
      %d = simulation.class.field_ref %o[@d1] : !h -> !simulation.managed_ref<!ua, @C>
      %e = simulation.class.field_ref %o[@e] : !h -> !simulation.managed_ref<!us, @C>
      %f = simulation.class.field_ref %o[@f] : !h -> !simulation.managed_ref<!uu, @C>
      %va = simulation.managed.load %a : !simulation.managed_ref<!pa, @C> -> !pa
      %vb = simulation.managed.load %b : !simulation.managed_ref<!ps, @C> -> !ps
      %vc = simulation.managed.load %c : !simulation.managed_ref<!pu, @C> -> !pu
      %vd = simulation.managed.load %d : !simulation.managed_ref<!ua, @C> -> !ua
      %ve = simulation.managed.load %e : !simulation.managed_ref<!us, @C> -> !us
      %vf = simulation.managed.load %f : !simulation.managed_ref<!uu, @C> -> !uu
      // CHECK-NOT: simulation.check_postponed
      // CHECK: %[[A:.*]] = simulation.argument_ref.from_managed
      // CHECK-NEXT: simulation.check_postponed {{.*}}changes object property 'a' of the design during $strobe" %[[A]]
      // CHECK-NEXT: simulation.managed.store
      // CHECK-COUNT-5: simulation.check_postponed {{.*}}changes object property
      simulation.managed.store %va to %a : !pa, !simulation.managed_ref<!pa, @C>
      simulation.managed.store %vb to %b : !ps, !simulation.managed_ref<!ps, @C>
      simulation.managed.store %vc to %c : !pu, !simulation.managed_ref<!pu, @C>
      simulation.managed.store %vd to %d : !ua, !simulation.managed_ref<!ua, @C>
      simulation.managed.store %ve to %e : !us, !simulation.managed_ref<!us, @C>
      simulation.managed.store %vf to %f : !uu, !simulation.managed_ref<!uu, @C>
      %ra = simulation.argument_ref.from_managed %a : !simulation.managed_ref<!pa, @C> -> !simulation.argument_ref<!pa>
      %rb = simulation.argument_ref.from_managed %b : !simulation.managed_ref<!ps, @C> -> !simulation.argument_ref<!ps>
      %rc = simulation.argument_ref.from_managed %c : !simulation.managed_ref<!pu, @C> -> !simulation.argument_ref<!pu>
      %rd = simulation.argument_ref.from_managed %d : !simulation.managed_ref<!ua, @C> -> !simulation.argument_ref<!ua>
      %re = simulation.argument_ref.from_managed %e : !simulation.managed_ref<!us, @C> -> !simulation.argument_ref<!us>
      %rf = simulation.argument_ref.from_managed %f : !simulation.managed_ref<!uu, @C> -> !simulation.argument_ref<!uu>
      // CHECK-COUNT-6: simulation.check_postponed {{.*}}changes object property
      // CHECK-NEXT: simulation.argument_ref.store
      simulation.argument_ref.store %va to %ra : !pa, !simulation.argument_ref<!pa>
      simulation.argument_ref.store %vb to %rb : !ps, !simulation.argument_ref<!ps>
      simulation.argument_ref.store %vc to %rc : !pu, !simulation.argument_ref<!pu>
      simulation.argument_ref.store %vd to %rd : !ua, !simulation.argument_ref<!ua>
      simulation.argument_ref.store %ve to %re : !us, !simulation.argument_ref<!us>
      simulation.argument_ref.store %vf to %rf : !uu, !simulation.argument_ref<!uu>
      %sa = simulation.context.storage %ctx[0] : !simulation.ref<!pa>
      %sb = simulation.context.storage %ctx[1] : !simulation.ref<!ps>
      %sc = simulation.context.storage %ctx[2] : !simulation.ref<!pu>
      %sd = simulation.context.storage %ctx[3] : !simulation.ref<!ua>
      %se = simulation.context.storage %ctx[4] : !simulation.ref<!us>
      %sf = simulation.context.storage %ctx[5] : !simulation.ref<!uu>
      // CHECK-COUNT-6: simulation.check_postponed {{.*}}changes 'top.
      // CHECK-NEXT: simulation.ref.store
      simulation.ref.store %va to %sa : !pa, !simulation.ref<!pa>
      simulation.ref.store %vb to %sb : !ps, !simulation.ref<!ps>
      simulation.ref.store %vc to %sc : !pu, !simulation.ref<!pu>
      simulation.ref.store %vd to %sd : !ua, !simulation.ref<!ua>
      simulation.ref.store %ve to %se : !us, !simulation.ref<!us>
      simulation.ref.store %vf to %sf : !uu, !simulation.ref<!uu>
      // CHECK-COUNT-6: simulation.check_postponed {{.*}}changes 'top.
      // CHECK-NEXT: simulation.ref.copy
      simulation.ref.copy %sa to %sa : !simulation.ref<!pa>
      simulation.ref.copy %sb to %sb : !simulation.ref<!ps>
      simulation.ref.copy %sc to %sc : !simulation.ref<!pu>
      simulation.ref.copy %sd to %sd : !simulation.ref<!ua>
      simulation.ref.copy %se to %se : !simulation.ref<!us>
      simulation.ref.copy %sf to %sf : !simulation.ref<!uu>
      // CHECK-COUNT-6: simulation.check_postponed {{.*}}schedules a nonblocking assignment
      // CHECK-NEXT: simulation.managed.nba.enqueue
      simulation.managed.nba.enqueue %va to %a : (!pa, !simulation.managed_ref<!pa, @C>) -> ()
      simulation.managed.nba.enqueue %vb to %b : (!ps, !simulation.managed_ref<!ps, @C>) -> ()
      simulation.managed.nba.enqueue %vc to %c : (!pu, !simulation.managed_ref<!pu, @C>) -> ()
      simulation.managed.nba.enqueue %vd to %d : (!ua, !simulation.managed_ref<!ua, @C>) -> ()
      simulation.managed.nba.enqueue %ve to %e : (!us, !simulation.managed_ref<!us, @C>) -> ()
      simulation.managed.nba.enqueue %vf to %f : (!uu, !simulation.managed_ref<!uu, @C>) -> ()
      cf.br ^done
    ^done:
      simulation.return
    }
  }
}
