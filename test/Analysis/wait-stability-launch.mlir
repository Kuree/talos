// RUN: talos-opt %s --test-talos-wait-stability -o /dev/null 2>&1 | FileCheck %s

!v = !simulation.virtual_interface<"bus", "">
!r = !simulation.ref<!v>
!a = !simulation.argument_ref<!v>
!base = !simulation.class_handle<@Base>
!impl = !simulation.class_handle<@Impl>
module {
  simulation.design @launch {
    simulation.scope.decl 0
    simulation.class.decl @Base id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.decl @Impl id 2 extends @Base <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.method @baseSet of @Base slot 0 signature_id 7 implemented_by @noop : (!simulation.context, !base) -> () <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.class.method @implSet of @Impl slot 0 signature_id 7 implemented_by @write : (!simulation.context, !impl) -> () <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.storage.decl 0 in 0 : !v design
    simulation.storage.decl 1 in 0 : !v design
    simulation.code_unit.decl 1 in 0 initial hierarchy "start"
    simulation.code_unit.decl 2 in 0 function hierarchy "noop"
    simulation.code_unit.decl 3 in 0 function hierarchy "write"
    simulation.code_unit.decl 4 in 0 function hierarchy "launch"
    simulation.code_unit.decl 5 in 0 fork hierarchy "child"

    simulation.func @start(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !r
      %y = simulation.context.storage %ctx[1] : !r
      %n = simulation.virtual_interface.null : !v
      %local = simulation.ref.alloc %n : !v -> !r
      %ref = simulation.argument_ref.from_ref %local : !r -> !a
      simulation.call @launch(%ctx, %ref) : (!simulation.context, !a) -> ()
      simulation.ref.store %n to %y : !v, !r
      // The child can change the local through the forwarded ref (13.5.2).
      // CHECK: @start unknown
      %l = simulation.ref.load %local : !r -> !v
      %a = simulation.virtual_interface.scope %l : !v
      // The virtual call also reaches the derived class writer (8.20).
      // CHECK-NEXT: @start unknown
      %i = simulation.ref.load %x : !r -> !v
      %d = simulation.virtual_interface.scope %i : !v
      // Setup ended inside launch (9.3.2).
      // CHECK-NEXT: @start unknown
      %j = simulation.ref.load %y : !r -> !v
      %e = simulation.virtual_interface.scope %j : !v
      simulation.return
    }
    simulation.func private @noop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %obj: !base {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      simulation.return
    }
    simulation.func private @write(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %obj: !impl {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.context.storage %ctx[0] : !r
      %n = simulation.virtual_interface.null : !v
      simulation.ref.store %n to %x : !v, !r
      simulation.return
    }
    simulation.func private @launch(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !a {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %p = simulation.spawn @child(%ctx, %a) : !simulation.context, !a -> !simulation.process
      simulation.return
    }
    simulation.func private @child(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !a {simulation.capture_kind = 1 : i32}) <{entry_kind = 13 : i32, code_unit_id = 5 : i64}> {
      %n = simulation.virtual_interface.null : !v
      simulation.argument_ref.store %n to %a : !v, !a
      %obj = simulation.class.null : !base
      simulation.class.virtual_call %obj[@baseSet] slot 0 signature_id 7() : (!base) -> ()
      simulation.return
    }
  }
}
