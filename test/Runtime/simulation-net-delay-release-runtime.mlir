// RUN: talos-opt %s \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off require-bytecode=true},convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   | talos-translate --mlir-to-llvmir \
// RUN:   | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %target_cxx %t.o %runtime_link_flags -o %t.exe
// RUN: %t.exe --execution-tier=native | FileCheck %s
// RUN: %t.exe --execution-tier=bytecode | FileCheck %s

// The release of a net gives it the value of its drivers at once
// (IEEE 1800-2023 10.6.2), without the delay of the net, in both tiers.
// CHECK: released 01011010
// CHECK: after 01011010

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @net_delay_release {
    simulation.scope.decl 0 hierarchy "top"
    simulation.net.decl 0 in 0 : !simulation.logic<8> design hierarchy "top.n" <{
      propagation_delays = array<i64: 2, 2, 2>
    }>
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<8> design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.check"

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %net = simulation.context.net %ctx[0] : !simulation.net<!simulation.logic<8>>
      %driver = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.logic<8>>
      %process = simulation.spawn @check(%ctx, %net, %driver) :
          !simulation.context, !simulation.net<!simulation.logic<8>>,
          !simulation.driver<!simulation.logic<8>> -> !simulation.process
      simulation.return
    }

    simulation.func private @check(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %net: !simulation.net<!simulation.logic<8>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %driver: !simulation.driver<!simulation.logic<8>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %v1 = simulation.logic.constant 90 : i8, 0 : i8 : !simulation.logic<8>
      simulation.driver.drive %driver = %v1 : !simulation.driver<!simulation.logic<8>>, !simulation.logic<8>
      %t2 = simulation.time.constant 5
      simulation.suspend.delay %t2 to ^at2
    ^at2:
      %v3 = simulation.logic.constant 17 : i8, 0 : i8 : !simulation.logic<8>
      simulation.override %net = %v3 assign false : !simulation.net<!simulation.logic<8>>, !simulation.logic<8>
      %t4 = simulation.time.constant 1
      simulation.suspend.delay %t4 to ^at4
    ^at4:
      simulation.release_override %net assign false : !simulation.net<!simulation.logic<8>>
      %r6 = simulation.net.read %net : !simulation.net<!simulation.logic<8>> -> !simulation.logic<8>
      %f6 = simulation.bytes.constant "released %b"
      %o6 = arith.constant 1 : i32
      simulation.display %ctx to %o6(%f6, %r6) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !simulation.logic<8>
      %t7 = simulation.time.constant 3
      simulation.suspend.delay %t7 to ^at7
    ^at7:
      %r8 = simulation.net.read %net : !simulation.net<!simulation.logic<8>> -> !simulation.logic<8>
      %f8 = simulation.bytes.constant "after %b"
      %o8 = arith.constant 1 : i32
      simulation.display %ctx to %o8(%f8, %r8) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !simulation.logic<8>
      simulation.return
    }
  }
}
