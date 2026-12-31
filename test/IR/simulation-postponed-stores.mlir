// RUN: talos-opt %s -talos-sim-private-argument-copies -split-input-file -verify-diagnostics -o /dev/null

// What a $strobe or strobe covergroup calls cannot write a design variable or
// mutate a design object in place (IEEE 1800-2023 4.4.2.9, 19.3). Errors name
// the source path; harmless empty-container creation, own objects, runtime-
// checked handles, recursive arg swaps, and compiler-internal fields pass.

!c = !simulation.context
!r32 = !simulation.ref<i32>
!ar32 = !simulation.argument_ref<i32>
!q = !simulation.queue<i32, 0>
!rq = !simulation.ref<!q>
!aa = !simulation.assoc_array<i32, i32, true, false>
!mb = !simulation.mailbox<i32>
!sm = !simulation.semaphore
!a = !simulation.class_handle<@A>
!m64 = !simulation.managed_ref<i64, @A>
!cg = !simulation.covergroup_handle<@G>

module {
  simulation.design @postponed_stores attributes {simulation.display_paths = {"t.f.x.$shadow.0" = "t.f.x"}} {
    simulation.class.decl @A id 1 <{debug_name = "A", is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @A_rand of @A at 0 : i64 <{debug_name = "__talos_rand_mode", is_static = false, is_weak = false}>
    simulation.class.field @A_con of @A at 1 : i64 <{debug_name = "__talos_constraint_mode", is_static = false, is_weak = false}>
    simulation.class.field @A_rng of @A at 2 : i64 <{debug_name = "__talos_rng_state", is_static = false, is_weak = false}>
    simulation.covergroup.decl @G schema 1 debug "G"
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design hierarchy "t.v"
    simulation.storage.decl 1 in 0 : !q design hierarchy "t.q"
    simulation.storage.decl 2 in 0 : i8 design hierarchy "t.val"
    simulation.storage.decl 3 in 0 : !q design hierarchy "t.list"
    simulation.storage.decl 4 in 0 : !aa design hierarchy "t.map"
    simulation.storage.decl 5 in 0 : !mb design hierarchy "t.box"
    simulation.storage.decl 6 in 0 : !sm design hierarchy "t.keys"
    simulation.storage.decl 7 in 0 : i32 design hierarchy "t.x"
    simulation.storage.decl 8 in 0 : i32 design hierarchy "t.y"
    simulation.storage.decl 9 in 0 : !a design hierarchy "t.a"
    simulation.storage.decl 10 in 0 : i32 design hierarchy "t.G.type_option.$coverage$1$0"
    simulation.storage.decl 11 in 0 : i32 design hierarchy "t.G.cp.type_option.$coverage$1$5"
    simulation.storage.decl 12 in 0 : !cg design hierarchy "t.g"
    simulation.storage.decl 13 in 0 : i32 static hierarchy "t.f.x.$shadow.0" debug "x" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "t.add"
    simulation.code_unit.decl 2 in 0 function hierarchy "t.get"
    simulation.code_unit.decl 3 in 0 function hierarchy "t.mk"
    simulation.code_unit.decl 4 in 0 function hierarchy "t.send"
    simulation.code_unit.decl 5 in 0 function hierarchy "t.take"
    simulation.code_unit.decl 6 in 0 function hierarchy "t.set"
    simulation.code_unit.decl 7 in 0 function hierarchy "t.rot"
    simulation.code_unit.decl 8 in 0 initial hierarchy "t.strobe"
    simulation.code_unit.decl 9 in 0 task hierarchy "t.tstrobe"
    simulation.code_unit.decl 10 in 0 observer hierarchy "t.eval"

    simulation.func private @add(%c: !c {simulation.capture_kind = 0 : i32}, %v: !ar32 {simulation.capture_kind = 1 : i32}) <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %k1 = arith.constant 1 : i32
      // expected-error @below {{changes 't.v' during $strobe}}
      simulation.argument_ref.store %k1 to %v : i32, !ar32
      simulation.return
    }
    simulation.func private @get(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %v = simulation.context.storage %c[0] : !r32
      %p = simulation.argument_ref.from_ref %v : !r32 -> !ar32
      simulation.call @add(%c, %p) : (!c, !ar32) -> ()
      simulation.return
    }
    // Null-guarded empty container creation with makes_referenced_element is allowed.
    simulation.func private @mk(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      %z = arith.constant 0 : i64
      %q = simulation.context.storage %c[1] : !rq
      %old = simulation.ref.load %q : !rq -> !q
      %nil = simulation.managed.is_null %old : (!q) -> i1
      cf.cond_br %nil, ^make, ^done
    ^make:
      %e = simulation.container.create %z <{alignment = 1 : i64, bit_width = 32 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !q
      %cp = simulation.container.clone %e : (!q) -> !q
      simulation.ref.store %cp to %q {simulation.makes_referenced_element} : !q, !rq
      cf.br ^done
    ^done:
      simulation.return
    }
    simulation.func private @send(%c: !c {simulation.capture_kind = 0 : i32}, %b: !mb {simulation.capture_kind = 1 : i32}) <{code_unit_id = 4 : i64, entry_kind = 8 : i32}> {
      %k1 = arith.constant 1 : i32
      %ok = simulation.mailbox.try_put %b, %k1 : (!mb, i32) -> i1
      simulation.return
    }
    simulation.func private @take(%c: !c {simulation.capture_kind = 0 : i32}, %k: !sm {simulation.capture_kind = 1 : i32}) <{code_unit_id = 5 : i64, entry_kind = 8 : i32}> {
      %k1 = arith.constant 1 : i32
      %ok = simulation.semaphore.try_get %k, %k1 : (!sm, i32) -> i1
      simulation.return
    }
    // Called twice from @strobe: each write reports once.
    simulation.func private @set(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 6 : i64, entry_kind = 8 : i32}> {
      %k1 = arith.constant 1 : i32
      %x = simulation.context.storage %c[7] : !r32
      %y = simulation.context.storage %c[8] : !r32
      // expected-error @below {{changes 't.x' during $strobe}}
      simulation.ref.store %k1 to %x : i32, !r32
      // expected-error @below {{changes 't.y' during $strobe}}
      simulation.ref.store %k1 to %y : i32, !r32
      simulation.return
    }
    // Recursive argument swap defers checking to runtime.
    simulation.func private @rot(%c: !c {simulation.capture_kind = 0 : i32}, %a: !ar32 {simulation.capture_kind = 1 : i32}, %b: !ar32 {simulation.capture_kind = 1 : i32}, %last: i1 {simulation.capture_kind = 1 : i32}) <{code_unit_id = 7 : i64, entry_kind = 8 : i32}> {
      %t = arith.constant true
      cf.cond_br %last, ^w, ^r
    ^w:
      %k1 = arith.constant 1 : i32
      simulation.argument_ref.store %k1 to %a : i32, !ar32
      simulation.return
    ^r:
      simulation.call @rot(%c, %b, %a, %t) : (!c, !ar32, !ar32, i1) -> ()
      simulation.return
    }
    simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 8 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %z = arith.constant 0 : i64
      %k1 = arith.constant 1 : i32
      %f = arith.constant false
      simulation.call @get(%c) : (!c) -> ()
      simulation.call @mk(%c) : (!c) -> ()
      // makes_referenced_element alone does not permit non-container or unguarded stores.
      %v = simulation.context.storage %c[0] : !r32
      // expected-error @below {{changes 't.v' during $strobe}}
      simulation.ref.store %k1 to %v {simulation.makes_referenced_element} : i32, !r32
      %q = simulation.context.storage %c[1] : !rq
      %eq = simulation.container.create %z <{alignment = 1 : i64, bit_width = 32 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !q
      // expected-error @below {{changes 't.q' during $strobe}}
      simulation.ref.store %eq to %q {simulation.makes_referenced_element} : !q, !rq
      // In-place mutations of design containers vs runtime-checked/own objects.
      %sl = simulation.context.storage %c[3] : !rq
      %ls = simulation.ref.load %sl : !rq -> !q
      // expected-error @below {{changes 't.list' during $strobe}}
      simulation.container.delete %ls : (!q) -> ()
      %cp = simulation.container.clone %ls : (!q) -> !q
      %own = simulation.ref.alloc %cp : !q -> !rq
      %ov = simulation.ref.load %own : !rq -> !q
      simulation.container.delete %ov : (!q) -> ()
      %sm = simulation.context.storage %c[4] : !simulation.ref<!aa>
      %mp = simulation.ref.load %sm : !simulation.ref<!aa> -> !aa
      // expected-error @below {{changes 't.map' during $strobe}}
      simulation.assoc.delete %mp, %k1 : (!aa, i32) -> ()
      %sb = simulation.context.storage %c[5] : !simulation.ref<!mb>
      %bx = simulation.ref.load %sb : !simulation.ref<!mb> -> !mb
      simulation.call @send(%c, %bx) : (!c, !mb) -> ()
      %sk = simulation.context.storage %c[6] : !simulation.ref<!sm>
      %ks = simulation.ref.load %sk : !simulation.ref<!sm> -> !sm
      %g0 = simulation.semaphore.try_get %ks, %k1 : (!sm, i32) -> i1
      %ok = simulation.semaphore.create %k1 : (i32) -> !sm
      simulation.call @take(%c, %ok) : (!c, !sm) -> ()
      simulation.call @set(%c) : (!c) -> ()
      simulation.call @set(%c) : (!c) -> ()
      %x = simulation.context.storage %c[7] : !r32
      %y = simulation.context.storage %c[8] : !r32
      %ax = simulation.argument_ref.from_ref %x : !r32 -> !ar32
      %ay = simulation.argument_ref.from_ref %y : !r32 -> !ar32
      simulation.call @rot(%c, %ax, %ay, %f) : (!c, !ar32, !ar32, i1) -> ()
      // Internal fields, covergroup start/stop, and display-path diagnostics.
      %sa = simulation.context.storage %c[9] : !simulation.ref<!a>
      %oa = simulation.ref.load %sa : !simulation.ref<!a> -> !a
      %fr = simulation.class.field_ref %oa[@A_rand] : !a -> !m64
      simulation.managed.store %z to %fr : i64, !m64
      %fc = simulation.class.field_ref %oa[@A_con] : !a -> !m64
      simulation.managed.store %z to %fc : i64, !m64
      %fs = simulation.class.field_ref %oa[@A_rng] : !a -> !m64
      simulation.managed.store %z to %fs : i64, !m64
      %ty = simulation.context.storage %c[10] : !r32
      // expected-error @below {{changes 't.G::type_option' during $strobe}}
      simulation.ref.store %k1 to %ty : i32, !r32
      %it = simulation.context.storage %c[11] : !r32
      // expected-error @below {{changes 't.G::cp::type_option' during $strobe}}
      simulation.ref.store %k1 to %it : i32, !r32
      %sg = simulation.context.storage %c[12] : !simulation.ref<!cg>
      %hg = simulation.ref.load %sg : !simulation.ref<!cg> -> !cg
      simulation.covergroup.stop %c, %hg item 0 : !c, !cg
      simulation.covergroup.start %c, %hg item 0 : !c, !cg
      %sh = simulation.context.storage %c[13] : !r32
      // expected-error @below {{changes 't.f.x' during $strobe}}
      simulation.ref.store %k1 to %sh : i32, !r32
      simulation.return
    }
    // Captured storage descriptor in a postponed task.
    simulation.func @tstrobe(%c: !c {simulation.capture_kind = 0 : i32}, %v: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 12 : i32, code_unit_id = 9 : i64, home_region = 16 : i32}> {
      %k1 = arith.constant 1 : i8
      // expected-error @below {{changes 't.val' during $strobe}}
      simulation.ref.store %k1 to %v : i8, !simulation.ref<i8>
      simulation.return
    }
    // Strobe covergroup evaluator (IEEE 1800-2023 19.3).
    simulation.func private @eval(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 2 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 10 : i64}> attributes {simulation.covergroup_event_sample_evaluator, simulation.covergroup_strobe_sample_evaluator} {
      %f = arith.constant false
      // expected-error @below {{changes a variable or net of the design during covergroup sampling}}
      simulation.ref.store %f to %clk : i1, !simulation.ref<i1>
      simulation.return %f : i1
    }
  }
}

// -----

// Own class objects (constructor, linked fields, mixed own/shared helper) and
// virtual calls (known base, mixed base/derived, queue element) (IEEE 1800-2023 8.20).

!c = !simulation.context
!a = !simulation.class_handle<@A>
!b = !simulation.class_handle<@B>
!xa = !simulation.managed_ref<i32, @A>
!xb = !simulation.managed_ref<i32, @B>
!nx = !simulation.managed_ref<!a, @A>
!la = !simulation.queue<!a, 0>

module {
  simulation.design @postponed_classes {
    simulation.class.decl @A id 1 <{debug_name = "A", is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @A_x of @A at 0 : i32 <{debug_name = "x", is_static = false, is_weak = false}>
    simulation.class.field @A_next of @A at 1 : !a <{debug_name = "next", is_static = false, is_weak = false}>
    simulation.class.decl @B id 2 extends @A <{debug_name = "B", is_abstract = false, is_final = false, is_interface = false}>
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !a design hierarchy "t.only_a"
    simulation.storage.decl 1 in 0 : !a design hierarchy "t.a_or_b"
    simulation.storage.decl 2 in 0 : !la design hierarchy "t.list"
    simulation.code_unit.decl 1 in 0 function hierarchy "t.A::new"
    simulation.code_unit.decl 2 in 0 function hierarchy "t.set"
    simulation.code_unit.decl 3 in 0 function hierarchy "t.A::get"
    simulation.code_unit.decl 4 in 0 function hierarchy "t.B::get"
    simulation.code_unit.decl 5 in 0 initial hierarchy "t.init"
    simulation.code_unit.decl 6 in 0 initial hierarchy "t.strobe"

    simulation.func private @new(%c: !c {simulation.capture_kind = 0 : i32}, %this: !a {simulation.capture_kind = 1 : i32}) <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %k1 = arith.constant 1 : i32
      %x = simulation.class.field_ref %this[@A_x] : !a -> !xa
      simulation.managed.store %k1 to %x : i32, !xa
      simulation.return
    }
    simulation.func private @set(%c: !c {simulation.capture_kind = 0 : i32}, %o: !a {simulation.capture_kind = 1 : i32}) <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %k1 = arith.constant 1 : i32
      %x = simulation.class.field_ref %o[@A_x] : !a -> !xa
      simulation.managed.store %k1 to %x : i32, !xa
      simulation.return
    }
    simulation.func private @get_a(%c: !c {simulation.capture_kind = 0 : i32}, %this: !a {simulation.capture_kind = 1 : i32}) <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      simulation.return
    }
    simulation.func private @get_b(%c: !c {simulation.capture_kind = 0 : i32}, %this: !b {simulation.capture_kind = 1 : i32}) <{code_unit_id = 4 : i64, entry_kind = 8 : i32}> {
      %k1 = arith.constant 1 : i32
      %x = simulation.class.field_ref %this[@A_x] : !b -> !xb
      simulation.managed.store %k1 to %x : i32, !xb
      simulation.return
    }
    simulation.class.method @A_get of @A slot 0 signature_id 7 implemented_by @get_a : (!c, !a) -> () <{debug_name = "get", is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.class.method @B_get of @B slot 0 signature_id 7 implemented_by @get_b : (!c, !b) -> () <{debug_name = "get", is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.func @init(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5 : i64, entry_kind = 1 : i32, home_region = 2 : i32}> {
      %a = simulation.class.alloc %c : !c -> !a
      %b = simulation.class.alloc %c : !c -> !b
      %up = simulation.class.cast %b : !b to !a
      %s0 = simulation.context.storage %c[0] : !simulation.ref<!a>
      %s1 = simulation.context.storage %c[1] : !simulation.ref<!a>
      simulation.ref.store %a to %s0 : !a, !simulation.ref<!a>
      simulation.ref.store %a to %s1 : !a, !simulation.ref<!a>
      simulation.ref.store %up to %s1 : !a, !simulation.ref<!a>
      %s2 = simulation.context.storage %c[2] : !simulation.ref<!la>
      %ls = simulation.ref.load %s2 : !simulation.ref<!la> -> !la
      simulation.queue.push_back %up into %ls : !la, !a
      simulation.return
    }
    simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 6 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %k2 = arith.constant 2 : i32
      %z = arith.constant 0 : i64
      %o1 = simulation.class.alloc %c : !c -> !a
      %o2 = simulation.class.alloc %c : !c -> !a
      simulation.class.direct_call @new %o1() : (!a) -> ()
      %n1 = simulation.class.field_ref %o1[@A_next] : !a -> !nx
      simulation.managed.store %o2 to %n1 : !a, !nx
      %l1 = simulation.managed.load %n1 : !nx -> !a
      %x1 = simulation.class.field_ref %l1[@A_x] : !a -> !xa
      simulation.managed.store %k2 to %x1 : i32, !xa
      simulation.call @set(%c, %o1) : (!c, !a) -> ()
      %s0 = simulation.context.storage %c[0] : !simulation.ref<!a>
      %oa = simulation.ref.load %s0 : !simulation.ref<!a> -> !a
      simulation.call @set(%c, %oa) : (!c, !a) -> ()
      %n2 = simulation.class.field_ref %o2[@A_next] : !a -> !nx
      simulation.managed.store %oa to %n2 : !a, !nx
      %l2 = simulation.managed.load %n2 : !nx -> !a
      %x2 = simulation.class.field_ref %l2[@A_x] : !a -> !xa
      simulation.managed.store %k2 to %x2 : i32, !xa
      simulation.class.virtual_call %oa[@A_get] slot 0 signature_id 7() : (!a) -> ()
      %s1 = simulation.context.storage %c[1] : !simulation.ref<!a>
      %oab = simulation.ref.load %s1 : !simulation.ref<!a> -> !a
      simulation.class.virtual_call %oab[@A_get] slot 0 signature_id 7() : (!a) -> ()
      %s2 = simulation.context.storage %c[2] : !simulation.ref<!la>
      %ls = simulation.ref.load %s2 : !simulation.ref<!la> -> !la
      %oe = simulation.container.read %ls, %z : (!la, i64) -> !a
      simulation.class.virtual_call %oe[@A_get] slot 0 signature_id 7() : (!a) -> ()
      simulation.return
    }
  }
}
