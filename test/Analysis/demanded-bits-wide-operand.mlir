// RUN: talos-opt %s --test-talos-value-interfaces -o /dev/null 2>&1 | FileCheck %s

// Values wider than the 4096-bit tracking cap carry a 1-bit placeholder state.
// Narrowing a wide value must not treat that placeholder width as a 1-bit
// truncation and drop demand when only higher bits are observed.

!c = !simulation.context
!lw = !simulation.logic<4097>
!l8 = !simulation.logic<8>
!l1 = !simulation.logic<1>
!rw = !simulation.ref<!lw>
module {
  simulation.design @wide_resize {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !lw design
    simulation.code_unit.decl 1 in 0 function hierarchy "f"
    simulation.func @f(%ctx: !c {simulation.capture_kind = 0 : i32}) -> !l1
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %r = simulation.context.storage %ctx[0] : !rw
      %w = simulation.ref.load %r {test.fact = "wide"} : !rw -> !lw
      %n = simulation.logic.resize %w signed = false {test.fact = "narrow"} : !lw -> !l8
      %b = simulation.logic.extract %n from 1 : !l8 -> !l1
      simulation.return %b : !l1
    }
  }
}

// CHECK: wide demand=1 domain=may-four-state
// CHECK: narrow zero=0 one=0 known=0 demand=2 domain=may-four-state
