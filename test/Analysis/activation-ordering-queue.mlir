// RUN: talos-opt %s --test-talos-activation-memory='ordering=true' -o /dev/null 2>&1 | FileCheck %s --check-prefix=ORDER
// RUN: talos-opt %s --test-talos-activation-memory -o /dev/null 2>&1 | FileCheck %s --check-prefix=STRICT

// Ordering whole bodies can account for the queue through its variable.
// Reading an element still prevents treating the body as pure.
// ORDER: activation @reader valid=1
// ORDER-NEXT: live-in s0[0,64)
// STRICT: activation @reader valid=0
!q = !simulation.queue<i1, 0>
module {
  simulation.design @design {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 function hierarchy "reader"
    simulation.func @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<!q>
      %out = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %array = simulation.ref.load %q : !simulation.ref<!q> -> !q
      %zero = arith.constant 0 : i64
      %bit = simulation.container.read %array, %zero : (!q, i64) -> i1
      simulation.ref.store %bit to %out : i1, !simulation.ref<i1>
      simulation.return
    }
  }
}
