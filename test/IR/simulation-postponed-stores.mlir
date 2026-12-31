// RUN: talos-opt %s -split-input-file -verify-diagnostics -o /dev/null

// What a $strobe calls cannot write a variable (IEEE 1800-2023 4.4.2.9). The
// error is at the call and names the variable that the reference refers to.

!ctx = !simulation.context
module {
  simulation.design @by_reference {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.v"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.add"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.get"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.strobe"
    simulation.func private @add(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %v: !simulation.argument_ref<i32> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %one = arith.constant 1 : i32
      // expected-note @below {{it happens here}}
      simulation.argument_ref.store %one to %v : i32, !simulation.argument_ref<i32>
      simulation.return
    }
    simulation.func private @get(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %v = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %p = simulation.argument_ref.from_ref %v : !simulation.ref<i32> -> !simulation.argument_ref<i32>
      simulation.call @add(%ctx, %p) : (!ctx, !simulation.argument_ref<i32>) -> ()
      simulation.return
    }
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      // expected-error @below {{this changes 'top.v', which is not allowed in the Postponed region}}
      simulation.call @get(%ctx) : (!ctx) -> ()
      simulation.return
    }
  }
}

// -----

// The empty container that a reference to an element needs changes no value.

!ctx = !simulation.context
!queue = !simulation.queue<i32, 0>
module {
  simulation.design @container {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !queue design hierarchy "top.q"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.get"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.strobe"
    simulation.func private @get(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %empty: !queue {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<!queue>
      simulation.ref.store %empty to %q {simulation.makes_referenced_element} : !queue, !simulation.ref<!queue>
      simulation.return
    }
    simulation.func @strobe(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %empty: !queue {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      simulation.call @get(%ctx, %empty) : (!ctx, !queue) -> ()
      simulation.return
    }
  }
}
