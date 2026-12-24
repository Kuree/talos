// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-simplify-bodies{vpi=off}))' | FileCheck %s

// A variable that nothing reads still holds its object. A weak reference shows
// whether the object is there, so a design that creates one keeps the stores
// of handles, but not those of other values (IEEE 1800-2023 8.29, 8.30).

// CHECK-LABEL: simulation.design @weak_reference
// CHECK: simulation.class.alloc
// CHECK-COUNT-2: simulation.ref.store
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.weak.create

module {
  simulation.design @weak_reference {
    simulation.class.decl @weak id 2 <{debug_name = "weak_reference", is_abstract = false, is_final = false, is_interface = false, weak_referent = @item}>
    simulation.class.decl @item id 1 <{debug_name = "item", is_abstract = false, is_final = false, is_interface = false}>
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.class_handle<@item> design
    simulation.storage.decl 1 in 0 : !simulation.unpacked_array<1 : 0 x !simulation.class_handle<@item>> design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 function hierarchy "weak_reference"
    simulation.func @run(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %array: !simulation.unpacked_array<1 : 0 x !simulation.class_handle<@item>> {simulation.capture_kind = 2 : i32}) -> !simulation.class_handle<@item>
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %item = simulation.class.alloc %ctx : !simulation.context -> !simulation.class_handle<@item>
      %variable = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.class_handle<@item>>
      simulation.ref.store %item to %variable : !simulation.class_handle<@item>, !simulation.ref<!simulation.class_handle<@item>>
      %elements = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.unpacked_array<1 : 0 x !simulation.class_handle<@item>>>
      simulation.ref.store %array to %elements : !simulation.unpacked_array<1 : 0 x !simulation.class_handle<@item>>, !simulation.ref<!simulation.unpacked_array<1 : 0 x !simulation.class_handle<@item>>>
      %number = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %one = arith.constant 1 : i32
      simulation.ref.store %one to %number : i32, !simulation.ref<i32>
      %weak = simulation.weak.create %ctx, %item : !simulation.context, !simulation.class_handle<@item> -> !simulation.class_handle<@weak>
      %again = simulation.weak.get %weak : !simulation.class_handle<@weak> -> !simulation.class_handle<@item>
      simulation.return %again : !simulation.class_handle<@item>
    }
  }
}

// -----

// Without one, nothing can tell.

// CHECK-LABEL: simulation.design @no_weak_reference
// CHECK: simulation.class.alloc
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.return

module {
  simulation.design @no_weak_reference {
    simulation.class.decl @item id 1 <{debug_name = "item", is_abstract = false, is_final = false, is_interface = false}>
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.class_handle<@item> design
    simulation.storage.decl 1 in 0 : !simulation.unpacked_array<1 : 0 x !simulation.class_handle<@item>> design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 function hierarchy "no_weak_reference"
    simulation.func @run(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %array: !simulation.unpacked_array<1 : 0 x !simulation.class_handle<@item>> {simulation.capture_kind = 2 : i32}) -> !simulation.class_handle<@item>
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %item = simulation.class.alloc %ctx : !simulation.context -> !simulation.class_handle<@item>
      %variable = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.class_handle<@item>>
      simulation.ref.store %item to %variable : !simulation.class_handle<@item>, !simulation.ref<!simulation.class_handle<@item>>
      %elements = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.unpacked_array<1 : 0 x !simulation.class_handle<@item>>>
      simulation.ref.store %array to %elements : !simulation.unpacked_array<1 : 0 x !simulation.class_handle<@item>>, !simulation.ref<!simulation.unpacked_array<1 : 0 x !simulation.class_handle<@item>>>
      %number = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %one = arith.constant 1 : i32
      simulation.ref.store %one to %number : i32, !simulation.ref<i32>
      simulation.return %item : !simulation.class_handle<@item>
    }
  }
}
