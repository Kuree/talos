// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' \
// RUN:   --test-talos-print-bytecode=metadata=true -o /dev/null 2>&1 \
// RUN:   | FileCheck %s

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @sampled_history_two_state {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.past"

    simulation.func private @past(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %e: i3 {simulation.capture_kind = 1 : i32})
        -> !simulation.logic<3>
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %gate = arith.constant true
      %known = simulation.logic.from_bits %e : i3 -> !simulation.logic<3>
      %old = simulation.assert.sampled_history %ctx from %known gate %gate
          id 7 depth 1
          : (!simulation.context, !simulation.logic<3>, i1)
          -> !simulation.logic<3>
      %five = simulation.logic.constant 5 : i5, 0 : i5 : !simulation.logic<5>
      %sum = simulation.logic.binary add %five, %five : !simulation.logic<5>
      simulation.return %old : !simulation.logic<3>
    }
  }
}

// A sampled history (16.9.3) keeps the value and the unknown plane of its
// type, so the known value given to it keeps both planes (kind 2), as the old
// value does; with one plane the runtime rejected the call as invalid bytecode.
// The unrelated sum keeps one plane (kind 1), which shows that specialization
// is active.
// CHECK: function 0: id=1
// CHECK: register=1 kind=1 flags=0 width=3
// CHECK: register=4 kind=2 flags=0 width=3
// CHECK: register=5 kind=2 flags=0 width=3
// CHECK: register=7 kind=1 flags=0 width=5
// CHECK: operand 3: dst=0 src=4
// CHECK: inputs=[8, 9, 3, 4] outputs=[5]
