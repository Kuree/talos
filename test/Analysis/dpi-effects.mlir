// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),test-talos-dpi-effects)' -o /dev/null 2>&1 | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-dpi-effects)' -o /dev/null 2>&1 | FileCheck %s --check-prefix=BEFORE

// IEEE 1800-2023 35.5.1.3, 35.5.1.5, 35.7, 35.8, 38.36.1: non-context imports
// are transparent; with VPI off, context imports reach design state only
// through exports, classified as transparent, opaque read-only, or may write.

// CHECK-LABEL: design @constant_export exports transparent
// CHECK-NEXT: call start: transparent
// CHECK-NEXT: call poll: transparent
// BEFORE-LABEL: design @constant_export exports transparent
// BEFORE: design @reading_export exports opaque
// BEFORE: design @waiting_export exports opaque
// CHECK-LABEL: design @reading_export exports opaque read-only
// CHECK-NEXT: call start: may access design
// CHECK-NEXT: call poll: transparent
// CHECK-LABEL: design @waiting_export exports opaque may write
// CHECK-NEXT: call start: may access design
// CHECK-NEXT: call poll: transparent
// CHECK-LABEL: design @queue_reading_export exports opaque read-only
// CHECK-LABEL: design @local_static_and_queue_export exports opaque read-only
// CHECK-LABEL: design @queue_writing_export exports opaque may write
// CHECK-LABEL: design @called_static_local_export exports opaque read-only
// CHECK-LABEL: design @awaited_static_local_export exports opaque may write

!c = !simulation.context
!r32 = !simulation.ref<i32>
!q = !simulation.queue<i32, 0>
!rq = !simulation.ref<!q>
!st = !runtime.status

// Constant export keeps every import transparent.
simulation.design @constant_export {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
  simulation.code_unit.decl 2 in 0 initial hierarchy "h"
  simulation.code_unit.decl 3 in 0 function hierarchy "e"
  simulation.func @r(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
    %p = simulation.spawn @h(%c) : !c -> !simulation.process
    simulation.return
  }
  simulation.func private @h(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %a = simulation.dpi.call "start" id 1 scope 0 context %c : !c() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "", source_line = 1 : i32}> : () -> !st
    %b = simulation.dpi.call "poll" id 2 scope 0 context %c : !c() <{abi_signature = [], is_context = false, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "", source_line = 2 : i32}> : () -> !st
    simulation.return
  }
  simulation.func @e(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> attributes {dpi.export} {
    %k = arith.constant 1 : i32
    simulation.return %k : i32
  }
}
// Export reading design storage makes context imports opaque read-only.
simulation.design @reading_export {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 design
  simulation.code_unit.decl 1 in 0 initial hierarchy "h"
  simulation.code_unit.decl 2 in 0 function hierarchy "e"
  simulation.func @h(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
    %a = simulation.dpi.call "start" id 1 scope 0 context %c : !c() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "", source_line = 1 : i32}> : () -> !st
    %b = simulation.dpi.call "poll" id 2 scope 0 context %c : !c() <{abi_signature = [], is_context = false, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "", source_line = 2 : i32}> : () -> !st
    simulation.return
  }
  simulation.func @e(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> attributes {dpi.export} {
    %s = simulation.context.storage %c[0] : !r32
    %v = simulation.ref.load %s : !r32 -> i32
    simulation.return %v : i32
  }
}
// Exported task that suspends may write (35.5.1.5).
simulation.design @waiting_export {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 initial hierarchy "h"
  simulation.code_unit.decl 2 in 0 task hierarchy "e"
  simulation.func @h(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
    %a = simulation.dpi.call "start" id 1 scope 0 context %c : !c() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "", source_line = 1 : i32}> : () -> !st
    %b = simulation.dpi.call "poll" id 2 scope 0 context %c : !c() <{abi_signature = [], is_context = false, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "", source_line = 2 : i32}> : () -> !st
    simulation.return
  }
  simulation.func @e(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 12 : i32}> attributes {dpi.export} {
    %d = simulation.time.constant 5
    simulation.suspend.delay %d to ^done
  ^done:
    simulation.return
  }
}
// Reading a design queue stays read-only (35.8, 38.36.1).
simulation.design @queue_reading_export {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !q design hierarchy "top.q"
  simulation.code_unit.decl 1 in 0 function hierarchy "top.e"
  simulation.func @e(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> attributes {dpi.export, simulation.hierarchical_name = "top.e"} {
    %z = arith.constant 0 : i64
    %qr = simulation.context.storage %c[0] : !rq
    %q = simulation.ref.load %qr : !rq -> !q
    %v = simulation.container.read %q, %z : (!q, i64) -> i32
    simulation.return %v : i32
  }
}
// Writing own private subroutine_storage and a local queue stays read-only.
simulation.design @local_static_and_queue_export {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 design hierarchy "top.e.s" {simulation.subroutine_storage}
  simulation.code_unit.decl 1 in 0 function hierarchy "top.e"
  simulation.func @e(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> attributes {dpi.export, simulation.hierarchical_name = "top.e"} {
    %z = arith.constant 0 : i64
    %k = arith.constant 1 : i32
    %s = simulation.context.storage %c[0] : !r32
    %o = simulation.ref.load %s : !r32 -> i32
    %n = arith.addi %o, %k : i32
    simulation.ref.store %n to %s : i32, !r32
    %lq = simulation.container.create %z <{alignment = 1 : i64, bit_width = 32 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !q
    simulation.queue.push_back %n into %lq : !q, i32
    %v = simulation.container.read %lq, %z : (!q, i64) -> i32
    simulation.return %v : i32
  }
}
// Mutating a design queue may write.
simulation.design @queue_writing_export {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !q design hierarchy "top.q"
  simulation.code_unit.decl 1 in 0 function hierarchy "top.e"
  simulation.func @e(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> attributes {dpi.export, simulation.hierarchical_name = "top.e"} {
    %z = arith.constant 0 : i64
    %k = arith.constant 5 : i32
    %qr = simulation.context.storage %c[0] : !rq
    %q = simulation.ref.load %qr : !rq -> !q
    simulation.container.write %q, %z, %k : (!q, i64, i32) -> ()
    simulation.return %k : i32
  }
}
// HDL calling (or inlining) the export and accessing its static local stays read-only (35.7).
simulation.design @called_static_local_export {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 design hierarchy "top.e.s" {simulation.subroutine_storage}
  simulation.code_unit.decl 1 in 0 initial hierarchy "h"
  simulation.code_unit.decl 2 in 0 function hierarchy "top.e"
  simulation.func @h(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
    %s = simulation.context.storage %c[0] : !r32
    %v = simulation.ref.load %s : !r32 -> i32
    simulation.ref.store %v to %s : i32, !r32
    %r = simulation.call @e(%c) : (!c) -> i32
    simulation.return
  }
  simulation.func @e(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> attributes {dpi.export, simulation.hierarchical_name = "top.e"} {
    %k = arith.constant 1 : i32
    %s = simulation.context.storage %c[0] : !r32
    simulation.ref.store %k to %s : i32, !r32
    simulation.return %k : i32
  }
}
// Writing a static local awaited by another process may write.
simulation.design @awaited_static_local_export {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 design hierarchy "top.e.s" {simulation.subroutine_storage}
  simulation.code_unit.decl 1 in 0 initial hierarchy "h"
  simulation.code_unit.decl 2 in 0 function hierarchy "top.e"
  simulation.func @h(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
    %s = simulation.context.storage %c[0] : !r32
    simulation.suspend.change %s to ^ch : !r32
  ^ch:
    simulation.return
  }
  simulation.func @e(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> attributes {dpi.export, simulation.hierarchical_name = "top.e"} {
    %k = arith.constant 1 : i32
    %s = simulation.context.storage %c[0] : !r32
    simulation.ref.store %k to %s : i32, !r32
    simulation.return %k : i32
  }
}
