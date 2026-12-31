// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s --encode-talos-sim-to-bytecode=vpi=off --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s --check-prefix=BYTECODE

// Each plane has a separate position, rounded up to whole words (21.2.3).
// The three widths take 1 + 2 + 3 words in each plane.
module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @values {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %a = arith.constant 1 : i33
      %b = arith.constant 2 : i65
      %c = arith.constant 3 : i129
      %x = simulation.logic.constant 0 : i33, 1 : i33 : !simulation.logic<33>
      %y = simulation.logic.constant 5 : i65, 2 : i65 : !simulation.logic<65>
      %z = simulation.logic.constant 6 : i129, 4 : i129 : !simulation.logic<129>
      %same = simulation.monitor.changed values(%a, %b, %c, %x, %y, %z :
          i33, i65, i129, !simulation.logic<33>, !simulation.logic<65>, !simulation.logic<129>)
      simulation.return
    }
  }
}

// NATIVE: llvm.call @talos_rt_v1_monitor_changed
// NATIVE: %[[BASE:[^ ]+]] = llvm.call @talos_rt_v1_monitor_values
// NATIVE: %[[SLOT:.*]] = llvm.getelementptr %[[BASE]][0]
// NATIVE: %[[OLD:.*]] = llvm.load %[[SLOT]]
// NATIVE: %[[EQ:.*]] = llvm.icmp "eq" %{{.*}}, %[[OLD]]
// NATIVE-NEXT: llvm.cond_br %[[EQ]]
// NATIVE: llvm.store %{{.*}}, %[[SLOT]]
// NATIVE-COUNT-3: llvm.call @talos_rt_v1_monitor_same(%[[BASE]],
// BYTECODE: intrinsic {{[0-9]+}}: id=0x00010265 inputs=6 outputs=1 flags=18
