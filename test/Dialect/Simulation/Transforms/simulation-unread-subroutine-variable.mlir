// RUN: talos-opt %s --split-input-file \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-simplify-bodies{vpi=read}))' \
// RUN:   | FileCheck %s

// Nothing reads the variable of the subroutine, so its store goes. The mark
// says that the state never has the value.
// CHECK-LABEL: simulation.design @unread
// CHECK: simulation.storage.decl 0 {{.*}}simulation.unstored_variable
// CHECK: simulation.func private @f
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.return
module attributes {native.readable_eval_state} {
  simulation.design @unread {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.f.x" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %value: i32 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %variable = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.ref.store %value to %variable : i32, !simulation.ref<i32>
      simulation.return
    }
  }
}

// -----

// A value change dump shows the variable (IEEE 1800-2023 21.7.1.2).
// CHECK-LABEL: simulation.design @dumped
// CHECK-NOT: simulation.unstored_variable
// CHECK: simulation.func private @f
// CHECK: simulation.ref.store
module attributes {native.readable_eval_state} {
  simulation.design @dumped {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.f.x" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.initial"
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %value: i32 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %variable = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.ref.store %value to %variable : i32, !simulation.ref<i32>
      simulation.return
    }
    simulation.func @initial(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %levels = arith.constant 0 : i64
      %name = simulation.bytes.constant ""
      simulation.dump.vars %ctx, %levels, %name : (!simulation.context, i64, !simulation.bytes) -> ()
      simulation.return
    }
  }
}

// -----

// A selective $dumpvars keeps only the variables it can reach, so unread
// locals of unrelated subroutines still lose their dead stores (21.7.1.2).
// CHECK-LABEL: simulation.design @dumped_other_variable
// CHECK-NOT: storage.decl 0 {{.*}}simulation.unstored_variable
// CHECK: simulation.storage.decl 1 {{.*}}simulation.unstored_variable
// CHECK: simulation.func private @f
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.return
module attributes {native.readable_eval_state} {
  simulation.design @dumped_other_variable {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.r"
    simulation.storage.decl 1 in 0 : i32 static hierarchy "top.f.x" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.initial"
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %value: i32 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %variable = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      simulation.ref.store %value to %variable : i32, !simulation.ref<i32>
      simulation.return
    }
    simulation.func @initial(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %levels = arith.constant 0 : i64
      %name = simulation.bytes.constant "top.r"
      simulation.dump.vars %ctx, %levels, %name : (!simulation.context, i64, !simulation.bytes) -> ()
      %r = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %c1 = arith.constant 1 : i32
      simulation.ref.store %c1 to %r : i32, !simulation.ref<i32>
      simulation.return
    }
  }
}

// -----

// Naming a subroutine variable or scope keeps stores within the selected depth
// and removes stores outside it (21.7.1.2).
// CHECK-LABEL: simulation.design @dumped_scope_level
// CHECK: simulation.storage.decl 0 in 0 : i32 static hierarchy "top.f.x" {simulation.subroutine_storage}
// CHECK: simulation.storage.decl 1 in 1 : i32 static hierarchy "top.sub.g.z" {simulation.subroutine_storage, simulation.unstored_variable}
// CHECK: simulation.func private @f
// CHECK: simulation.ref.store
// CHECK: simulation.func private @g
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.return
module attributes {native.readable_eval_state} {
  simulation.design @dumped_scope_level {
    simulation.scope.decl 0 hierarchy "top"
    simulation.scope.decl 1 parent 0 hierarchy "top.sub"
    simulation.storage.decl 0 in 0 : i32 static hierarchy "top.f.x" {simulation.subroutine_storage}
    simulation.storage.decl 1 in 1 : i32 static hierarchy "top.sub.g.z" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 1 function hierarchy "top.sub.g"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.initial"
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %value: i32 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %x = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.ref.store %value to %x : i32, !simulation.ref<i32>
      simulation.return
    }
    simulation.func private @g(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %value: i32 {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %z = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      simulation.ref.store %value to %z : i32, !simulation.ref<i32>
      simulation.return
    }
    simulation.func @initial(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %levels = arith.constant 1 : i64
      %name = simulation.bytes.constant "top"
      simulation.dump.vars %ctx, %levels, %name : (!simulation.context, i64, !simulation.bytes) -> ()
      simulation.return
    }
  }
}
