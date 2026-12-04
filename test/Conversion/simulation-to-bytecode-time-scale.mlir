// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' --test-talos-print-bytecode=metadata=true -o /dev/null 2>&1 | FileCheck %s

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @time_scale {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.to_ticks"

    simulation.func @to_ticks(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %ticks: i64 {simulation.capture_kind = 1 : i32}) -> !simulation.time
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %time = simulation.time.scale %ticks by 1 signed = false : i64
      simulation.return %time : !simulation.time
    }
  }
}

// The first instruction returns the input register directly (no Constant or Mul).
// CHECK: operand 0: dst=2 src=1
// CHECK-NEXT: 0: opcode=32
// CHECK-NOT: opcode=
