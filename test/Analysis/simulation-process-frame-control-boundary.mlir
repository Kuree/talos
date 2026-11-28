// RUN: talos-opt %s -o /dev/null \
// RUN:   --pass-pipeline='builtin.module(test-talos-simulation-process-frame-analysis)' \
// RUN:   2>&1 | FileCheck %s

// IEEE 1800-2023 9.6.2: a disable from another process resumes a named
// block's exit with the values its control boundary checkpointed. They stay
// resident while the block's body runs, so the continuation of a wait inside
// the body never shares their lane. A wait after the block may.

// CHECK: frame @named_block size=
// CHECK: suspend simulation.control.boundary id=1 bb=3
// CHECK-NEXT: arg0 value=[[EXIT:[0-9]+]] size=8 align=8
// CHECK-NEXT: suspend simulation.suspend.change id=2 bb=2
// CHECK-NOT: value=[[EXIT]]
// CHECK: suspend simulation.suspend.delay id=3 bb=4
// CHECK-NEXT: arg0 value=[[EXIT]] size=8 align=8

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @frame_boundary {
    simulation.code_unit.decl 1 in 0 initial hierarchy "named_block"
    simulation.scope.decl 0

    simulation.func @named_block(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %ref: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 1 : i64} {
      %delay = simulation.time.constant 1
      %outer = simulation.control.enter 1
      %inner = simulation.control.enter 2
      simulation.control.boundary %inner resume ^exit(%outer : !simulation.control) body ^body {site = #schedule.continuation<id = 1>}
    ^body:
      simulation.suspend.change %ref to ^woke(%ref, %outer, %inner : !simulation.ref<i8>, !simulation.control, !simulation.control) {site = #schedule.continuation<id = 2>} : !simulation.ref<i8>
    ^woke(%r: !simulation.ref<i8>, %o: !simulation.control, %i: !simulation.control):
      simulation.control.leave %i
      cf.br ^exit(%o : !simulation.control)
    ^exit(%after: !simulation.control):
      simulation.suspend.delay %delay to ^done(%after : !simulation.control) {site = #schedule.continuation<id = 3>}
    ^done(%last: !simulation.control):
      simulation.control.leave %last
      simulation.return
    }
  }
}
