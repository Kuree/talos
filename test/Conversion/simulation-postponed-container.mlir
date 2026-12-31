// RUN: talos-opt %s --talos-sim-private-argument-copies | FileCheck %s
// RUN: talos-opt %s --talos-sim-build-compute-graph | FileCheck %s
// RUN: talos-opt %s --encode-talos-sim-to-bytecode | FileCheck %s

// 4.4.2.9. The marker on a store cannot turn a nonempty replacement
// into the allocation of an empty array for an element reference.
!ctx = !simulation.context
!q = !simulation.queue<i32, 0>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design hierarchy "top.q"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.report"
    simulation.func @report(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      %zero = arith.constant 0 : i64
      %one = arith.constant 1 : i32
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<!q>
      %old = simulation.ref.load %ref : !simulation.ref<!q> -> !q
      %missing = simulation.managed.is_null %old : (!q) -> i1
      cf.cond_br %missing, ^make, ^done
    ^make:
      %new = simulation.container.create %zero <{
        alignment = 1 : i64, bit_width = 32 : i64, bound = -1 : i64,
        container_kind = #simulation.container_kind<queue>,
        element_flags = #simulation.element_flags<none>,
        element_kind = #simulation.element_kind<bits>,
        trace_kinds = array<i32>, trace_offsets = array<i64>,
        type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !q
      simulation.queue.push_back %one into %new : !q, i32
      %copy = simulation.container.clone %new : (!q) -> !q
      // CHECK: simulation.check_postponed {{.*}}changes 'top.q' during $strobe
      // CHECK-NEXT: simulation.ref.store
      simulation.ref.store %copy to %ref {simulation.makes_referenced_element} : !q, !simulation.ref<!q>
      cf.br ^done
    ^done:
      simulation.return
    }
  }
}
