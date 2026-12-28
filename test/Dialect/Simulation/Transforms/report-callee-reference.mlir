// RUN: talos-opt %s --talos-sim-report-callee-reads | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3, 13.5.2. Only the reporting copy watches
// the property. The function that loads the argument has no field reference.
!ctx = !simulation.context
!obj = !simulation.class_handle<@C>
!field = !simulation.managed_ref<i32, @C>
!arg = !simulation.argument_ref<i32>

module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @v of @C at 0 : i32 <{is_static = false, is_weak = false}>
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.start"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.outer"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.inner"

    simulation.func @start(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %o = simulation.class.alloc %ctx : !ctx -> !obj
      %v = simulation.call @outer(%ctx, %o) {simulation.reports_callee_reads} : (!ctx, !obj) -> i32
      simulation.return
    }
    simulation.func private @outer(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %o: !obj {simulation.capture_kind = 1 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %v = simulation.class.field_ref %o[@v] : !obj -> !field
      %a = simulation.argument_ref.from_managed %v : !field -> !arg
      %r = simulation.call @inner(%ctx, %a) : (!ctx, !arg) -> i32
      simulation.return %r : i32
    }
    simulation.func private @inner(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %a: !arg {simulation.capture_kind = 1 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.argument_ref.load %a : !arg -> i32
      simulation.return %x : i32
    }
  }
}

// CHECK-LABEL: simulation.func private @outer(
// CHECK-NOT: simulation.managed.watch
// CHECK-LABEL: simulation.func private @outer.__talos_reports_reads
// CHECK: %[[V:.*]] = simulation.class.field_ref
// CHECK-NEXT: %[[W:.*]] = simulation.managed.watch field %[[V]]
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[W]]
// CHECK-NEXT: %[[REF:.*]] = simulation.argument_ref.from_managed %[[V]]
// CHECK-NEXT: simulation.call @inner.__talos_reports_reads{{.*}}(%arg0, %[[REF]])
