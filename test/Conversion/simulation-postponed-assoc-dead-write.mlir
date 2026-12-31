// RUN: talos-opt %s --talos-sim-private-argument-copies --split-input-file --verify-diagnostics | FileCheck %s

// 4.4.2.9, 7.8.7. A dead or conditional write to a module associative array
// must not disable the private copy for a read-only element reference in the
// same function. The explicit write stays on design storage with its check.
!ctx = !simulation.context
!assoc = !simulation.assoc_array<i32, i32, true, false>
module {
  simulation.design @dead_write_same_func {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !assoc design hierarchy "top.a"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.get"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"

    // CHECK-LABEL: simulation.design @dead_write_same_func
    // CHECK-LABEL: simulation.func private @get.__private(
    // CHECK-SAME: %[[PRIV:[^ :]+]]: !simulation.ref<!simulation.assoc_array<i32, i32, true, false>>
    // CHECK: %[[DESIGN:.+]] = simulation.context.storage %{{.+}}[0]
    // CHECK: cf.cond_br %{{.+}}, ^bb1, ^bb2
    // CHECK: ^bb1:
    // CHECK: %[[DVAL:.+]] = simulation.ref.load %[[DESIGN]]
    // CHECK: simulation.check_postponed {{.*}}changes 'top.a' during $strobe
    // CHECK-NEXT: simulation.assoc.write %[[DVAL]]
    // CHECK: ^bb2:
    // CHECK: %[[PVAL:.+]] = simulation.ref.load %[[PRIV]]
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.assoc.write %[[PVAL]]
    simulation.func private @get(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                 %bad: i1 {simulation.capture_kind = 1 : i32}) -> i32
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %c0 = arith.constant 0 : i32
      %c1 = arith.constant 1 : i32
      %c7 = arith.constant 7 : i32
      %a = simulation.context.storage %ctx[0] : !simulation.ref<!assoc>
      cf.cond_br %bad, ^write, ^read
    ^write:
      %d = simulation.ref.load %a : !simulation.ref<!assoc> -> !assoc
      simulation.assoc.write %d, %c1, %c1 : (!assoc, i32, i32) -> ()
      cf.br ^read
    ^read:
      %arr = simulation.ref.load %a : !simulation.ref<!assoc> -> !assoc
      %owner = simulation.argument_ref.from_ref %a : !simulation.ref<!assoc> -> !simulation.argument_ref<!assoc>
      %path = simulation.reference_path.assoc %ctx, %arr[%c7] watching %owner : (!ctx, !assoc, i32, !simulation.argument_ref<!assoc>) -> !simulation.reference_path<i32>
      %entry = simulation.argument_ref.from_path %path : !simulation.reference_path<i32> -> !simulation.argument_ref<i32>
      simulation.argument_ref.store %c0 to %entry {simulation.makes_referenced_element} : i32, !simulation.argument_ref<i32>
      %v = simulation.argument_ref.load %entry : !simulation.argument_ref<i32> -> i32
      simulation.return %v : i32
    }

    // CHECK-LABEL: simulation.func @strobe(
    // CHECK: %[[COPY:.+]] = simulation.ref.alloc
    // CHECK: simulation.call @get.__private(%{{.+}}, %{{.+}}, %[[COPY]])
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                            %bad: i1 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %v = simulation.call @get(%ctx, %bad) : (!ctx, i1) -> i32
      simulation.return
    }
  }
}

// -----

// A single shared load feeding both a conditional write and a read-only
// element reference splits so only the reference uses the private copy.
!ctx = !simulation.context
!us = !simulation.unpacked_struct<[
  #simulation.field<name = "x", type = !simulation.logic<160>, ordinal = 0, packedOffset = 0>]>
!assoc = !simulation.assoc_array<i32, !us, true, false>
module {
  simulation.design @shared_load_mixed {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !assoc design hierarchy "top.m"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.get"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"

    // CHECK-LABEL: simulation.design @shared_load_mixed
    // CHECK-LABEL: simulation.func private @get.__private(
    // CHECK-SAME: %[[PRIV:[^ :]+]]: !simulation.ref<!simulation.assoc_array<i32, !simulation.unpacked_struct
    // CHECK: %[[DESIGN:.+]] = simulation.context.storage %{{.+}}[0]
    // CHECK: %[[DVAL:.+]] = simulation.ref.load %[[DESIGN]]
    // CHECK: %[[PVAL:.+]] = simulation.ref.load %[[PRIV]]
    // CHECK: ^bb1:
    // CHECK: simulation.check_postponed {{.*}}changes 'top.m' during $strobe
    // CHECK-NEXT: simulation.assoc.write %[[DVAL]]
    // CHECK: ^bb2:
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.assoc.write %[[PVAL]]
    simulation.func private @get(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                 %bad: i1 {simulation.capture_kind = 1 : i32},
                                 %val: !us {simulation.capture_kind = 1 : i32}) -> !us
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %c1 = arith.constant 1 : i32
      %c7 = arith.constant 7 : i32
      %m = simulation.context.storage %ctx[0] : !simulation.ref<!assoc>
      %shared = simulation.ref.load %m : !simulation.ref<!assoc> -> !assoc
      cf.cond_br %bad, ^write, ^read
    ^write:
      simulation.assoc.write %shared, %c1, %val : (!assoc, i32, !us) -> ()
      cf.br ^read
    ^read:
      %owner = simulation.argument_ref.from_ref %m : !simulation.ref<!assoc> -> !simulation.argument_ref<!assoc>
      %path = simulation.reference_path.assoc %ctx, %shared[%c7] watching %owner : (!ctx, !assoc, i32, !simulation.argument_ref<!assoc>) -> !simulation.reference_path<!us>
      %entry = simulation.argument_ref.from_path %path : !simulation.reference_path<!us> -> !simulation.argument_ref<!us>
      simulation.argument_ref.store %val to %entry {simulation.makes_referenced_element} : !us, !simulation.argument_ref<!us>
      %v = simulation.argument_ref.load %entry : !simulation.argument_ref<!us> -> !us
      simulation.return %v : !us
    }

    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                            %bad: i1 {simulation.capture_kind = 1 : i32},
                            %val: !us {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %v = simulation.call @get(%ctx, %bad, %val) : (!ctx, i1, !us) -> !us
      simulation.return
    }
  }
}

// -----

// An explicit write in another virtual override does not disable the private
// copy for the read-only override.
!ctx = !simulation.context
!assoc = !simulation.assoc_array<i32, !simulation.logic<96>, true, false>
module {
  simulation.design @virtual_override_dead_write {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !assoc design hierarchy "top.a"
    simulation.class.decl @A id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.decl @B id 2 extends @A <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.code_unit.decl 1 in 0 function hierarchy "A::get"
    simulation.code_unit.decl 2 in 0 function hierarchy "B::get"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.strobe"
    simulation.class.method @A_get of @A slot 0 signature_id 9 implemented_by @a_get : (!ctx, !simulation.class_handle<@A>, !simulation.logic<96>) -> !simulation.logic<96> <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.class.method @B_get of @B slot 0 signature_id 9 implemented_by @b_get : (!ctx, !simulation.class_handle<@B>, !simulation.logic<96>) -> !simulation.logic<96> <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>

    // CHECK-LABEL: simulation.design @virtual_override_dead_write
    // CHECK-LABEL: simulation.func private @a_get.__private(
    // CHECK-SAME: %[[APRIV:[^ :]+]]: !simulation.ref<!simulation.assoc_array<i32, !simulation.logic<96>, true, false>>
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.assoc.write
    simulation.func private @a_get(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                   %this: !simulation.class_handle<@A> {simulation.capture_kind = 1 : i32},
                                   %z: !simulation.logic<96> {simulation.capture_kind = 1 : i32}) -> !simulation.logic<96>
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %c7 = arith.constant 7 : i32
      %a = simulation.context.storage %ctx[0] : !simulation.ref<!assoc>
      %arr = simulation.ref.load %a : !simulation.ref<!assoc> -> !assoc
      %owner = simulation.argument_ref.from_ref %a : !simulation.ref<!assoc> -> !simulation.argument_ref<!assoc>
      %path = simulation.reference_path.assoc %ctx, %arr[%c7] watching %owner : (!ctx, !assoc, i32, !simulation.argument_ref<!assoc>) -> !simulation.reference_path<!simulation.logic<96>>
      %entry = simulation.argument_ref.from_path %path : !simulation.reference_path<!simulation.logic<96>> -> !simulation.argument_ref<!simulation.logic<96>>
      simulation.argument_ref.store %z to %entry {simulation.makes_referenced_element} : !simulation.logic<96>, !simulation.argument_ref<!simulation.logic<96>>
      %v = simulation.argument_ref.load %entry : !simulation.argument_ref<!simulation.logic<96>> -> !simulation.logic<96>
      simulation.return %v : !simulation.logic<96>
    }

    // CHECK-LABEL: simulation.func private @b_get.__private(
    // CHECK-SAME: %{{[^:]+}}: !simulation.logic<96> {{.*}}) -> !simulation.logic<96>
    // CHECK: simulation.context.storage %{{.+}}[0]
    // CHECK: simulation.check_postponed {{.*}}changes 'top.a' during $strobe
    // CHECK-NEXT: simulation.assoc.write
    simulation.func private @b_get(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                   %this: !simulation.class_handle<@B> {simulation.capture_kind = 1 : i32},
                                   %one: !simulation.logic<96> {simulation.capture_kind = 1 : i32}) -> !simulation.logic<96>
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %c1 = arith.constant 1 : i32
      %a = simulation.context.storage %ctx[0] : !simulation.ref<!assoc>
      %arr = simulation.ref.load %a : !simulation.ref<!assoc> -> !assoc
      simulation.assoc.write %arr, %c1, %one : (!assoc, i32, !simulation.logic<96>) -> ()
      simulation.return %one : !simulation.logic<96>
    }

    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                            %o: !simulation.class_handle<@A> {simulation.capture_kind = 1 : i32},
                            %z: !simulation.logic<96> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %v = simulation.class.virtual_call %o[@A_get] slot 0 signature_id 9(%z) : (!simulation.class_handle<@A>, !simulation.logic<96>) -> !simulation.logic<96>
      simulation.return
    }
  }
}

// -----

// A reference that is itself written through must not receive a private copy.
!ctx = !simulation.context
!assoc = !simulation.assoc_array<i32, i32, true, false>
module {
  simulation.design @mutated_ref_stays_rejected {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !assoc design hierarchy "top.a"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.bump"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.get"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.strobe"

    simulation.func private @bump(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                  %v: !simulation.argument_ref<i32> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.hierarchical_name = "top.bump"} {
      %c1 = arith.constant 1 : i32
      // expected-error @below {{function 'bump' changes 'top.a' during $strobe}}
      simulation.argument_ref.store %c1 to %v : i32, !simulation.argument_ref<i32>
      simulation.return
    }

    simulation.func private @get(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}>
        attributes {simulation.hierarchical_name = "top.get"} {
      %c0 = arith.constant 0 : i32
      %c7 = arith.constant 7 : i32
      %a = simulation.context.storage %ctx[0] : !simulation.ref<!assoc>
      %arr = simulation.ref.load %a : !simulation.ref<!assoc> -> !assoc
      %owner = simulation.argument_ref.from_ref %a : !simulation.ref<!assoc> -> !simulation.argument_ref<!assoc>
      %path = simulation.reference_path.assoc %ctx, %arr[%c7] watching %owner : (!ctx, !assoc, i32, !simulation.argument_ref<!assoc>) -> !simulation.reference_path<i32>
      %entry = simulation.argument_ref.from_path %path : !simulation.reference_path<i32> -> !simulation.argument_ref<i32>
      // expected-error @below {{function 'get' changes 'top.a' during $strobe}}
      simulation.argument_ref.store %c0 to %entry {simulation.makes_referenced_element} : i32, !simulation.argument_ref<i32>
      simulation.call @bump(%ctx, %entry) : (!ctx, !simulation.argument_ref<i32>) -> ()
      simulation.return
    }

    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      simulation.call @get(%ctx) : (!ctx) -> ()
      simulation.return
    }
  }
}
