// RUN: talos-opt %s --talos-sim-report-callee-reads | FileCheck %s

// IEEE 1800-2023 10.6, 13.5.2: loading a container handle solely to store an
// element into it (and publish an empty allocation back into the same ref)
// does not report a container read, while loading to read an element does.

!ctx = !simulation.context
!q = !simulation.queue<i32, 0>
!argq = !simulation.argument_ref<!q>

module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.start"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.write_only"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.read_elem"

    simulation.func @start(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %ref: !argq {simulation.capture_kind = 1 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      simulation.call @write_only(%ctx, %ref) {simulation.reports_callee_reads} : (!ctx, !argq) -> ()
      %v = simulation.call @read_elem(%ctx, %ref) {simulation.reports_callee_reads} : (!ctx, !argq) -> i32
      simulation.return
    }
    simulation.func private @write_only(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %ref: !argq {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %c0 = arith.constant 0 : i64
      %c7 = arith.constant 7 : i32
      %h = simulation.argument_ref.load %ref : !argq -> !q
      %null = simulation.managed.is_null %h : (!q) -> i1
      cf.cond_br %null, ^alloc, ^have(%h : !q)
    ^alloc:
      %fresh = simulation.container.create %c0 <{alignment = 1 : i64, bit_width = 32 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !q
      cf.br ^have(%fresh : !q)
    ^have(%dst: !q):
      simulation.container.write %dst, %c0, %c7 : (!q, i64, i32) -> ()
      cf.cond_br %null, ^pub(%dst : !q), ^done
    ^pub(%pubq: !q):
      simulation.argument_ref.store %pubq to %ref : !q, !argq
      cf.br ^done
    ^done:
      simulation.return
    }
    simulation.func private @read_elem(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %ref: !argq {simulation.capture_kind = 1 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %c0 = arith.constant 0 : i64
      %h = simulation.argument_ref.load %ref : !argq -> !q
      %v = simulation.container.read %h, %c0 : (!q, i64) -> i32
      simulation.return %v : i32
    }
  }
}

// CHECK-LABEL: simulation.func private @write_only.__talos_reports_reads
// CHECK-NOT: simulation.observer.managed_read
// CHECK: simulation.container.write
// CHECK-NOT: simulation.observer.managed_read
// CHECK: simulation.return

// CHECK-LABEL: simulation.func private @read_elem.__talos_reports_reads
// CHECK: %[[H:.*]] = simulation.argument_ref.load
// CHECK-NEXT: %[[W:.*]] = simulation.managed.watch container_size %[[H]]
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[W]]
// CHECK-NEXT: simulation.container.read
