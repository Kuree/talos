// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' \
// RUN:   --test-talos-print-bytecode=metadata=true -o /dev/null 2>&1 \
// RUN:   | FileCheck %s

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @argument_ref_store_two_state {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.write"

    simulation.func private @write(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %r: !simulation.argument_ref<!simulation.logic<1>>
          {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %known = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.argument_ref.store %known to %r
          : !simulation.logic<1>, !simulation.argument_ref<!simulation.logic<1>>
      %other = simulation.logic.constant true, false : !simulation.logic<1>
      %sum = simulation.logic.binary add %other, %other : !simulation.logic<1>
      simulation.return
    }
  }
}

// The variable a ref argument names (13.5.2) has a value and an unknown plane,
// and the store through the reference takes both, so the known value written
// keeps both planes (kind 2, size 16) as the runtime requires; with one plane
// the store was rejected as invalid bytecode. The unrelated local keeps compact
// one-plane bits (kind 1), which shows that specialization is active.
// CHECK: function 0: id=1
// CHECK: kind=2 flags=0 width=1
// CHECK: kind=1 flags=0 width=1
