// RUN: talos-opt %s --canonicalize --mem2reg | FileCheck %s

// A load through a reference argument that names a local variable reads this
// variable, which then needs no storage. The reference of a design variable
// stays, since a wait can depend on what is read through it.
module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design hierarchy "x"
    simulation.code_unit.decl 1 in 0 function hierarchy "local"
    simulation.code_unit.decl 2 in 0 function hierarchy "global"
    // CHECK-LABEL: simulation.func @local(
    // CHECK: %[[VALUE:.*]] = arith.constant 7 : i32
    // CHECK-NOT: simulation.ref.alloc
    // CHECK-NOT: simulation.argument_ref
    // CHECK: simulation.return %[[VALUE]] : i32
    simulation.func @local(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 1 : i64, domain = 0 : i32, entry_kind = 8 : i32, home_region = 2 : i32}> {
      %value = arith.constant 7 : i32
      %variable = simulation.ref.alloc %value : i32 -> !simulation.ref<i32>
      %argument = simulation.argument_ref.from_ref %variable : !simulation.ref<i32> -> !simulation.argument_ref<i32>
      %read = simulation.argument_ref.load %argument : !simulation.argument_ref<i32> -> i32
      simulation.return %read : i32
    }
    // CHECK-LABEL: simulation.func @global(
    // CHECK: simulation.argument_ref.load
    simulation.func @global(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 2 : i64, domain = 0 : i32, entry_kind = 8 : i32, home_region = 2 : i32}> {
      %variable = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %argument = simulation.argument_ref.from_ref %variable : !simulation.ref<i32> -> !simulation.argument_ref<i32>
      %read = simulation.argument_ref.load %argument : !simulation.argument_ref<i32> -> i32
      simulation.return %read : i32
    }
  }
}
