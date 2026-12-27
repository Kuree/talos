// RUN: talos-opt %s --test-talos-wait-stability -o /dev/null 2>&1 | FileCheck %s

!v = !simulation.virtual_interface<"Bus", "">
!r = !simulation.ref<!v>
!obj = !simulation.class_handle<@C>
!m = !simulation.managed_ref<!v, @C>
!a = !simulation.argument_ref<!v>
!p = !simulation.process
module {
  simulation.design @order {
    simulation.scope.decl 0
    simulation.scope.decl 1 parent 0 interface "Bus"
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @field of @C at 0 : !v <{is_static = false, is_weak = false}>
    simulation.class.field @again of @C at 1 : !v <{is_static = false, is_weak = false}>
    simulation.storage.decl 0 in 0 : !v design
    simulation.storage.decl 1 in 0 : !v design
    simulation.storage.decl 2 in 0 : !v design
    simulation.code_unit.decl 1 in 0 initial hierarchy "start"
    simulation.code_unit.decl 2 in 0 fork hierarchy "setup"
    simulation.code_unit.decl 3 in 0 fork hierarchy "escape"
    simulation.code_unit.decl 4 in 0 fork hierarchy "run"
    simulation.code_unit.decl 5 in 0 initial hierarchy "other"
    simulation.code_unit.decl 6 in 0 function hierarchy "put"

    simulation.func @start(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %child = simulation.spawn @setup(%ctx) : !simulation.context -> !p
      simulation.suspend.join all %child processes 1 to ^next : !p
    ^next:
      %run = simulation.spawn @run(%ctx) : !simulation.context -> !p
      %late = simulation.context.storage %ctx[2] : !r
      %t = simulation.time.constant 1
      simulation.suspend.delay %t to ^late
    ^late:
      %n = simulation.virtual_interface.null : !v
      simulation.ref.store %n to %late : !v, !r
      simulation.return
    }
    simulation.func private @setup(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 13 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !r
      %n = simulation.virtual_interface.bind 1 : !v
      simulation.ref.store %n to %x : !v, !r
      %obj = simulation.class.alloc %ctx : !simulation.context -> !obj
      %f = simulation.class.field_ref %obj[@field] : !obj -> !m
      %ref = simulation.argument_ref.from_managed %f : !m -> !a
      simulation.call @put(%ctx, %ref) : (!simulation.context, !a) -> ()
      %child = simulation.spawn @escape(%ctx) : !simulation.context -> !p
      %g = simulation.class.field_ref %obj[@again] : !obj -> !m
      %t = simulation.time.constant 1
      %null = simulation.virtual_interface.null : !v
      %yes = arith.constant true
      %no = arith.constant false
      cf.br ^loop(%n, %yes : !v, i1)
    ^loop(%value: !v, %first: i1):
      simulation.managed.store %value to %g : !v, !m
      cf.cond_br %first, ^delay, ^end
    ^delay:
      simulation.suspend.delay %t to ^loop(%null, %no : !v, i1)
    ^end:
      simulation.return
    }
    simulation.func private @escape(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 13 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.context.storage %ctx[1] : !r
      %n = simulation.virtual_interface.null : !v
      simulation.ref.store %n to %x : !v, !r
      simulation.return
    }
    simulation.func private @run(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 13 : i32, code_unit_id = 4 : i64}> {
      %x = simulation.context.storage %ctx[0] : !r
      %y = simulation.context.storage %ctx[1] : !r
      %z = simulation.context.storage %ctx[2] : !r
      // The join waits for setup. Its detached child may still run.
      // CHECK: @run stable
      // CHECK-NEXT: @run unknown
      // CHECK-NEXT: @run unknown
      %a = simulation.ref.load %x : !r -> !v
      %i = simulation.virtual_interface.scope %a : !v
      %b = simulation.ref.load %y : !r -> !v
      %j = simulation.virtual_interface.scope %b : !v
      %c = simulation.ref.load %z : !r -> !v
      %k = simulation.virtual_interface.scope %c : !v
      simulation.return
    }
    simulation.func @other(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %obj: !obj {simulation.capture_kind = 1 : i32}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      // A successful selection of a default-null field proves that the
      // only possible installation has happened, even in a peer initial.
      // One store in a loop is not a single installation.
      // CHECK-NEXT: @other stable
      // CHECK-NEXT: @other unknown
      %f = simulation.class.field_ref %obj[@field] : !obj -> !m
      %v = simulation.managed.load %f : !m -> !v
      %s = simulation.virtual_interface.scope %v : !v
      %g = simulation.class.field_ref %obj[@again] : !obj -> !m
      %w = simulation.managed.load %g : !m -> !v
      %r = simulation.virtual_interface.scope %w : !v
      simulation.return
    }
    simulation.func private @put(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %ref: !a {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %n = simulation.virtual_interface.bind 1 : !v
      simulation.argument_ref.store %n to %ref : !v, !a
      simulation.return
    }
  }
}
