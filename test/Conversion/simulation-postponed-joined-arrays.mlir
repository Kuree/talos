// RUN: talos-opt %s --talos-sim-private-argument-copies | FileCheck %s
// RUN: talos-opt %s --encode-talos-sim-to-bytecode | FileCheck %s

// An in-place mutation must check the owner selected on this path (4.4.2.9).
// Neither the local copy nor the other branch can excuse a design write.
!q = !simulation.queue<i32, 0>
!ref = !simulation.ref<!q>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design hierarchy "top.q"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.report"
    simulation.func @report(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
                            %flag: i1 {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64, home_region = 16 : i32}> {
      %static = simulation.context.storage %ctx[0] : !ref
      %old = simulation.ref.load %static : !ref -> !q
      %copy = simulation.container.clone %old : (!q) -> !q
      %tmp = simulation.ref.alloc %copy : !q -> !ref
      %local = simulation.ref.load %tmp : !ref -> !q
      // CHECK: %[[OWNER:.*]] = simulation.argument_ref.from_ref
      // CHECK: %[[NULL:.*]] = simulation.ref.null
      // CHECK: %[[ABSENT:.*]] = simulation.argument_ref.from_ref %[[NULL]]
      // CHECK: %[[SEL:.*]] = arith.select %{{.*}}, %[[OWNER]], %[[ABSENT]]
      // CHECK-NEXT: simulation.check_postponed {{.*}}changes 'top.q'{{.*}} %[[SEL]]
      // CHECK-NEXT: simulation.container.delete
      %arr = arith.select %flag, %old, %local : !q
      simulation.container.delete %arr : (!q) -> ()
      cf.cond_br %flag, ^design, ^join(%local : !q)
    ^design:
      %slot = simulation.context.storage %ctx[0] : !ref
      %design = simulation.ref.load %slot : !ref -> !q
      cf.br ^join(%design : !q)
    ^join(%selected: !q):
      // CHECK: ^bb{{[0-9]+}}(%{{[^:]+}}: !simulation.queue<i32, 0>, %[[PHI:.*]]: !simulation.argument_ref
      // CHECK: simulation.check_postponed {{.*}}changes 'top.q'{{.*}} %[[PHI]]
      // CHECK-NEXT: simulation.queue.push_back
      %one = arith.constant 1 : i32
      simulation.queue.push_back %one into %selected : !q, i32
      simulation.return
    }
  }
}
