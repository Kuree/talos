// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,schedule-plan-combinational-statements,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s
// `always_comb begin c = s[0]; for (i = 0; i < 3; ++i) begin d[i] = c;
//   for (j = i + 1; j < 3; ++j) d[i] |= s[j]; end o = r; end` with
// `always_comb r = d[0];`, after CSE merged `++i`
// with the inner initializer and canonicalization folded the outer latch, so
// the outer backedge is the inner header's exit edge. The member's prepared
// activation restores the latch to prove both loops finite (IEEE 1800-2023
// 12.7.1), which admits it to the fused kernel. Simplifying the kernel folds
// that latch again, so the kernel restores it before recording the
// termination certificates: both loops keep a header and a latch mark.
// CHECK: simulation.func private @__talos_region_kernel_0_0
// CHECK: cf.cond_br %{{.*}}, ^bb3, ^bb7 {schedule.bounded_loop_header}
// CHECK: cf.cond_br %{{.*}}, ^bb6, ^bb5 {schedule.bounded_loop_header}
// CHECK-NEXT: ^bb5:
// CHECK-NEXT: cf.br ^bb2(%{{.*}} : i8) {schedule.bounded_loop_latch}
// CHECK: cf.br ^bb4(%{{.*}} : i8) {schedule.bounded_loop_latch}
// CHECK-NOT: schedule.bounded_loop
// CHECK: cf.br ^[[WAIT:bb[0-9]+]]{{$}}
// CHECK-NEXT: ^[[WAIT]]:
// CHECK-NEXT: simulation.suspend.any
!array = !simulation.unpacked_array<0 : 2 x i8>
module {
  simulation.design @folded_latch {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !array design
    simulation.storage.decl 1 in 0 : !array design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "merge"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "use"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 0 : i32} {
      %a = simulation.spawn @merge(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @use(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @merge(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 1 : i64} {
      %src = simulation.context.storage %ctx[0] : !simulation.ref<!array>
      %dst = simulation.context.storage %ctx[1] : !simulation.ref<!array>
      %res = simulation.context.storage %ctx[2] : !simulation.ref<i8>
      %copy = simulation.context.storage %ctx[3] : !simulation.ref<i8>
      %zero = arith.constant 0 : i8
      %one = arith.constant 1 : i8
      %limit = arith.constant 3 : i8
      cf.br ^start
    ^start:
      %s0 = simulation.ref.array_element %src[%zero] : (!simulation.ref<!array>, i8) -> !simulation.ref<i8>
      %c = simulation.ref.load %s0 : !simulation.ref<i8> -> i8
      cf.br ^outer(%zero : i8)
    ^outer(%i: i8):
      %more = arith.cmpi slt, %i, %limit : i8
      cf.cond_br %more, ^enter, ^publish
    ^enter:
      %next = arith.addi %i, %one : i8
      %d = simulation.ref.array_element %dst[%i] : (!simulation.ref<!array>, i8) -> !simulation.ref<i8>
      simulation.ref.store %c to %d : i8, !simulation.ref<i8>
      cf.br ^inner(%next : i8)
    ^inner(%j: i8):
      %again = arith.cmpi slt, %j, %limit : i8
      cf.cond_br %again, ^body, ^outer(%next : i8)
    ^body:
      %s = simulation.ref.array_element %src[%j] : (!simulation.ref<!array>, i8) -> !simulation.ref<i8>
      %v = simulation.ref.load %s : !simulation.ref<i8> -> i8
      %old = simulation.ref.load %d : !simulation.ref<i8> -> i8
      %merged = arith.ori %old, %v : i8
      simulation.ref.store %merged to %d : i8, !simulation.ref<i8>
      %jnext = arith.addi %j, %one : i8
      cf.br ^inner(%jnext : i8)
    ^publish:
      %r = simulation.ref.load %res : !simulation.ref<i8> -> i8
      simulation.ref.store %r to %copy : i8, !simulation.ref<i8>
      simulation.suspend.any %src, %res edges [0, 0] to ^start : !simulation.ref<!array>, !simulation.ref<i8>
    }
    simulation.func @use(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 2 : i64} {
      %dst = simulation.context.storage %ctx[1] : !simulation.ref<!array>
      %res = simulation.context.storage %ctx[2] : !simulation.ref<i8>
      %zero = arith.constant 0 : i8
      cf.br ^body
    ^body:
      %d0 = simulation.ref.array_element %dst[%zero] : (!simulation.ref<!array>, i8) -> !simulation.ref<i8>
      %v = simulation.ref.load %d0 : !simulation.ref<i8> -> i8
      simulation.ref.store %v to %res : i8, !simulation.ref<i8>
      simulation.suspend.change %dst to ^body : !simulation.ref<!array>
    }
  }
}
