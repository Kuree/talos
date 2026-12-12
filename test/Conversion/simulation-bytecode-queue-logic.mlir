// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' | FileCheck %s

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @queue_logic {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.append"
    simulation.func @append(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.queue<!simulation.logic<1>, 0>
            {simulation.capture_kind = 2 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant 1 : i1, 0 : i1 : !simulation.logic<1>
      simulation.queue.push_back %one into %q :
          !simulation.queue<!simulation.logic<1>, 0>, !simulation.logic<1>
      simulation.return
    }
  }
}

// A known element still needs both planes at the queue ABI.
// CHECK-LABEL: simulation.func @append
// CHECK-SAME: runtime.bytecode_two_state_logic_registers = 0 : i32
