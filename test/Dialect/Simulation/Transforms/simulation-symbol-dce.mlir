// talos-sim-symbol-dce erases exactly the symbols MLIR's symbol-dce erases.
// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(symbol-dce))' | FileCheck %s --implicit-check-not=@dead
// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-symbol-dce{check=true}))' | FileCheck %s --implicit-check-not=@dead

!ctx = !simulation.context
!ref = !simulation.ref<!simulation.logic<1>>

module {
  simulation.design @symbols {
    simulation.code_unit.decl 9000001 in 0 initial hierarchy "test.symbols.spawned.9000001"
    simulation.code_unit.decl 9000002 in 0 function hierarchy "test.symbols.calledBySpawned"
    simulation.code_unit.decl 9000003 in 0 function hierarchy "test.symbols.inArray"
    simulation.code_unit.decl 9000004 in 0 function hierarchy "test.symbols.inDictionary"
    simulation.code_unit.decl 9000005 in 0 function hierarchy "test.symbols.inRegion"
    simulation.code_unit.decl 9000006 in 0 function hierarchy "test.symbols.deadCaller"
    simulation.code_unit.decl 9000007 in 0 function hierarchy "test.symbols.deadCallee"
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design

    // A reference in a discardable attribute, nested in an array and a
    // dictionary, keeps its symbols live like an operand property does.
    // CHECK: simulation.func @__talos_root
    simulation.func @__talos_root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32}> {
      %storage = simulation.context.storage %ctx[0] : !ref
      %process = simulation.spawn @spawned(%ctx, %storage) {keep = [@inArray, {key = @inDictionary}]} : !ctx, !ref -> !simulation.process
      %value = scf.execute_region -> i1 {
        %bit = simulation.call @inRegion(%ctx) : (!ctx) -> i1
        scf.yield %bit : i1
      }
      simulation.return
    }

    // CHECK: simulation.func private @spawned
    simulation.func private @spawned(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %storage: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 9000001 : i64}> {
      %bit = simulation.call @calledBySpawned(%ctx) : (!ctx) -> i1
      simulation.return
    }

    // CHECK: simulation.func private @calledBySpawned
    simulation.func private @calledBySpawned(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1 <{entry_kind = 8 : i32, code_unit_id = 9000002 : i64}> {
      %true = arith.constant true
      simulation.return %true : i1
    }
    // CHECK: simulation.func private @inArray
    simulation.func private @inArray(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 9000003 : i64}> {
      simulation.return
    }
    // CHECK: simulation.func private @inDictionary
    simulation.func private @inDictionary(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 9000004 : i64}> {
      simulation.return
    }
    // CHECK: simulation.func private @inRegion
    simulation.func private @inRegion(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1 <{entry_kind = 8 : i32, code_unit_id = 9000005 : i64}> {
      %true = arith.constant true
      simulation.return %true : i1
    }

    // A private function only a dead function calls is dead too.
    simulation.func private @deadCaller(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 9000006 : i64}> {
      simulation.call @deadCallee(%ctx) : (!ctx) -> ()
      simulation.return
    }
    simulation.func private @deadCallee(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 9000007 : i64}> {
      simulation.return
    }
  }
}

// -----

// Nested symbol tables. A nested reference to a private symbol resolves to
// nothing; one through a private table keeps that table and its target. A dead
// table goes with everything inside it, nested tables included.
module {
  simulation.design @tables {
    simulation.scope.decl 0
    // CHECK: simulation.func @__talos_root
    simulation.func @__talos_root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32}> attributes {keep = [@visible::@privateTarget, @hidden::@reached]} {
      simulation.return
    }
    // CHECK: module @visible
    // CHECK-NOT: @privateTarget
    builtin.module @visible {
      func.func private @privateTarget()
      // CHECK: func.func @public
      func.func @public() {
        return
      }
    }
    // CHECK: module @hidden
    builtin.module @hidden attributes {sym_visibility = "private"} {
      // CHECK: func.func @reached
      func.func @reached() {
        return
      }
      func.func private @deadUnused()
    }
    builtin.module @deadTable attributes {sym_visibility = "private"} {
      builtin.module @deadNested {
        func.func @deadInner() {
          return
        }
      }
    }
  }
}
