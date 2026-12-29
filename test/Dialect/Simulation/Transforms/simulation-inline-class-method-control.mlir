// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-inline{opt-level=0}))' | FileCheck %s

// IEEE 1800-2023 9.6.2, 9.7: mandatory nonlocal-exit and process-control
// inlining handles class methods carrying lowering-only method markers
// (this_argument, void_function) while preserving class_method on retained
// declarations, keeps callable copies for observers, and drops dead
// nonlocal_exit markers in uncalled private method declarations.
module {
  simulation.design @class_method_control {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : !simulation.process design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.method @C_ck of @C implemented_by @ck :
        (!simulation.context, !simulation.class_handle<@C>, i32) -> i32
        <{debug_name = "ck", is_final = false, is_pure = false,
          is_static = false, is_task = false, is_virtual = false}>
        {sym_visibility = "private"}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.C::ck"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.C::ck.__copy"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.waiter"
    simulation.code_unit.decl 4 in 0 observer hierarchy "top.obs"

    // Original class method retained only by simulation.class.method.
    simulation.func private @ck(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %self: !simulation.class_handle<@C> {simulation.capture_kind = 1 : i32},
        %v: i32 {simulation.capture_kind = 1 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}>
        attributes {simulation.class_method = @C_ck,
                    simulation.this_argument = 1 : i32} {
      %c0 = arith.constant 0 : i32
      %c5 = arith.constant 5 : i32
      %o = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.process>
      %nz = arith.cmpi ne, %v, %c0 : i32
      cf.cond_br %nz, ^do_disable, ^ret
    ^do_disable:
      simulation.control.disable 2 <{hierarchical = true}>
      %esc = simulation.control.escape_pending
      cf.cond_br %esc, ^escape, ^check_kill
    ^escape:
      simulation.control.nonlocal_exit 2
      simulation.return %c0 : i32
    ^check_kill:
      %gt = arith.cmpi sgt, %v, %c5 : i32
      cf.cond_br %gt, ^kill, ^ret
    ^kill:
      %p = simulation.ref.load %o : !simulation.ref<!simulation.process> -> !simulation.process
      simulation.process.control kill %p to ^ret
    ^ret:
      simulation.return %v : i32
    }

    // Read-reporting copy called by both the initial process and the observer.
    simulation.func private @ck_copy(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %self: !simulation.class_handle<@C> {simulation.capture_kind = 1 : i32},
        %v: i32 {simulation.capture_kind = 1 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}>
        attributes {simulation.this_argument = 1 : i32} {
      %c0 = arith.constant 0 : i32
      %c5 = arith.constant 5 : i32
      %o = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.process>
      %nz = arith.cmpi ne, %v, %c0 : i32
      cf.cond_br %nz, ^do_disable, ^ret
    ^do_disable:
      simulation.control.disable 2 <{hierarchical = true}>
      %esc = simulation.control.escape_pending
      cf.cond_br %esc, ^escape, ^check_kill
    ^escape:
      simulation.control.nonlocal_exit 2
      simulation.return %c0 : i32
    ^check_kill:
      %gt = arith.cmpi sgt, %v, %c5 : i32
      cf.cond_br %gt, ^kill, ^ret
    ^kill:
      %p = simulation.ref.load %o : !simulation.ref<!simulation.process> -> !simulation.process
      simulation.process.control kill %p to ^ret
    ^ret:
      simulation.return %v : i32
    }

    simulation.func @waiter(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %self = simulation.class.null : !simulation.class_handle<@C>
      %x = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %v = simulation.ref.load %x : !simulation.ref<i32> -> i32
      %r = simulation.call @ck_copy(%ctx, %self, %v) :
          (!simulation.context, !simulation.class_handle<@C>, i32) -> i32
      simulation.ref.store %r to %x : i32, !simulation.ref<i32>
      simulation.return
    }

    simulation.func @obs(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 14 : i32, code_unit_id = 4 : i64}> {
      %self = simulation.class.null : !simulation.class_handle<@C>
      %x = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %v = simulation.ref.load %x : !simulation.ref<i32> -> i32
      %r = simulation.call @ck_copy(%ctx, %self, %v) :
          (!simulation.context, !simulation.class_handle<@C>, i32) -> i32
      simulation.return %r : i32
    }
  }
}

// CHECK-LABEL: simulation.func private @ck(
// CHECK-SAME: simulation.class_method = @C_ck
// CHECK-NOT: nonlocal_exit
// CHECK-LABEL: simulation.func private @ck_copy(
// CHECK-NOT: nonlocal_exit
// CHECK-LABEL: simulation.func @waiter(
// CHECK: simulation.control.disable 2
// CHECK: simulation.process.control kill
// CHECK-NOT: simulation.call @ck_copy
// CHECK-LABEL: simulation.func @obs(
// CHECK: simulation.call @ck_copy
