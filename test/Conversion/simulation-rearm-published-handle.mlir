// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false}))' | FileCheck %s

// Reusing a newly allocated container handle after storing it into watched
// storage must still expose its repeated writes to the Active re-arm planner
// (matching the reloaded-handle form).
// CHECK-LABEL: simulation.design @published_handle_rearm
// CHECK: simulation.suspend.delay
// CHECK-SAME: schedule.active_preemption_rearm
// CHECK-NOT: schedule.exchange_countdown
!q = !simulation.queue<i8, 0>
!qref = !simulation.ref<!q>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @published_handle_rearm {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : !q design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !qref
      %r = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      cf.br ^body
    ^body:
      %new = simulation.container.create %c0 <{alignment = 1 : i64, bit_width = 8 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 123 : i64, value_size = 1 : i64}> : (i64) -> !q
      simulation.ref.store %new to %q : !q, !qref
      simulation.container.write %new, %c0, %v2 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      simulation.container.write %new, %c0, %v11 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wr = simulation.managed.watch element %r element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wr, %r edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %q = simulation.context.storage %ctx[0] : !qref
      %r = simulation.context.storage %ctx[1] : !qref
      %c0 = arith.constant 0 : i64
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      %z8 = arith.constant 0 : i8
      cf.br ^body
    ^body:
      %rh0 = simulation.ref.load %r : !qref -> !q
      simulation.container.write %rh0, %c0, %v4 : (!q, i64, i8) -> ()
      %qh = simulation.ref.load %q : !qref -> !q
      %qv = simulation.container.read %qh, %c0 : (!q, i64) -> i8
      %nz = arith.cmpi ne, %qv, %z8 : i8
      cf.cond_br %nz, ^set, ^join
    ^set:
      %rh1 = simulation.ref.load %r : !qref -> !q
      simulation.container.write %rh1, %c0, %v13 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wq = simulation.managed.watch element %q element [0, 0, 8] : !qref
      simulation.suspend.any %wq, %q edges [0, 0] to ^body : !simulation.managed_watch, !qref
    }
  }
}
