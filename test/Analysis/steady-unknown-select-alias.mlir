// RUN: talos-opt %s --test-talos-steady-unknown -o /dev/null 2>&1 | FileCheck %s

// A select whose true or false alternative aliases the condition still yields
// that value and must not be treated as having no alternatives (all-unknown).

!c = !simulation.context
!l4 = !simulation.logic<4>
!r4 = !simulation.ref<!l4>
module {
  simulation.design @select_alias {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !l4 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.comb"
    simulation.func @comb(%ctx: !c {simulation.capture_kind = 0 : i32})
        <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %out = simulation.context.storage %ctx[0] : !r4
      %in = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %cond = simulation.ref.load %in : !simulation.ref<i1> -> i1
      %sel = arith.select %cond, %cond, %cond : i1
      %one = simulation.logic.constant 1 : i4, 0 : i4 : !l4
      %sh = simulation.logic.shift left %one by %sel : (!l4, i1) -> !l4
      simulation.ref.store %sh to %out : !l4, !r4
      simulation.return
    }
  }
}

// CHECK-LABEL: steady-unknown @select_alias
// CHECK-NOT: root
