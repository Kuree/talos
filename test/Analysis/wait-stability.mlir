// RUN: talos-opt %s --test-talos-wait-stability -o /dev/null 2>&1 | FileCheck %s

!v = !simulation.virtual_interface<"Bus", "">
!r = !simulation.ref<!v>
!a = !simulation.argument_ref<!v>
!obj = !simulation.class_handle<@C>
!m = !simulation.managed_ref<!v, @C>
module {
  simulation.design @links {
    simulation.scope.decl 0
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @field of @C at 0 : !v <{is_static = false, is_weak = false}>
    simulation.storage.decl 0 in 0 : !v design
    simulation.storage.decl 1 in 0 : !v design
    simulation.storage.decl 2 in 0 : !v design
    simulation.code_unit.decl 1 in 0 initial hierarchy "setup"
    simulation.code_unit.decl 2 in 0 function hierarchy "set"
    simulation.code_unit.decl 3 in 0 initial hierarchy "peer"
    simulation.code_unit.decl 4 in 0 task hierarchy "enable"

    simulation.func @setup(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !r
      %y = simulation.context.storage %ctx[1] : !r
      %z = simulation.context.storage %ctx[2] : !r
      %n = simulation.virtual_interface.null : !v
      %b = arith.constant true
      cf.cond_br %b, ^then, ^join
    ^then:
      simulation.ref.store %n to %x : !v, !r
      cf.br ^join
    ^join:
      // A deferred assignment can run after the wait begins (10.4.2).
      simulation.nba.enqueue %n to %y : (!v, !r) -> ()
      %obj = simulation.class.alloc %ctx : !simulation.context -> !obj
      %f = simulation.class.field_ref %obj[@field] : !obj -> !m
      %p = simulation.argument_ref.from_managed %f : !m -> !a
      simulation.call @set(%ctx, %p) : (!simulation.context, !a) -> ()
      // CHECK: @setup stable
      %l = simulation.managed.load %f : !m -> !v
      %a = simulation.virtual_interface.scope %l : !v
      // CHECK-NEXT: @setup stable
      %i = simulation.ref.load %x : !r -> !v
      %d = simulation.virtual_interface.scope %i : !v
      // CHECK-NEXT: @setup unknown
      %j = simulation.ref.load %y : !r -> !v
      %e = simulation.virtual_interface.scope %j : !v
      simulation.task.call @enable(%ctx) arguments 1 to ^out : !simulation.context
    ^out:
      // Output copy after a suspending enable (13.5).
      simulation.ref.store %n to %z : !v, !r
      // CHECK-NEXT: @setup unknown
      %k = simulation.ref.load %z : !r -> !v
      %g = simulation.virtual_interface.scope %k : !v
      simulation.return
    }
    simulation.func private @set(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !a {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %n = simulation.virtual_interface.null : !v
      simulation.argument_ref.store %n to %a : !v, !a
      simulation.return
    }
    simulation.func @peer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      // CHECK-NEXT: @peer unknown
      %x = simulation.context.storage %ctx[0] : !r
      %i = simulation.ref.load %x : !r -> !v
      %d = simulation.virtual_interface.scope %i : !v
      simulation.return
    }
    simulation.func private @enable(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 4 : i64}> {
      %t = simulation.time.constant 1
      simulation.suspend.delay %t to ^done
    ^done:
      simulation.return
    }
  }
}
