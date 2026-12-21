// RUN: talos-opt %s --split-input-file --verify-diagnostics --convert-talos-sim-processes-to-llvm-coroutines

// An aggregate value that is not in memory is one integer, and an integer type
// of more than 2^24 - 1 bits wraps to a smaller one.

// A copy goes through memory, whatever its size.
!array = !simulation.unpacked_array<0 : 599999 x i32>
!object = !simulation.class_handle<@K>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu"
} {
  simulation.design @copy {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "f"
    simulation.class.decl @K id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @array of @K at 0 : !array <{is_static = false, is_weak = false}>
    simulation.func @f(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %b: !object {simulation.capture_kind = 1 : i32},
        %c: i1 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %to = simulation.class.field_ref %a[@array] : !object -> !simulation.managed_ref<!array, @K>
      %from = simulation.class.field_ref %b[@array] : !object -> !simulation.managed_ref<!array, @K>
      %x = simulation.managed.load %from : !simulation.managed_ref<!array, @K> -> !array
      simulation.managed.store %x to %to : !array, !simulation.managed_ref<!array, @K>
      simulation.return
    }
  }
}

// -----

// A selection does not.
!array = !simulation.unpacked_array<0 : 599999 x i32>
!object = !simulation.class_handle<@K>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu"
} {
  simulation.design @selection {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "f"
    simulation.class.decl @K id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @array of @K at 0 : !array <{is_static = false, is_weak = false}>
    simulation.func @f(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %b: !object {simulation.capture_kind = 1 : i32},
        %c: i1 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %to = simulation.class.field_ref %a[@array] : !object -> !simulation.managed_ref<!array, @K>
      %from = simulation.class.field_ref %b[@array] : !object -> !simulation.managed_ref<!array, @K>
      // expected-error @+1 {{an unpacked aggregate value of 19200000 bits is passed, returned or selected as a whole, which native code supports up to 16777215 bits}}
      %x = simulation.managed.load %from : !simulation.managed_ref<!array, @K> -> !array
      %y = simulation.managed.load %to : !simulation.managed_ref<!array, @K> -> !array
      %z = arith.select %c, %x, %y : !array
      simulation.managed.store %z to %to : !array, !simulation.managed_ref<!array, @K>
      simulation.return
    }
  }
}
