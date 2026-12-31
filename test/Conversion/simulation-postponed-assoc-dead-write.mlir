// RUN: talos-opt %s --talos-sim-private-argument-copies --split-input-file --verify-diagnostics | FileCheck %s

// 4.4.2.9, 7.8.7: a dead/conditional write to a module associative array (same
// function, shared load, or sibling virtual override) must not disable the
// private copy for a read-only element reference; explicit writes keep design
// storage and postponed checks.

!c = !simulation.context
!a32 = !simulation.assoc_array<i32, i32, true, false>
!ra32 = !simulation.ref<!a32>
!aa32 = !simulation.argument_ref<!a32>
!ar32 = !simulation.argument_ref<i32>
!rp32 = !simulation.reference_path<i32>
!us = !simulation.unpacked_struct<[#simulation.field<name = "x", type = !simulation.logic<160>, ordinal = 0, packedOffset = 0>]>
!aus = !simulation.assoc_array<i32, !us, true, false>
!raus = !simulation.ref<!aus>
!aaus = !simulation.argument_ref<!aus>
!arus = !simulation.argument_ref<!us>
!rpus = !simulation.reference_path<!us>
!l96 = !simulation.logic<96>
!a96 = !simulation.assoc_array<i32, !l96, true, false>
!ra96 = !simulation.ref<!a96>
!aa96 = !simulation.argument_ref<!a96>
!ar96 = !simulation.argument_ref<!l96>
!rp96 = !simulation.reference_path<!l96>
!A = !simulation.class_handle<@A>
!B = !simulation.class_handle<@B>

simulation.design @dead_write_same_func {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !a32 design hierarchy "top.a"
  simulation.code_unit.decl 1 in 0 function hierarchy "get"
  simulation.code_unit.decl 2 in 0 initial hierarchy "strobe"
  // CHECK-LABEL: simulation.design @dead_write_same_func
  // CHECK-LABEL: simulation.func private @get.__private(
  // CHECK-SAME: %[[PRIV:[^ :]+]]: !simulation.ref<!simulation.assoc_array<i32, i32, true, false>>
  // CHECK: %[[DES:.+]] = simulation.context.storage %{{.+}}[0]
  // CHECK: cf.cond_br %{{.+}}, ^bb1, ^bb2
  // CHECK: ^bb1:
  // CHECK: %[[DVAL:.+]] = simulation.ref.load %[[DES]]
  // CHECK: simulation.check_postponed {{.*}}changes 'top.a' during $strobe
  // CHECK-NEXT: simulation.assoc.write %[[DVAL]]
  // CHECK: ^bb2:
  // CHECK: %[[PVAL:.+]] = simulation.ref.load %[[PRIV]]
  // CHECK-NOT: simulation.check_postponed
  // CHECK: simulation.assoc.write %[[PVAL]]
  simulation.func private @get(%c: !c {simulation.capture_kind = 0 : i32}, %bad: i1 {simulation.capture_kind = 1 : i32}) -> i32 <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %c0 = arith.constant 0 : i32
    %c1 = arith.constant 1 : i32
    %c7 = arith.constant 7 : i32
    %a = simulation.context.storage %c[0] : !ra32
    cf.cond_br %bad, ^w, ^r
  ^w:
    %d = simulation.ref.load %a : !ra32 -> !a32
    simulation.assoc.write %d, %c1, %c1 : (!a32, i32, i32) -> ()
    cf.br ^r
  ^r:
    %arr = simulation.ref.load %a : !ra32 -> !a32
    %own = simulation.argument_ref.from_ref %a : !ra32 -> !aa32
    %p = simulation.reference_path.assoc %c, %arr[%c7] watching %own : (!c, !a32, i32, !aa32) -> !rp32
    %e = simulation.argument_ref.from_path %p : !rp32 -> !ar32
    simulation.argument_ref.store %c0 to %e {simulation.makes_referenced_element} : i32, !ar32
    %v = simulation.argument_ref.load %e : !ar32 -> i32
    simulation.return %v : i32
  }
  // CHECK-LABEL: simulation.func @strobe(
  // CHECK: %[[COPY:.+]] = simulation.ref.alloc
  // CHECK: simulation.call @get.__private(%{{.+}}, %{{.+}}, %[[COPY]])
  simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}, %bad: i1 {simulation.capture_kind = 1 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
    %v = simulation.call @get(%c, %bad) : (!c, i1) -> i32
    simulation.return
  }
}

// Shared load splits so only the element reference uses the private copy.
simulation.design @shared_load_mixed {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !aus design hierarchy "top.m"
  simulation.code_unit.decl 1 in 0 function hierarchy "get"
  simulation.code_unit.decl 2 in 0 initial hierarchy "strobe"
  // CHECK-LABEL: simulation.design @shared_load_mixed
  // CHECK-LABEL: simulation.func private @get.__private(
  // CHECK-SAME: %[[PRIV:[^ :]+]]: !simulation.ref<!simulation.assoc_array<i32, !simulation.unpacked_struct
  // CHECK: %[[DES:.+]] = simulation.context.storage %{{.+}}[0]
  // CHECK: %[[DVAL:.+]] = simulation.ref.load %[[DES]]
  // CHECK: %[[PVAL:.+]] = simulation.ref.load %[[PRIV]]
  // CHECK: ^bb1:
  // CHECK: simulation.check_postponed {{.*}}changes 'top.m' during $strobe
  // CHECK-NEXT: simulation.assoc.write %[[DVAL]]
  // CHECK: ^bb2:
  // CHECK-NOT: simulation.check_postponed
  // CHECK: simulation.assoc.write %[[PVAL]]
  simulation.func private @get(%c: !c {simulation.capture_kind = 0 : i32}, %bad: i1 {simulation.capture_kind = 1 : i32}, %val: !us {simulation.capture_kind = 1 : i32}) -> !us <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %c1 = arith.constant 1 : i32
    %c7 = arith.constant 7 : i32
    %m = simulation.context.storage %c[0] : !raus
    %sh = simulation.ref.load %m : !raus -> !aus
    cf.cond_br %bad, ^w, ^r
  ^w:
    simulation.assoc.write %sh, %c1, %val : (!aus, i32, !us) -> ()
    cf.br ^r
  ^r:
    %own = simulation.argument_ref.from_ref %m : !raus -> !aaus
    %p = simulation.reference_path.assoc %c, %sh[%c7] watching %own : (!c, !aus, i32, !aaus) -> !rpus
    %e = simulation.argument_ref.from_path %p : !rpus -> !arus
    simulation.argument_ref.store %val to %e {simulation.makes_referenced_element} : !us, !arus
    %v = simulation.argument_ref.load %e : !arus -> !us
    simulation.return %v : !us
  }
  simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}, %bad: i1 {simulation.capture_kind = 1 : i32}, %val: !us {simulation.capture_kind = 1 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
    %v = simulation.call @get(%c, %bad, %val) : (!c, i1, !us) -> !us
    simulation.return
  }
}

// Explicit write in a sibling virtual override keeps the read-only override private.
simulation.design @virtual_override_dead_write {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !a96 design hierarchy "top.a"
  simulation.class.decl @A id 1 <{is_abstract = false, is_final = false, is_interface = false}>
  simulation.class.decl @B id 2 extends @A <{is_abstract = false, is_final = false, is_interface = false}>
  simulation.code_unit.decl 1 in 0 function hierarchy "A::get"
  simulation.code_unit.decl 2 in 0 function hierarchy "B::get"
  simulation.code_unit.decl 3 in 0 initial hierarchy "strobe"
  simulation.class.method @A_get of @A slot 0 signature_id 9 implemented_by @a_get : (!c, !A, !l96) -> !l96 <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
  simulation.class.method @B_get of @B slot 0 signature_id 9 implemented_by @b_get : (!c, !B, !l96) -> !l96 <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
  // CHECK-LABEL: simulation.design @virtual_override_dead_write
  // CHECK-LABEL: simulation.func private @a_get.__private(
  // CHECK-SAME: %[[AP:[^ :]+]]: !simulation.ref<!simulation.assoc_array<i32, !simulation.logic<96>, true, false>>
  // CHECK-NOT: simulation.check_postponed
  // CHECK: simulation.assoc.write
  simulation.func private @a_get(%c: !c {simulation.capture_kind = 0 : i32}, %this: !A {simulation.capture_kind = 1 : i32}, %z: !l96 {simulation.capture_kind = 1 : i32}) -> !l96 <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %c7 = arith.constant 7 : i32
    %a = simulation.context.storage %c[0] : !ra96
    %arr = simulation.ref.load %a : !ra96 -> !a96
    %own = simulation.argument_ref.from_ref %a : !ra96 -> !aa96
    %p = simulation.reference_path.assoc %c, %arr[%c7] watching %own : (!c, !a96, i32, !aa96) -> !rp96
    %e = simulation.argument_ref.from_path %p : !rp96 -> !ar96
    simulation.argument_ref.store %z to %e {simulation.makes_referenced_element} : !l96, !ar96
    %v = simulation.argument_ref.load %e : !ar96 -> !l96
    simulation.return %v : !l96
  }
  // CHECK-LABEL: simulation.func private @b_get.__private(
  // CHECK-SAME: %{{[^:]+}}: !simulation.logic<96> {{.*}}) -> !simulation.logic<96>
  // CHECK: simulation.context.storage %{{.+}}[0]
  // CHECK: simulation.check_postponed {{.*}}changes 'top.a' during $strobe
  // CHECK-NEXT: simulation.assoc.write
  simulation.func private @b_get(%c: !c {simulation.capture_kind = 0 : i32}, %this: !B {simulation.capture_kind = 1 : i32}, %one: !l96 {simulation.capture_kind = 1 : i32}) -> !l96 <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
    %c1 = arith.constant 1 : i32
    %a = simulation.context.storage %c[0] : !ra96
    %arr = simulation.ref.load %a : !ra96 -> !a96
    simulation.assoc.write %arr, %c1, %one : (!a96, i32, !l96) -> ()
    simulation.return %one : !l96
  }
  simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}, %o: !A {simulation.capture_kind = 1 : i32}, %z: !l96 {simulation.capture_kind = 1 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
    %v = simulation.class.virtual_call %o[@A_get] slot 0 signature_id 9(%z) : (!A, !l96) -> !l96
    simulation.return
  }
}

// -----

// Negative case: a reference written through must not receive a private copy.
!c = !simulation.context
!a32 = !simulation.assoc_array<i32, i32, true, false>
!ra32 = !simulation.ref<!a32>
!aa32 = !simulation.argument_ref<!a32>
!ar32 = !simulation.argument_ref<i32>
!rp32 = !simulation.reference_path<i32>

simulation.design @mutated_ref_stays_rejected {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !a32 design hierarchy "top.a"
  simulation.code_unit.decl 1 in 0 function hierarchy "bump"
  simulation.code_unit.decl 2 in 0 function hierarchy "get"
  simulation.code_unit.decl 3 in 0 initial hierarchy "strobe"
  simulation.func private @bump(%c: !c {simulation.capture_kind = 0 : i32}, %v: !ar32 {simulation.capture_kind = 1 : i32}) <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> attributes {simulation.hierarchical_name = "top.bump"} {
    %c1 = arith.constant 1 : i32
    // expected-error @below {{function 'bump' changes 'top.a' during $strobe}}
    simulation.argument_ref.store %c1 to %v : i32, !ar32
    simulation.return
  }
  simulation.func private @get(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> attributes {simulation.hierarchical_name = "top.get"} {
    %c0 = arith.constant 0 : i32
    %c7 = arith.constant 7 : i32
    %a = simulation.context.storage %c[0] : !ra32
    %arr = simulation.ref.load %a : !ra32 -> !a32
    %own = simulation.argument_ref.from_ref %a : !ra32 -> !aa32
    %p = simulation.reference_path.assoc %c, %arr[%c7] watching %own : (!c, !a32, i32, !aa32) -> !rp32
    %e = simulation.argument_ref.from_path %p : !rp32 -> !ar32
    // expected-error @below {{function 'get' changes 'top.a' during $strobe}}
    simulation.argument_ref.store %c0 to %e {simulation.makes_referenced_element} : i32, !ar32
    simulation.call @bump(%c, %e) : (!c, !ar32) -> ()
    simulation.return
  }
  simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
    simulation.call @get(%c) : (!c) -> ()
    simulation.return
  }
}
