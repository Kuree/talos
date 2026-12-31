// RUN: talos-opt %s --test-talos-access-footprints='print-handles' -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 9.4.2.2, 25.9: handles selected among a finite set of
// concrete descriptors (and optionally null) via arith.select or cf.switch
// retain their finite candidate set while leaving single-descriptor provenance
// unknown.
!pair = !simulation.unpacked_array<0 : 1 x i32>
module {
  simulation.design @candidates {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : !pair design
    simulation.storage.decl 4 in 0 : !pair design

    // CHECK-LABEL: select_nullable
    // CHECK: %{{.+}} resource=0 low=0 width=0 dynamic=0 null
    // CHECK: %{{.+}} resource=0 low=0 width=0 dynamic=0 candidates=[resource=1 descriptor=0 low=0 width=32 dynamic=1]
    simulation.code_unit.decl 1 in 0 function hierarchy "select_nullable"
    simulation.func @select_nullable(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %cond: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %s0 = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %null = simulation.ref.null : !simulation.ref<i32>
      %sel = arith.select %cond, %s0, %null : !simulation.ref<i32>
      simulation.return
    }

    // CHECK-LABEL: switch_candidates
    // CHECK: block 1 executable=1
    // CHECK: %{{.+}} resource=0 low=0 width=0 dynamic=0 candidates=[resource=1 descriptor=0 low=0 width=32 dynamic=1, resource=1 descriptor=1 low=0 width=32 dynamic=1, resource=1 descriptor=2 low=0 width=32 dynamic=1]
    simulation.code_unit.decl 2 in 0 function hierarchy "switch_candidates"
    simulation.func @switch_candidates(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %key: i64 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %s0 = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %s1 = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %s2 = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %null = simulation.ref.null : !simulation.ref<i32>
      cf.switch %key : i64, [
        default: ^merge(%null : !simulation.ref<i32>),
        1: ^merge(%s0 : !simulation.ref<i32>),
        2: ^merge(%s1 : !simulation.ref<i32>),
        3: ^merge(%s2 : !simulation.ref<i32>)
      ]
    ^merge(%selected: !simulation.ref<i32>):
      simulation.return
    }

    // CHECK-LABEL: subelement_candidates
    // CHECK: %{{.+}} resource=0 low=0 width=0 dynamic=0 candidates=[resource=1 descriptor=3 low=0 width=64 dynamic=1, resource=1 descriptor=4 low=0 width=64 dynamic=1]
    // CHECK: %{{.+}} resource=0 low=0 width=0 dynamic=0 candidates=[resource=1 descriptor=3 low=32 width=32 dynamic=1, resource=1 descriptor=4 low=32 width=32 dynamic=1]
    simulation.code_unit.decl 3 in 0 function hierarchy "subelement_candidates"
    simulation.func @subelement_candidates(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %cond: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %p0 = simulation.context.storage %ctx[3] : !simulation.ref<!pair>
      %p1 = simulation.context.storage %ctx[4] : !simulation.ref<!pair>
      %sel = arith.select %cond, %p0, %p1 : !simulation.ref<!pair>
      %sub = simulation.ref.subelement %sel[[1]] : !simulation.ref<!pair> -> !simulation.ref<i32>
      simulation.return
    }
  }
}
