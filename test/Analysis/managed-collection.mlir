// RUN: talos-opt %s --test-talos-managed-collection -o /dev/null 2>&1 | FileCheck %s

// CHECK: @pure_fn summary=none polls=0
// CHECK: @alloc_once summary=allocates polls=0
// CHECK: @alloc_loop summary=allocates,polls polls=1
// CHECK-NEXT: poll before simulation.string.literal tag=loop_alloc
// CHECK: @alloc_export summary=allocates,polls polls=1
// CHECK-NEXT: poll before simulation.string.literal
// CHECK: @calls_loop summary=allocates,polls polls=0
// CHECK-NEXT: call simulation.call tag=call_loop summary=allocates,polls

!c = !simulation.context
module {
  simulation.design @gc_analysis {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "pure_fn"
    simulation.code_unit.decl 2 in 0 function hierarchy "alloc_once"
    simulation.code_unit.decl 3 in 0 function hierarchy "alloc_loop"
    simulation.code_unit.decl 4 in 0 function hierarchy "alloc_export"
    simulation.code_unit.decl 5 in 0 function hierarchy "calls_loop"

    simulation.func @pure_fn(%ctx: !c {simulation.capture_kind = 0 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %k = arith.constant 7 : i32
      simulation.return %k : i32
    }

    simulation.func @alloc_once(%ctx: !c {simulation.capture_kind = 0 : i32}) -> !simulation.string <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %s = simulation.string.literal "a"
      simulation.return %s : !simulation.string
    }

    simulation.func @alloc_loop(%ctx: !c {simulation.capture_kind = 0 : i32}, %n: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      cf.br ^loop(%zero : i32)
    ^loop(%i: i32):
      %cond = arith.cmpi slt, %i, %n : i32
      cf.cond_br %cond, ^body, ^exit
    ^body:
      %s = simulation.string.literal "x" {test.tag = "loop_alloc"}
      %next = arith.addi %i, %one : i32
      cf.br ^loop(%next : i32)
    ^exit:
      simulation.return
    }

    simulation.func @alloc_export(%ctx: !c {simulation.capture_kind = 0 : i32}) -> !simulation.string <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> attributes {dpi.export} {
      %s = simulation.string.literal "e"
      simulation.return %s : !simulation.string
    }

    simulation.func @calls_loop(%ctx: !c {simulation.capture_kind = 0 : i32}, %n: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      simulation.call @alloc_loop(%ctx, %n) {test.tag = "call_loop"} : (!c, i32) -> ()
      simulation.return
    }
  }
}
