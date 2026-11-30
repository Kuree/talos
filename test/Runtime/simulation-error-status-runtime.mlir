// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   | talos-translate --mlir-to-llvmir \
// RUN:   | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.exe
// RUN: not %t.exe | FileCheck %s
// RUN: not %t.exe --execution-tier=bytecode | FileCheck %s

// IEEE 1800-2017 20.10 defines $error as a run-time error, without the
// implicit $finish required for $fatal. The operation therefore records an
// unsuccessful final status while the current process and scheduler continue.
// CHECK: continued

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @error_status {
    simulation.scope.decl 0 hierarchy "error_status"
    simulation.code_unit.decl 9900100 in 0 root_initializer
        hierarchy "error_status.root"
    simulation.code_unit.decl 9900101 in 0 initial
        hierarchy "error_status.initial"

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 9900100 : i64}> {
      %initial = simulation.spawn @initial(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @initial(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 9900101 : i64}> {
      simulation.error %ctx
      %message = simulation.bytes.constant "continued"
      %stdout = arith.constant 1 : i32
      simulation.display %ctx to %stdout(%message)
          newline = true radix = <decimal> flags = [0] : !simulation.bytes
      simulation.return
    }
  }
}
