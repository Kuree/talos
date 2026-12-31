// RUN: talos-opt %s --talos-sim-private-argument-copies --split-input-file | FileCheck %s

// 4.4.2.9. Stores to properties of objects made in this evaluation need no
// runtime check across all property types and store forms. Nonblocking
// assignments still schedule work and keep their check.
!ctx = !simulation.context
!h = !simulation.class_handle<@C>
!pa16 = !simulation.packed_array<1 : 0 x i8>
!pa96 = !simulation.packed_array<2 : 0 x i32>
!pa160 = !simulation.packed_array<4 : 0 x !simulation.logic<32>>
!ps32 = !simulation.packed_struct<[
  #simulation.field<name = "x", type = i32, ordinal = 0, packedOffset = 0>]>
!ps160 = !simulation.packed_struct<[
  #simulation.field<name = "x", type = !simulation.logic<160>, ordinal = 0, packedOffset = 0>]>
!pu8 = !simulation.packed_union<fields = [
  #simulation.field<name = "x", type = i8, ordinal = 0, packedOffset = 0>], isTagged = false>
!pu96 = !simulation.packed_union<fields = [
  #simulation.field<name = "x", type = !simulation.logic<96>, ordinal = 0, packedOffset = 0>], isTagged = false>
!ua8 = !simulation.unpacked_array<0 : 1 x !simulation.logic<8>>
!ua160 = !simulation.unpacked_array<0 : 1 x i160>
!us96 = !simulation.unpacked_struct<[
  #simulation.field<name = "x", type = !simulation.logic<96>, ordinal = 0, packedOffset = 0>]>
!us160 = !simulation.unpacked_struct<[
  #simulation.field<name = "x", type = i160, ordinal = 0, packedOffset = 0>]>
!uu32 = !simulation.unpacked_union<fields = [
  #simulation.field<name = "x", type = i32, ordinal = 0, packedOffset = 0>], isTagged = false>
!uu96 = !simulation.unpacked_union<fields = [
  #simulation.field<name = "x", type = !simulation.logic<96>, ordinal = 0, packedOffset = 0>], isTagged = false>
!q = !simulation.queue<i32, 0>
!da = !simulation.dynamic_array<i32>
!aa = !simulation.assoc_array<i32, i32, true, false>
module {
  simulation.design @own_types_and_users {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.report"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.C::init"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.make"
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @pa16 of @C at 0 : !pa16 <{debug_name = "pa16", is_static = false, is_weak = false}>
    simulation.class.field @pa96 of @C at 1 : !pa96 <{debug_name = "pa96", is_static = false, is_weak = false}>
    simulation.class.field @pa160 of @C at 2 : !pa160 <{debug_name = "pa160", is_static = false, is_weak = false}>
    simulation.class.field @ps32 of @C at 3 : !ps32 <{debug_name = "ps32", is_static = false, is_weak = false}>
    simulation.class.field @ps160 of @C at 4 : !ps160 <{debug_name = "ps160", is_static = false, is_weak = false}>
    simulation.class.field @pu8 of @C at 5 : !pu8 <{debug_name = "pu8", is_static = false, is_weak = false}>
    simulation.class.field @pu96 of @C at 6 : !pu96 <{debug_name = "pu96", is_static = false, is_weak = false}>
    simulation.class.field @ua8 of @C at 7 : !ua8 <{debug_name = "ua8", is_static = false, is_weak = false}>
    simulation.class.field @ua160 of @C at 8 : !ua160 <{debug_name = "ua160", is_static = false, is_weak = false}>
    simulation.class.field @us96 of @C at 9 : !us96 <{debug_name = "us96", is_static = false, is_weak = false}>
    simulation.class.field @us160 of @C at 10 : !us160 <{debug_name = "us160", is_static = false, is_weak = false}>
    simulation.class.field @uu32 of @C at 11 : !uu32 <{debug_name = "uu32", is_static = false, is_weak = false}>
    simulation.class.field @uu96 of @C at 12 : !uu96 <{debug_name = "uu96", is_static = false, is_weak = false}>
    simulation.class.field @q of @C at 13 : !q <{debug_name = "q", is_static = false, is_weak = false}>
    simulation.class.field @da of @C at 14 : !da <{debug_name = "da", is_static = false, is_weak = false}>
    simulation.class.field @aa of @C at 15 : !aa <{debug_name = "aa", is_static = false, is_weak = false}>
    simulation.class.field @wide of @C at 16 : i160 <{debug_name = "wide", is_static = false, is_weak = false}>

    // CHECK-LABEL: simulation.func private @init.__private(
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.managed.store
    simulation.func private @init(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                  %this: !h {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %f = simulation.class.field_ref %this[@pa96] : !h -> !simulation.managed_ref<!pa96, @C>
      %v = simulation.managed.load %f : !simulation.managed_ref<!pa96, @C> -> !pa96
      simulation.managed.store %v to %f : !pa96, !simulation.managed_ref<!pa96, @C>
      simulation.return
    }

    // CHECK-LABEL: simulation.func private @make(
    // CHECK-NOT: simulation.check_postponed
    simulation.func private @make(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> !h
        <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      %o = simulation.class.alloc %ctx : !ctx -> !h
      simulation.return %o : !h
    }

    // CHECK-LABEL: simulation.func @report(
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.managed.store
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.managed.element_store
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.managed.bits_dyn_store
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.argument_ref.store
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.queue.push_back
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.container.write
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.assoc.write
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.container.notify_owner
    // CHECK: simulation.check_postponed {{.*}}schedules a nonblocking assignment
    // CHECK-NEXT: simulation.managed.nba.enqueue
    simulation.func @report(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                            %src: !h {simulation.capture_kind = 1 : i32},
                            %flag: i1 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %c0 = arith.constant 0 : i32
      %c0_64 = arith.constant 0 : i64
      %c1 = arith.constant 1 : i32
      %a = simulation.class.alloc %ctx : !ctx -> !h
      %b = simulation.class.copy %ctx, %src : !ctx, !h -> !h
      %made = simulation.call @make(%ctx) : (!ctx) -> !h
      %sel = arith.select %flag, %a, %b : !h
      %null = simulation.class.null : !h
      %slot = simulation.ref.alloc %null : !h -> !simulation.ref<!h>
      simulation.ref.store %made to %slot : !h, !simulation.ref<!h>
      %loaded = simulation.ref.load %slot : !simulation.ref<!h> -> !h
      simulation.call @init(%ctx, %a) : (!ctx, !h) -> ()
      simulation.call @init(%ctx, %loaded) : (!ctx, !h) -> ()

      %f0 = simulation.class.field_ref %sel[@pa16] : !h -> !simulation.managed_ref<!pa16, @C>
      %f1 = simulation.class.field_ref %sel[@pa96] : !h -> !simulation.managed_ref<!pa96, @C>
      %f2 = simulation.class.field_ref %sel[@pa160] : !h -> !simulation.managed_ref<!pa160, @C>
      %f3 = simulation.class.field_ref %sel[@ps32] : !h -> !simulation.managed_ref<!ps32, @C>
      %f4 = simulation.class.field_ref %sel[@ps160] : !h -> !simulation.managed_ref<!ps160, @C>
      %f5 = simulation.class.field_ref %sel[@pu8] : !h -> !simulation.managed_ref<!pu8, @C>
      %f6 = simulation.class.field_ref %sel[@pu96] : !h -> !simulation.managed_ref<!pu96, @C>
      %f7 = simulation.class.field_ref %sel[@ua8] : !h -> !simulation.managed_ref<!ua8, @C>
      %f8 = simulation.class.field_ref %sel[@ua160] : !h -> !simulation.managed_ref<!ua160, @C>
      %f9 = simulation.class.field_ref %sel[@us96] : !h -> !simulation.managed_ref<!us96, @C>
      %f10 = simulation.class.field_ref %sel[@us160] : !h -> !simulation.managed_ref<!us160, @C>
      %f11 = simulation.class.field_ref %sel[@uu32] : !h -> !simulation.managed_ref<!uu32, @C>
      %f12 = simulation.class.field_ref %sel[@uu96] : !h -> !simulation.managed_ref<!uu96, @C>
      %v0 = simulation.managed.load %f0 : !simulation.managed_ref<!pa16, @C> -> !pa16
      %v1 = simulation.managed.load %f1 : !simulation.managed_ref<!pa96, @C> -> !pa96
      %v2 = simulation.managed.load %f2 : !simulation.managed_ref<!pa160, @C> -> !pa160
      %v3 = simulation.managed.load %f3 : !simulation.managed_ref<!ps32, @C> -> !ps32
      %v4 = simulation.managed.load %f4 : !simulation.managed_ref<!ps160, @C> -> !ps160
      %v5 = simulation.managed.load %f5 : !simulation.managed_ref<!pu8, @C> -> !pu8
      %v6 = simulation.managed.load %f6 : !simulation.managed_ref<!pu96, @C> -> !pu96
      %v7 = simulation.managed.load %f7 : !simulation.managed_ref<!ua8, @C> -> !ua8
      %v8 = simulation.managed.load %f8 : !simulation.managed_ref<!ua160, @C> -> !ua160
      %v9 = simulation.managed.load %f9 : !simulation.managed_ref<!us96, @C> -> !us96
      %v10 = simulation.managed.load %f10 : !simulation.managed_ref<!us160, @C> -> !us160
      %v11 = simulation.managed.load %f11 : !simulation.managed_ref<!uu32, @C> -> !uu32
      %v12 = simulation.managed.load %f12 : !simulation.managed_ref<!uu96, @C> -> !uu96
      simulation.managed.store %v0 to %f0 : !pa16, !simulation.managed_ref<!pa16, @C>
      simulation.managed.store %v1 to %f1 : !pa96, !simulation.managed_ref<!pa96, @C>
      simulation.managed.store %v2 to %f2 : !pa160, !simulation.managed_ref<!pa160, @C>
      simulation.managed.store %v3 to %f3 : !ps32, !simulation.managed_ref<!ps32, @C>
      simulation.managed.store %v4 to %f4 : !ps160, !simulation.managed_ref<!ps160, @C>
      simulation.managed.store %v5 to %f5 : !pu8, !simulation.managed_ref<!pu8, @C>
      simulation.managed.store %v6 to %f6 : !pu96, !simulation.managed_ref<!pu96, @C>
      simulation.managed.store %v7 to %f7 : !ua8, !simulation.managed_ref<!ua8, @C>
      simulation.managed.store %v8 to %f8 : !ua160, !simulation.managed_ref<!ua160, @C>
      simulation.managed.store %v9 to %f9 : !us96, !simulation.managed_ref<!us96, @C>
      simulation.managed.store %v10 to %f10 : !us160, !simulation.managed_ref<!us160, @C>
      simulation.managed.store %v11 to %f11 : !uu32, !simulation.managed_ref<!uu32, @C>
      simulation.managed.store %v12 to %f12 : !uu96, !simulation.managed_ref<!uu96, @C>

      %el = simulation.managed.element_load %f8[0] : !simulation.managed_ref<!ua160, @C> -> i160
      simulation.managed.element_store %el into %f8[1] : i160, !simulation.managed_ref<!ua160, @C>

      %fw = simulation.class.field_ref %loaded[@wide] : !h -> !simulation.managed_ref<i160, @C>
      simulation.managed.bits_dyn_store %c1 into %fw at %c0 : i32, !simulation.managed_ref<i160, @C>, i32

      %ar = simulation.argument_ref.from_managed %f1 : !simulation.managed_ref<!pa96, @C> -> !simulation.argument_ref<!pa96>
      simulation.argument_ref.store %v1 to %ar : !pa96, !simulation.argument_ref<!pa96>

      %fq = simulation.class.field_ref %a[@q] : !h -> !simulation.managed_ref<!q, @C>
      %qv = simulation.managed.load %fq : !simulation.managed_ref<!q, @C> -> !q
      simulation.queue.push_back %c1 into %qv : !q, i32

      %fda = simulation.class.field_ref %b[@da] : !h -> !simulation.managed_ref<!da, @C>
      %dav = simulation.managed.load %fda : !simulation.managed_ref<!da, @C> -> !da
      simulation.container.write %dav, %c0_64, %c1 : (!da, i64, i32) -> ()

      %faa = simulation.class.field_ref %loaded[@aa] : !h -> !simulation.managed_ref<!aa, @C>
      %aav = simulation.managed.load %faa : !simulation.managed_ref<!aa, @C> -> !aa
      simulation.assoc.write %aav, %c0, %c1 : (!aa, i32, i32) -> ()
      simulation.container.notify_owner %faa, %aav since %c0_64 : !simulation.managed_ref<!aa, @C>, !aa

      cf.cond_br %flag, ^nba, ^done
    ^nba:
      simulation.managed.nba.enqueue %v1 to %f1 : (!pa96, !simulation.managed_ref<!pa96, @C>) -> ()
      cf.br ^done
    ^done:
      simulation.return
    }
  }
}

// -----

// Mixed, escaped, property-loaded and multi-root shared objects keep checks.
!ctx = !simulation.context
!h = !simulation.class_handle<@C>
module {
  simulation.design @must_keep_checks {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.report_own"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.report_design"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.bump"
    simulation.code_unit.decl 4 in 0 function hierarchy "top.touch"
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @x of @C at 0 : i32 <{debug_name = "x", is_static = false, is_weak = false}>
    simulation.class.field @sub of @C at 1 : !h <{debug_name = "sub", is_static = false, is_weak = false}>

    // CHECK-LABEL: simulation.func private @bump.__private(
    // CHECK: simulation.check_postponed {{.*}}changes object property 'x'
    // CHECK-NEXT: simulation.managed.store
    simulation.func private @bump(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                  %o: !h {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      %c1 = arith.constant 1 : i32
      %f = simulation.class.field_ref %o[@x] : !h -> !simulation.managed_ref<i32, @C>
      simulation.managed.store %c1 to %f : i32, !simulation.managed_ref<i32, @C>
      simulation.return
    }

    simulation.func private @touch(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                   %r: !simulation.argument_ref<!h> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 8 : i32}> {
      simulation.return
    }

    // CHECK-LABEL: simulation.func @report_own(
    simulation.func @report_own(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                %design: !h {simulation.capture_kind = 1 : i32},
                                %flag: i1 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %c1 = arith.constant 1 : i32
      %own = simulation.class.alloc %ctx : !ctx -> !h
      simulation.call @bump(%ctx, %own) : (!ctx, !h) -> ()

      // Loaded from a property: must keep check even when outer object is own.
      %fsub = simulation.class.field_ref %own[@sub] : !h -> !simulation.managed_ref<!h, @C>
      %sub = simulation.managed.load %fsub : !simulation.managed_ref<!h, @C> -> !h
      %fx1 = simulation.class.field_ref %sub[@x] : !h -> !simulation.managed_ref<i32, @C>
      // CHECK: simulation.check_postponed {{.*}}changes object property 'x'
      // CHECK-NEXT: simulation.managed.store
      simulation.managed.store %c1 to %fx1 : i32, !simulation.managed_ref<i32, @C>

      // Select mixing own and design handle: must keep check.
      %mix = arith.select %flag, %own, %design : !h
      %fx2 = simulation.class.field_ref %mix[@x] : !h -> !simulation.managed_ref<i32, @C>
      // CHECK: simulation.check_postponed {{.*}}changes object property 'x'
      // CHECK-NEXT: simulation.managed.store
      simulation.managed.store %c1 to %fx2 : i32, !simulation.managed_ref<i32, @C>

      // Local slot whose address escaped to a ref call: must keep check.
      %slot = simulation.ref.alloc %own : !h -> !simulation.ref<!h>
      %ref = simulation.argument_ref.from_ref %slot : !simulation.ref<!h> -> !simulation.argument_ref<!h>
      simulation.call @touch(%ctx, %ref) : (!ctx, !simulation.argument_ref<!h>) -> ()
      %esc = simulation.ref.load %slot : !simulation.ref<!h> -> !h
      %fx3 = simulation.class.field_ref %esc[@x] : !h -> !simulation.managed_ref<i32, @C>
      // CHECK: simulation.check_postponed {{.*}}changes object property 'x'
      // CHECK-NEXT: simulation.managed.store
      simulation.managed.store %c1 to %fx3 : i32, !simulation.managed_ref<i32, @C>
      simulation.return
    }

    simulation.func @report_design(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                   %design: !h {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      simulation.call @bump(%ctx, %design) : (!ctx, !h) -> ()
      simulation.return
    }
  }
}
