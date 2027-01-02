// RUN: talos-opt %s --test-talos-simulation-effects -o /dev/null 2>&1 | FileCheck %s

// CHECK: @read_only_fn effects=none read_only=true harmless=true
// CHECK: @writer_fn effects=write,terminate read_only=false harmless=false
// CHECK: @calls_writer effects=write,terminate read_only=false harmless=false
// CHECK: @suspending_task effects=suspend read_only=true harmless=false
// CHECK: @ext_decl effects=write,terminate,external,suspend,unknown read_only=false harmless=false
// CHECK: @calls_ext effects=write,terminate,external,suspend,unknown read_only=false harmless=false

!c = !simulation.context
!r32 = !simulation.ref<i32>
module {
  simulation.design @effects {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 function hierarchy "read_only_fn"
    simulation.code_unit.decl 2 in 0 function hierarchy "writer_fn"
    simulation.code_unit.decl 3 in 0 function hierarchy "calls_writer"
    simulation.code_unit.decl 4 in 0 task hierarchy "suspending_task"
    simulation.code_unit.decl 5 in 0 function hierarchy "ext_decl"
    simulation.code_unit.decl 6 in 0 function hierarchy "calls_ext"

    simulation.func @read_only_fn(%ctx: !c {simulation.capture_kind = 0 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r32
      %v = simulation.ref.load %s : !r32 -> i32
      simulation.return %v : i32
    }

    simulation.func @writer_fn(%ctx: !c {simulation.capture_kind = 0 : i32}, %v: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %s = simulation.context.storage %ctx[0] : !r32
      simulation.ref.store %v to %s : i32, !r32
      simulation.return
    }

    simulation.func @calls_writer(%ctx: !c {simulation.capture_kind = 0 : i32}, %v: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      simulation.call @writer_fn(%ctx, %v) : (!c, i32) -> ()
      simulation.return
    }

    simulation.func @suspending_task(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 4 : i64}> {
      %d = simulation.time.constant 1
      simulation.suspend.delay %d to ^done
    ^done:
      simulation.return
    }

    simulation.func private @ext_decl(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 5 : i64}>

    simulation.func @calls_ext(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      simulation.call @ext_decl(%ctx) : (!c) -> ()
      simulation.return
    }
  }
}
