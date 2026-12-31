// RUN: talos-opt %s --talos-sim-private-argument-copies | FileCheck %s

// 4.4.2.9. A property store outside the report pays no check even when
// the same virtual method is used in the report. The method in the
// dispatch table remains the original.
!ctx = !simulation.context
!h = !simulation.class_handle<@A>
!x = !simulation.managed_ref<i32, @A>
module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "A::bump"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.work"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.report"
    simulation.class.decl @A id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @x of @A at 0 : i32 <{debug_name = "x", is_static = false, is_weak = false}>
    // CHECK-LABEL: simulation.func private @bump(
    // CHECK-NOT: simulation.check_postponed
    // CHECK: simulation.managed.store
    // CHECK-LABEL: simulation.func private @bump.__private(
    // CHECK: simulation.check_postponed
    // CHECK-NEXT: simulation.managed.store
    simulation.func private @bump(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                  %o: !h {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %one = arith.constant 1 : i32
      %r = simulation.class.field_ref %o[@x] : !h -> !x
      simulation.managed.store %one to %r : i32, !x
      simulation.return
    }
    // CHECK: simulation.class.method @m {{.*}} implemented_by @bump :
    simulation.class.method @m of @A slot 0 signature_id 7 implemented_by @bump : (!ctx, !h) -> () <{debug_name = "bump", is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    // CHECK-LABEL: simulation.func @work(
    // CHECK: simulation.class.virtual_call
    simulation.func @work(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                          %o: !h {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      simulation.class.virtual_call %o[@m] slot 0 signature_id 7() : (!h) -> ()
      simulation.return
    }
    // CHECK-LABEL: simulation.func @report(
    // CHECK: simulation.class.direct_call @bump.__private
    simulation.func @report(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                            %o: !h {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      simulation.class.virtual_call %o[@m] slot 0 signature_id 7() : (!h) -> ()
      simulation.return
    }
  }
}
